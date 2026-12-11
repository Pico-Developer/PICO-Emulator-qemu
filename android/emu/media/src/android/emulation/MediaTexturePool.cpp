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

#include "host-common/MediaTexturePool.h"
#ifndef __APPLE__
#include "host-common/MediaCudaUtils.h"
#endif // !__APPLE__

#include <cstdint>
#include <string>
#include <vector>

#include <stdio.h>
#include <string.h>

#define MEDIA_H264_DEBUG 0

#if MEDIA_H264_DEBUG
#define H264_DPRINT(fmt, ...)                                                 \
    fprintf(stderr, "media-texture-pool: %s:%d myid: %d " fmt "\n", __func__, \
            __LINE__, m_id, ##__VA_ARGS__);
#else
#define H264_DPRINT(fmt, ...)
#endif

namespace android {
namespace emulation {

static int s_texturePoolId = 0;
MediaTexturePool::MediaTexturePool() {
    mVirtioGpuOps = android_getVirtioGpuOps();
    if (mVirtioGpuOps == nullptr) {
        H264_DPRINT("Error, cannot get mVirtioGpuOps");
    }
    m_id = s_texturePoolId++;
    H264_DPRINT("created texturepool");
}

MediaTexturePool::~MediaTexturePool() {
    H264_DPRINT("destroyed texturepool");
    cleanUpTextures();
}

const uint32_t kGlUnsignedByte = 0x1401;

constexpr uint32_t kGL_RGBA8 = 0x8058;
constexpr uint32_t kGL_RGBA = 0x1908;
constexpr uint32_t kFRAME_POOL_SIZE = 4;
constexpr uint32_t kFRAMEWORK_FORMAT_NV12 = 3;

MediaTexturePool::TextureFrame MediaTexturePool::getTextureFrame(int w, int h) {
    H264_DPRINT("calling %s %d for tex of w %d h %d\n", __func__, __LINE__, w,
                h);
    PoolHandle ph = m_WH_to_PoolHandle[TexSizes{w, h}];
    if (ph == nullptr) {
        ph = new Pool;
        m_WH_to_PoolHandle[TexSizes{w, h}] = ph;
    }
    if (ph->empty()) {
        std::vector<uint64_t> textures(6 * kFRAME_POOL_SIZE);
        mVirtioGpuOps->create_yuv_textures(kFRAMEWORK_FORMAT_NV12,
                                           kFRAME_POOL_SIZE, w, h,
                                           textures.data());
        for (uint32_t i = 0; i < kFRAME_POOL_SIZE; ++i) {
            TextureFrame frame{textures[6 * i], textures[6 * i + 1], textures[6 * i + 2],
                            textures[6 * i+3], textures[6 * i + 4],textures[6 * i + 5]};
            H264_DPRINT("allocated yvkimage:%lx,yhandle:%lx, ysize:%lx, uvvkimage:%lx,uvhandle:%lx, uvsize:%lx.\n",
                        frame.Yimage, frame.Yhandle, frame.Ysize, frame.UVimage, frame.UVhandle, frame.UVsize);
            m_Frame_to_PoolHandle[TexFrame{frame.Yimage, frame.UVimage}] = ph;
            ph->push_back(frame);
        }
    }
    TextureFrame frame = ph->front();
    ph->pop_front();
    H264_DPRINT("done %s %d ret Y %ld UV %ld", __func__, __LINE__, frame.Yimage,
                frame.UVimage);
    return frame;
}

void MediaTexturePool::saveDecodedFrameToTexture(TextureFrame frame,
                                                 void* privData,
                                                 void* func) {
    H264_DPRINT("calling %s %d for tex of  %lx  %lx\n", __func__, __LINE__,
                frame.Yimage, frame.UVimage);
    if (mVirtioGpuOps) {
        uint64_t textures[6] = {frame.Yimage, frame.Yhandle, frame.Ysize,
                                frame.UVimage,frame.UVhandle,frame.UVsize};
        mVirtioGpuOps->update_yuv_textures(kFRAMEWORK_FORMAT_NV12, textures,
                                           privData, func);
    }
}

void MediaTexturePool::putTextureFrame(TextureFrame frame) {
    H264_DPRINT("try recycle textures %lx %lx %lx", (uint64_t)frame.Yimage,
                (uint64_t)frame.UVimage,(uint64_t)frame.Ysize);
    if (frame.Yimage > 0 && frame.UVimage > 0 && frame.Ysize > 0) {
        TexFrame tframe{frame.Yimage, frame.UVimage};
        auto iter = m_Frame_to_PoolHandle.find(tframe);
        if (iter != m_Frame_to_PoolHandle.end()) {
            PoolHandle phandle = iter->second;
            H264_DPRINT("recycle registered textures  %lx %lx", (uint64_t)frame.Yimage,
                        (uint64_t)frame.UVimage);
            phandle->push_back(std::move(frame));
        } else {
            H264_DPRINT("recycle un-registered textures %lx %lx", (uint64_t)frame.Yimage,
                        (uint64_t)frame.UVimage);
            deleteTextures(frame);
        }
    }
}

void MediaTexturePool::deleteTextures(TextureFrame frame) {
    if (mVirtioGpuOps && frame.Yimage > 0 && frame.UVimage > 0) {
        std::vector<uint64_t> textures;
        textures.push_back(frame.Yimage);
        textures.push_back(frame.UVimage);
        H264_DPRINT("delete Y %ld UV %ld\n", frame.Yhandle, frame.UVhandle);
#ifndef __APPLE__
        media_cuda_decoded_frame_delete(frame.Yhandle);
        media_cuda_decoded_frame_delete(frame.UVhandle);
#endif
        mVirtioGpuOps->destroy_yuv_textures(kFRAMEWORK_FORMAT_NV12, 1,
                                            textures.data());
    }
}

void MediaTexturePool::cleanUpTextures() {
    if (m_WH_to_PoolHandle.empty()) {
        return;
    }
    for (auto iter : m_WH_to_PoolHandle) {
        auto& myFramePool = *(iter.second);
        std::vector<uint64_t> textures;
        for (auto& frame : myFramePool) {
            textures.push_back(frame.Yimage);
            textures.push_back(frame.UVimage);
            H264_DPRINT("delete Y %ld UV %ld\n", frame.Yhandle, frame.UVhandle);
#ifndef __APPLE__
            media_cuda_decoded_frame_delete(frame.Yhandle);
            media_cuda_decoded_frame_delete(frame.UVhandle);
#endif
        }
        mVirtioGpuOps->destroy_yuv_textures(
                kFRAMEWORK_FORMAT_NV12, myFramePool.size(), textures.data());
        myFramePool.clear();
    }
}

}  // namespace emulation
}  // namespace android
