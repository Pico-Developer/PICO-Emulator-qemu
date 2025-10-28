#include <libavutil/avassert.h>
#include <libswscale/swscale.h>
#include "AMF/core/Surface.h"

int AmfCopyFrameFromGpu(SwsContext* swsCtx, const AVFrame* src, AVFrame* dst) {
    AMFSurface* surface = (AMFSurface*)src->data[0];
    if (AMF_OK != surface->pVtbl->Convert(surface, AMF_MEMORY_HOST)) {
        fprintf(stderr, "Convert(amf::AMF_MEMORY_HOST) failed\n");
        return AMF_FAIL;
    }

    int srcLinesize[4] = {0};
    uint8_t* srcData[4] = {NULL, NULL, NULL, NULL};
    int planes = (int)surface->pVtbl->GetPlanesCount(surface);
    if (planes >= FF_ARRAY_ELEMS(srcData)) {
        fprintf(stderr, "planes >= FF_ARRAY_ELEMS(srcData)\n");
        return AMF_FAIL;
    }

    AMFPlane* plane = NULL;
    for (int i = 0; i < planes; i++) {
        plane = surface->pVtbl->GetPlaneAt(surface, i);
        srcData[i] = plane->pVtbl->GetNative(plane);
        srcLinesize[i] = plane->pVtbl->GetHPitch(plane);
    }

    int h = FFMIN(dst->height, src->height);
    (void)sws_scale(swsCtx, (const uint8_t* const*)srcData, srcLinesize, 0, h,
                    dst->data, dst->linesize);
    return AMF_OK;
}