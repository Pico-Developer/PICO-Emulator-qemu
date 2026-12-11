// Copyright (C) 2020 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "host-common/MediaCudaUtils.h"
#include <cstdint>
#include <string>
#include <vector>
#include "android/main-emugl.h"
#include <stdint.h>
#include <list>
#include <map>
#include <unistd.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN 1
#include <windows.h>
#include <winioctl.h>
#endif

#include <stdio.h>
#include <string.h>

extern "C" {
#define INIT_CUDA_GL 1
#include "android/emulation/dynlink_cudaGL.h"
#include "host-common/dynlink_cuda.h"
#include "host-common/dynlink_nvcuvid.h"
}

#define MEDIA_CUVID_DEBUG 0

#if MEDIA_CUVID_DEBUG
#define CUVID_DPRINT(fmt, ...)                                          \
    fprintf(stderr, "cuvid-utils: %s:%d " fmt "\n", __func__, __LINE__, \
            ##__VA_ARGS__);
#else
#define CUVID_DPRINT(fmt, ...)
#endif

#define NVDEC_API_CALL(cuvidAPI)                                      \
    do {                                                              \
        CUresult errorCode = cuvidAPI;                                \
        if (errorCode != CUDA_SUCCESS) {                              \
            CUVID_DPRINT("%s failed with error code %d\n", #cuvidAPI, \
                         (int)errorCode);                             \
        }                                                             \
    } while (0)

extern "C" {

#define MEDIA_CUDA_COPY_Y_TEXTURE 1
#define MEDIA_CUDA_COPY_UV_TEXTURE 2

struct cu_res_info{
    CUexternalMemory externalMemory;
    CUmipmappedArray cudaMipmappedImageArray;
    CUarray  cudaMipLevelArray;
};
std::map <uint64_t, cu_res_info> handle_map;

void media_cuda_decoded_frame_delete(uint64_t handle){

    auto iter = handle_map.find(handle);
    if (iter != handle_map.end()){
        cu_res_info *cu_res_now = &iter->second;
        CUVID_DPRINT("media_cuda_decoded_frame_delete delete unmap fd:%lx,cudaMipLevelArray:%p,cudaMipmappedImageArray:%p,externalMemory:%p.\n",
                        handle,cu_res_now->cudaMipLevelArray,cu_res_now->cudaMipmappedImageArray, cu_res_now->externalMemory);

        NVDEC_API_CALL(cuArrayDestroy(cu_res_now->cudaMipLevelArray));
        NVDEC_API_CALL(cuMipmappedArrayDestroy(cu_res_now->cudaMipmappedImageArray));
        NVDEC_API_CALL(cuDestroyExternalMemory(cu_res_now->externalMemory));
        handle_map.erase(handle);
#ifdef _WIN32
        CloseHandle(static_cast<HANDLE>(reinterpret_cast<void*>(handle)));
#else
        close(handle);
#endif
    }else{
        CUVID_DPRINT("fd:%ld not found in cuda handle_map.\n",handle);
    }
}


static void media_cuda_copy_decoded_frame_gl(void* privData,
                                          int mode,
                                          uint32_t dest_texture_handle) {
    media_cuda_utils_copy_context* copy_context =
            static_cast<media_cuda_utils_copy_context*>(privData);

    const unsigned int GL_TEXTURE_2D = 0x0DE1;
    const unsigned int cudaGraphicsMapFlagsNone = 0x0;
    CUgraphicsResource CudaRes{0};
    CUVID_DPRINT("cuda copy decoded frame testure %d",
                 (int)dest_texture_handle);
    NVDEC_API_CALL(cuGraphicsGLRegisterImage(&CudaRes, dest_texture_handle,
                                             GL_TEXTURE_2D, 0x0));
    CUarray texture_ptr;
    NVDEC_API_CALL(cuGraphicsMapResources(1, &CudaRes, 0));
    NVDEC_API_CALL(
            cuGraphicsSubResourceGetMappedArray(&texture_ptr, CudaRes, 0, 0));
    CUdeviceptr dpSrcFrame = copy_context->src_frame;
    CUDA_MEMCPY2D m = {0};
    m.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    m.srcDevice = dpSrcFrame;
    m.srcPitch = copy_context->src_pitch;
    m.dstMemoryType = CU_MEMORYTYPE_ARRAY;
    m.dstArray = texture_ptr;
    m.dstPitch = copy_context->dest_width * 1;
    m.WidthInBytes = copy_context->dest_width * 1;
    m.Height = copy_context->dest_height;
    CUVID_DPRINT("dstPitch %d, WidthInBytes %d Height %d surface-height %d",
                 (int)m.dstPitch, (int)m.WidthInBytes, (int)m.Height,
                 (int)copy_context->src_surface_height);

    if (mode == MEDIA_CUDA_COPY_Y_TEXTURE) {  // copy Y data
        NVDEC_API_CALL(cuMemcpy2D(&m));
    } else if (mode == MEDIA_CUDA_COPY_UV_TEXTURE) {  // copy UV data
        m.srcDevice =
                (CUdeviceptr)((uint8_t*)dpSrcFrame +
                              m.srcPitch * copy_context->src_surface_height);
        m.Height = m.Height / 2;
        NVDEC_API_CALL(cuMemcpy2D(&m));
    }
    NVDEC_API_CALL(cuGraphicsUnmapResources(1, &CudaRes, 0));
    NVDEC_API_CALL(cuGraphicsUnregisterResource(CudaRes));
}

static void media_cuda_copy_decoded_frame_vulkan(void* privData,
                                                uint64_t handle,
                                                uint64_t size,
                                                bool is_yvkimage){
    media_cuda_utils_copy_context* copy_context =
            static_cast<media_cuda_utils_copy_context*>(privData);
    CUarray  cudaMipLevelArray;
    cu_res_info cu_res_now;

    CUVID_DPRINT("media_cuda_copy_decoded_frame_new try to importfd :%ld.is_yvkimage:%d.\n",
                handle,is_yvkimage);
    auto iter = handle_map.find(handle);
    if (iter == handle_map.end()) {
        CUexternalMemory externalMemory={};
        CUDA_EXTERNAL_MEMORY_HANDLE_DESC desc={};

#ifdef _WIN32
        desc.type = CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32;
        desc.handle.win32.handle =  (void*)handle;
#else
        desc.type = CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD;
        desc.handle.fd =  handle;
#endif

        if (size)
            desc.size = size;
        else
            desc.size = copy_context->dest_width  * copy_context->dest_height;
        CUVID_DPRINT("linux fd:%d,size:%llx.\n", desc.handle.fd, desc.size);
        NVDEC_API_CALL(cuImportExternalMemory(&externalMemory,&desc));
        CUVID_DPRINT("media_cuda_copy_decoded_frame_new try to import linux fd :%ld,externalMemory:%p done.\n",
                    handle,&externalMemory);

        CUmipmappedArray cudaMipmappedImageArray;
        CUDA_EXTERNAL_MEMORY_MIPMAPPED_ARRAY_DESC externalMemoryMipmappedArrayDesc={};
        CUDA_ARRAY3D_DESCRIPTOR array3d_desc={};
        array3d_desc.Width = copy_context->dest_width;
        array3d_desc.Height = copy_context->dest_height;
        if (!is_yvkimage)
            array3d_desc.Height = copy_context->dest_height/2;
        array3d_desc.Depth = 0;
        array3d_desc.Format = CU_AD_FORMAT_UNSIGNED_INT8;
        array3d_desc.NumChannels = 1;
        array3d_desc.Flags = CUDA_ARRAY3D_COLOR_ATTACHMENT;
        externalMemoryMipmappedArrayDesc.offset = 0;
        externalMemoryMipmappedArrayDesc.arrayDesc = array3d_desc;
        externalMemoryMipmappedArrayDesc.numLevels = 1;

        NVDEC_API_CALL(cuExternalMemoryGetMappedMipmappedArray(
                            &cudaMipmappedImageArray, externalMemory,
                            &externalMemoryMipmappedArrayDesc));
        NVDEC_API_CALL(cuMipmappedArrayGetLevel(
                            &cudaMipLevelArray, cudaMipmappedImageArray, 0));

        cu_res_now = {externalMemory,cudaMipmappedImageArray,cudaMipLevelArray};
        handle_map[handle] = cu_res_now;
    } else {
        cu_res_info *cu_res = (cu_res_info *)(&(iter->second));
        cu_res_now = {cu_res->externalMemory, cu_res->cudaMipmappedImageArray, cu_res->cudaMipLevelArray};
    }

    CUVID_DPRINT("start duda copy.\n");
    CUdeviceptr dpSrcFrame = copy_context->src_frame;
    CUDA_MEMCPY2D m = {0};
    m.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    m.srcDevice = dpSrcFrame;
    m.Height = copy_context->dest_height;
    m.srcPitch = copy_context->src_pitch;
    m.dstMemoryType = CU_MEMORYTYPE_ARRAY;
    m.dstArray = cu_res_now.cudaMipLevelArray;
    m.dstPitch = copy_context->dest_width * 1;
    m.WidthInBytes = copy_context->dest_width * 1;

    if (!is_yvkimage){
       m.srcDevice =  (CUdeviceptr)((uint8_t*)dpSrcFrame + copy_context->src_pitch * copy_context->src_surface_height);
       m.Height = copy_context->dest_height/2;
    }

    CUVID_DPRINT("dstPitch %d,srcPitch %d, WidthInBytes %d Height %d surface-height %d.\n",
                 (int)m.dstPitch, (int)m.srcPitch, (int)m.WidthInBytes, (int)m.Height,
                 (int)copy_context->src_surface_height);

    NVDEC_API_CALL(cuMemcpy2D(&m));
    CUVID_DPRINT("media_cuda_copy_decoded_frame_new memcp done.\n");
}

void media_cuda_utils_nv12_updater(void* privData,
                                   uint32_t type,
                                   uint64_t* textures,
                                   void* callerData) {
    constexpr uint32_t kFRAMEWORK_FORMAT_NV12 = 3;
    if (type != kFRAMEWORK_FORMAT_NV12) {
        return;
    }
    CUVID_DPRINT("copyiong Yimage %ld", textures[0]);
    CUVID_DPRINT("copyiong UVimage %ld", textures[3]);
 //   media_cuda_copy_decoded_frame_gl(privData, MEDIA_CUDA_COPY_Y_TEXTURE,
 //                                 textures[0]);
 //   media_cuda_copy_decoded_frame_gl(privData, MEDIA_CUDA_COPY_UV_TEXTURE,
 //                           textures[1]);
    media_cuda_copy_decoded_frame_vulkan(privData, textures[1],textures[2], true);
    media_cuda_copy_decoded_frame_vulkan(privData, textures[4],textures[5], false);
}

}  // end extern C
