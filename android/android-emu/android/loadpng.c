#include "android/loadpng.h"
#include "android/utils/file_io.h"
#include "android/utils/debug.h"
#include <png.h>

#include <math.h>
#include <stdint.h>
#if defined(__APPLE__)
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if 0
#define LOG(x...) fprintf(stderr,"error: " x)
#else
#define LOG(x...) do {} while (0)
#endif

/*
 * On Windows and Linux, the compositor blit path in gfxstream does an
 * explicit Display-P3 -> sRGB gamut transform in the present shader (see
 *   hardware/google/gfxstream/host/gl/glestranslator/GLcommon/GLEScontext.cpp
 * for the `P3TOSRGB` path, and
 *   hardware/google/gfxstream/host/vulkan/CompositorVk.cpp
 * for the Vulkan compositor). The screenshot readback path, however, returns
 * the raw ColorBuffer bytes. User-visible observation: on Windows/Linux the
 * raw screenshot bytes written to PNG and viewed as-is produce a picture that
 * matches the on-screen output. We therefore do NOT apply any per-pixel
 * transform here, and only annotate the PNG with an `sRGB` chunk so that
 * viewers interpret it in the standard sRGB color space. This keeps the
 * screenshot visually aligned with the on-screen emulator window.
 *
 * (The macOS branch is different: macOS keeps the compositor output in
 * Display-P3, and the screenshot therefore needs an explicit Display-P3
 * color profile annotation to look right in the viewer. See below.)
 */

#if defined(__APPLE__)
typedef enum DisplayP3ProfileState {
    kDisplayP3ProfileUninitialized = 0,
    kDisplayP3ProfileUnavailable = -1,
    kDisplayP3ProfileLoaded = 1,
} DisplayP3ProfileState;

typedef enum DisplayP3MetadataBranch {
    kDisplayP3MetadataBranchNone = 0,
    kDisplayP3MetadataBranchIccp,
    kDisplayP3MetadataBranchChrmGama,
} DisplayP3MetadataBranch;

static const char kDisplayP3ProfileName[] = "Display P3";
static const char kDisplayP3ProfilePath[] =
        "/System/Library/ColorSync/Profiles/Display P3.icc";

static png_bytep sDisplayP3ProfileData = NULL;
static png_uint_32 sDisplayP3ProfileSize = 0;
static DisplayP3ProfileState sDisplayP3ProfileState =
        kDisplayP3ProfileUninitialized;
static pthread_once_t sPngMetadataSupportLogOnce = PTHREAD_ONCE_INIT;
static pthread_once_t sDisplayP3ProfileOnce = PTHREAD_ONCE_INIT;

static void log_png_metadata_support_impl(void) {
    dinfo("screenshot_debug loadpng metadata support: "
#if defined(PNG_iCCP_SUPPORTED)
          "iCCP=1 "
#else
          "iCCP=0 "
#endif
#if defined(PNG_cICP_SUPPORTED)
          "cICP=1 "
#else
          "cICP=0 "
#endif
#if defined(PNG_cHRM_SUPPORTED)
          "cHRM=1 "
#else
          "cHRM=0 "
#endif
#if defined(PNG_gAMA_SUPPORTED)
          "gAMA=1 "
#else
          "gAMA=0 "
#endif
          "PNG_LIBPNG_VER=%d",
          PNG_LIBPNG_VER);
}

static void log_png_metadata_support_once(void) {
    pthread_once(&sPngMetadataSupportLogOnce, log_png_metadata_support_impl);
}

static const char* get_display_p3_metadata_branch_name(
        DisplayP3MetadataBranch branch) {
    switch (branch) {
        case kDisplayP3MetadataBranchIccp:
            return "iCCP";
        case kDisplayP3MetadataBranchChrmGama:
            return "cHRM_gAMA";
        case kDisplayP3MetadataBranchNone:
            return "none";
    }
    return "unknown";
}

static void load_display_p3_icc_profile_impl(void) {
    FILE* profile_fp = NULL;
    png_bytep profile_data = NULL;
    long file_size = 0;
    size_t profile_size = 0;
    size_t bytes_read = 0;

    sDisplayP3ProfileState = kDisplayP3ProfileUnavailable;

    profile_fp = android_fopen(kDisplayP3ProfilePath, "rb");
    if (!profile_fp) {
        goto cleanup;
    }

    if (fseek(profile_fp, 0, SEEK_END) != 0) {
        goto cleanup;
    }

    file_size = ftell(profile_fp);
    if (file_size <= 0 || fseek(profile_fp, 0, SEEK_SET) != 0) {
        goto cleanup;
    }

    if ((uint64_t)file_size > UINT32_MAX) {
        goto cleanup;
    }

    profile_size = (size_t)file_size;
    profile_data = (png_bytep)malloc(profile_size);
    if (!profile_data) {
        goto cleanup;
    }

    bytes_read = fread(profile_data, 1, profile_size, profile_fp);
    if (bytes_read != profile_size) {
        goto cleanup;
    }

    sDisplayP3ProfileData = profile_data;
    sDisplayP3ProfileSize = (png_uint_32)profile_size;
    sDisplayP3ProfileState = kDisplayP3ProfileLoaded;
    dinfo("screenshot_debug loadpng icc cache loaded: path=%s size=%u",
          kDisplayP3ProfilePath, sDisplayP3ProfileSize);
    profile_data = NULL;

cleanup:
    if (profile_data) {
        free(profile_data);
    }
    if (profile_fp) {
        fclose(profile_fp);
    }
}

static void load_display_p3_icc_profile_once(void) {
    pthread_once(&sDisplayP3ProfileOnce, load_display_p3_icc_profile_impl);
}

static DisplayP3MetadataBranch set_display_p3_icc_profile(png_structp p,
                                                          png_infop pi) {
#if defined(PNG_iCCP_SUPPORTED)
    load_display_p3_icc_profile_once();
    if (sDisplayP3ProfileState == kDisplayP3ProfileLoaded) {
        png_set_iCCP(p, pi, kDisplayP3ProfileName, PNG_COMPRESSION_TYPE_BASE,
                     sDisplayP3ProfileData, sDisplayP3ProfileSize);
        return kDisplayP3MetadataBranchIccp;
    }
#endif
    return kDisplayP3MetadataBranchNone;
}

static DisplayP3MetadataBranch set_display_p3_fallback_metadata(png_structp p,
                                                                png_infop pi) {
#if defined(PNG_cHRM_SUPPORTED) && defined(PNG_gAMA_SUPPORTED)
    png_set_cHRM_fixed(p, pi,
                       31270, 32900,   /* white D65 */
                       68000, 32000,   /* red       */
                       26500, 69000,   /* green     */
                       15000,  6000);  /* blue      */
    png_set_gAMA_fixed(p, pi, 45455);
    return kDisplayP3MetadataBranchChrmGama;
#endif

    return kDisplayP3MetadataBranchNone;
}

static void annotate_display_p3_png(png_structp p, png_infop pi) {
    DisplayP3MetadataBranch branch = kDisplayP3MetadataBranchNone;

    log_png_metadata_support_once();
    branch = set_display_p3_icc_profile(p, pi);
    if (branch == kDisplayP3MetadataBranchNone) {
        branch = set_display_p3_fallback_metadata(p, pi);
    }

    dinfo("screenshot_debug loadpng metadata branch=%s",
          get_display_p3_metadata_branch_name(branch));
}
#endif

void *loadpng(const char *fn, unsigned *_width, unsigned *_height)
{
    FILE *fp = 0;
    unsigned char header[8];
    unsigned char *data = 0;
    unsigned char **rowptrs = 0;
    png_structp p = 0;
    png_infop pi = 0;

    png_uint_32 width, height;
    int bitdepth, colortype, imethod, cmethod, fmethod, i;

    p = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, 0);
    if(p == 0) {
        LOG("%s: failed to allocate png read struct\n", fn);
        return 0;
    }

    pi = png_create_info_struct(p);
    if(pi == 0) {
        LOG("%s: failed to allocate png info struct\n", fn);
        goto oops;
    }

    fp = android_fopen(fn, "rb");
    if(fp == 0) {
        LOG("%s: failed to open file\n", fn);
        return 0;
    }

    if(fread(header, 8, 1, fp) != 1) {
        LOG("%s: failed to read header\n", fn);
        goto oops;
    }

    if(png_sig_cmp(header, 0, 8)) {
        LOG("%s: header is not a PNG header\n", fn);
        goto oops;
    }

    if(setjmp(png_jmpbuf(p))) {
        LOG("%s: png library error\n", fn);
    oops:
        png_destroy_read_struct(&p, &pi, 0);
        if(fp != 0) fclose(fp);
        if(data != 0) free(data);
        if(rowptrs != 0) free(rowptrs);
        return 0;
    }

    png_init_io(p, fp);
    png_set_sig_bytes(p, 8);

    png_read_info(p, pi);

    png_get_IHDR(p, pi, &width, &height, &bitdepth, &colortype,
                 &imethod, &cmethod, &fmethod);

    switch(colortype){
    case PNG_COLOR_TYPE_PALETTE:
        png_set_palette_to_rgb(p);
        break;

    case PNG_COLOR_TYPE_RGB:
        if(png_get_valid(p, pi, PNG_INFO_tRNS)) {
            png_set_tRNS_to_alpha(p);
        } else {
            png_set_filler(p, 0xff, PNG_FILLER_AFTER);
        }
        break;

    case PNG_COLOR_TYPE_RGB_ALPHA:
        break;

    case PNG_COLOR_TYPE_GRAY:
        if(bitdepth < 8) {
            png_set_expand_gray_1_2_4_to_8(p);
        }

    default:
        LOG("%s: unsupported (grayscale?) color type\n");
        goto oops;
    }

    if(bitdepth == 16) {
        png_set_strip_16(p);
    }

    data = (unsigned char*) malloc((width * 4) * height);
    rowptrs = (unsigned char **) malloc(sizeof(unsigned char*) * height);

    if((data == 0) || (rowptrs == 0)){
        LOG("could not allocate data buffer\n");
        goto oops;
    }

    for(i = 0; i < height; i++) {
        rowptrs[i] = data + ((width * 4) * i);
    }

    png_read_image(p, rowptrs);

    png_destroy_read_struct(&p, &pi, 0);
    fclose(fp);
    if(rowptrs != 0) free(rowptrs);

    *_width = width;
    *_height = height;

    return (void*) data;
}

int write_png_user_function(png_structp p,
                            png_infop pi,
                             unsigned int nChannels,
                             unsigned int width,
                             unsigned int height,
                             SkinRotation rotation,
                             void* pixels) {
    if (nChannels != 3 && nChannels != 4) {
        derror("write_png only support 3 or 4 channel images");
        return 0;
    }
    if (!pixels) {
        derror("Pixels are null.");
        return 0;
    }

    bool isPortrait =
            rotation == SKIN_ROTATION_0 || rotation == SKIN_ROTATION_180;
    unsigned int rows = isPortrait ? height : width;
    unsigned int cols = isPortrait ? width : height;

    if (setjmp(png_jmpbuf(p))) {
        LOG("Failed to set IHDR header\n");
        return 0;
    }
    png_set_IHDR(p, pi, cols, rows, 8,
                 nChannels == 3 ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_RGB_ALPHA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);

#if defined(__APPLE__)
    /*
     * On macOS the compositor keeps Display-P3 pixels for on-screen output.
     * Preserve those pixels in the screenshot and annotate the PNG so viewers
     * do not assume sRGB by default.
     */
    annotate_display_p3_png(p, pi);
#elif defined(_WIN32) || defined(__linux__)
    /*
     * On Windows and Linux, the gfxstream compositor applies an explicit
     * Display-P3 -> sRGB gamut transform to the host window surface. User
     * observation: the raw ColorBuffer bytes returned by the screenshot
     * readback path, written to PNG without further per-pixel conversion,
     * already match what the user sees on screen. We therefore only tag the
     * PNG with an `sRGB` chunk (with a `cHRM`/`gAMA` fallback for older
     * libpng builds) so that viewers interpret the bytes in the standard
     * sRGB color space, which is consistent with the on-screen output.
     */
#if defined(PNG_sRGB_SUPPORTED)
    png_set_sRGB(p, pi, PNG_sRGB_INTENT_PERCEPTUAL);
#else
    png_set_cHRM_fixed(p, pi,
                       31270, 32900, /* white D65 */
                       64000, 33000, /* red       */
                       30000, 60000, /* green     */
                       15000,  6000); /* blue      */
    png_set_gAMA_fixed(p, pi, 45455); /* gamma 2.2 */
#endif /* PNG_sRGB_SUPPORTED */
#endif /* defined(__APPLE__) || (_WIN32 || __linux__) */
    png_write_info(p, pi);

    if (setjmp(png_jmpbuf(p))) {
        LOG("Failed to write a row.\n");
        return 0;
    }
    if (rotation == SKIN_ROTATION_0) {
        unsigned int i = 0;
        for (i = 0; i < height; i++) {
            png_write_row(p, pixels + i * nChannels * width);
        }
    } else {
        char* rowBuffer = malloc(nChannels * cols);
        char* src = NULL;
        // Increment in src after scanning one pixel or finishing one row
        int srcDelta0 = 0;
        int srcDelta1 = 0;
        switch (rotation) {
            case SKIN_ROTATION_0:
                srcDelta0 = 0;
                srcDelta1 = 0;
                src = pixels;
                break;
            case SKIN_ROTATION_90:
                srcDelta0 = -nChannels - nChannels * width;
                srcDelta1 = nChannels + nChannels * width * height;
                src = pixels + nChannels * width * (height - 1);
                break;
            case SKIN_ROTATION_180:
                srcDelta0 = -nChannels * 2;
                srcDelta1 = 0;
                src = pixels + nChannels * (width * height - 1);
                break;
            case SKIN_ROTATION_270:
                srcDelta0 = -nChannels + nChannels * width;
                srcDelta1 = -nChannels - nChannels * width * height;
                src = pixels + nChannels * (width - 1);
                break;
        }
        unsigned int i;
        unsigned int j;
        unsigned int c;
        for (i = 0; i < rows; i++) {
            char* dst = rowBuffer;
            for (j = 0; j < cols; j++) {
                for (c = 0; c < nChannels; c++) {
                    *(dst++) = *(src++);
                }
                src += srcDelta0;
            }
            png_write_row(p, (void*)rowBuffer);
            src += srcDelta1;
        }
        free(rowBuffer);
    }
    if (setjmp(png_jmpbuf(p))) {
        LOG("Failed to write end header\n");
        return 0;
    }
    png_write_end(p, NULL);
    return 1;
}

void savepng(const char* fn,
             unsigned int nChannels,
             unsigned int width,
             unsigned int height,
             SkinRotation rotation,
             void* pixels) {
    if (nChannels != 3 && nChannels != 4) {
        derror("savepng only support 3 or 4 channel images");
    }

    FILE* fp = android_fopen(fn, "wb");
    if (!fp) {
        LOG("Unable to write to file %s.\n", fn);
        return;
    }
    png_structp p =
            png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);

    png_set_write_fn(p, 0, 0, 0);
    if (setjmp(png_jmpbuf(p))) {
        LOG("Unable to initialize png lib.\n");
        return;
    }
    png_init_io(p, fp);


    png_infop pi = png_create_info_struct(p);
    write_png_user_function(p, pi, nChannels, width, height, rotation, pixels);
    png_destroy_write_struct(&p, &pi);

    fclose(fp);
}

static void putUint32_t(unsigned char* dst, uint32_t data) {
    dst[0] = (unsigned char)data;
    dst[1] = (unsigned char)(data >> 8);
    dst[2] = (unsigned char)(data >> 16);
    dst[3] = (unsigned char)(data >> 24);
}

static void putUint16_t(unsigned char* dst, uint16_t data) {
    dst[0] = (unsigned char)data;
    dst[1] = (unsigned char)(data >> 8);
}


void savebmp(const char* fn, unsigned int nChannels, unsigned int width,
        unsigned int height, void* pixels) {
    if (nChannels != 1 && nChannels != 3 && nChannels != 4) {
        derror("savebmp only support 1, 3 or 4 channel images");
        return;
    }
    FILE *fp = android_fopen(fn, "wb");
    if (!fp) {
        LOG("Unable to write to file %s.\n", fn);
        return;
    }
    uint32_t w = (uint32_t)width;
    uint32_t h = (uint32_t)height;
    const uint32_t dibHeaderSize = 40;
    const uint32_t offset = 14 + dibHeaderSize;
    uint32_t imgSize = nChannels * w * h;
    uint32_t fileSize = offset + imgSize;
    uint16_t nClrPln = 1;
    uint16_t nBpp = (uint16_t)nChannels * 8;
    uint32_t comp = 0;
    uint32_t reso = 0;
    uint32_t nClrPalette = 0;
    uint32_t nImptClr = 0;
    unsigned char header[offset];
    header[0] = 'B';
    header[1] = 'M';
    putUint32_t(header + 2, fileSize);
    // bit 6~10 are reserved
    putUint32_t(header + 10, offset);
    // bitmap information header
    putUint32_t(header + 14, dibHeaderSize);
    putUint32_t(header + 18, w);
    putUint32_t(header + 22, h);
    putUint16_t(header + 26, nClrPln);
    putUint16_t(header + 28, nBpp);
    putUint32_t(header + 30, comp);
    putUint32_t(header + 34, imgSize);
    putUint32_t(header + 38, reso);
    putUint32_t(header + 42, reso);
    putUint32_t(header + 46, nClrPalette);
    putUint32_t(header + 50, nImptClr);
    fwrite(header, 1, offset, fp);
    const unsigned char* src = pixels + nChannels * w * (h - 1);
    unsigned char padding[3] = {0, 0, 0};
    unsigned char* data = (unsigned char*)malloc(nChannels * w);
    int paddingBytes = (4 - nChannels * w % 4) % 4;
    int r = 0;
    int c = 0;
    for (r = 0; r < h; r++) {
        if (nChannels == 1) {
            fwrite(src, 1, w, fp);
        } else {
            for (c = 0; c < w; c++) { // flip rgb
                data[c * nChannels + 0] = src[c * nChannels + 2];
                data[c * nChannels + 1] = src[c * nChannels + 1];
                data[c * nChannels + 2] = src[c * nChannels + 0];
                if (nChannels == 4) {
                    data[c * nChannels + 3] = src[c * nChannels + 3];
                }
            }
            fwrite(data, 1, w * nChannels, fp);
        }
        fwrite(padding, 1, paddingBytes, fp);
        src -= w * nChannels;
    }
    free(data);
    fclose(fp);
}

typedef struct
{
    const unsigned char*  base;
    const unsigned char*  end;
    const unsigned char*  cursor;

} PngReader;

static void
png_reader_read_data( png_structp  png_ptr,
                      png_bytep   data,
                      png_size_t  length )
{
  PngReader* reader = png_get_io_ptr(png_ptr);
  png_size_t avail  = (png_size_t)(reader->end - reader->cursor);

  if (avail > length)
      avail = length;

  memcpy( data, reader->cursor, avail );
  reader->cursor += avail;
}


void *readpng(const unsigned char *base, size_t   size, unsigned *_width, unsigned *_height)
{
    PngReader  reader;
    unsigned char *data = 0;
    unsigned char **rowptrs = 0;
    png_structp p = 0;
    png_infop pi = 0;

    png_uint_32 width, height;
    int bitdepth, colortype, imethod, cmethod, fmethod, i;

    p = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, 0);
    if(p == 0) {
        LOG("%s: failed to allocate png read struct\n", fn);
        return 0;
    }

    pi = png_create_info_struct(p);
    if(pi == 0) {
        LOG("%s: failed to allocate png info struct\n", fn);
        goto oops;
    }

    reader.base   = base;
    reader.end    = base + size;
    reader.cursor = base;

    if(size < 8 || png_sig_cmp((unsigned char*)base, 0, 8)) {
        LOG("%s: header is not a PNG header\n", fn);
        goto oops;
    }

    reader.cursor += 8;

    if(setjmp(png_jmpbuf(p))) {
        LOG("%s: png library error\n", fn);
    oops:
        png_destroy_read_struct(&p, &pi, 0);
        if(data != 0) free(data);
        if(rowptrs != 0) free(rowptrs);
        return 0;
    }

    png_set_read_fn (p, &reader, png_reader_read_data);
    png_set_sig_bytes(p, 8);

    png_read_info(p, pi);

    png_get_IHDR(p, pi, &width, &height, &bitdepth, &colortype,
                 &imethod, &cmethod, &fmethod);

    switch(colortype){
    case PNG_COLOR_TYPE_PALETTE:
        png_set_palette_to_rgb(p);
        break;

    case PNG_COLOR_TYPE_RGB:
        if(png_get_valid(p, pi, PNG_INFO_tRNS)) {
            png_set_tRNS_to_alpha(p);
        } else {
            png_set_filler(p, 0xff, PNG_FILLER_AFTER);
        }
        break;

    case PNG_COLOR_TYPE_RGB_ALPHA:
        break;

    case PNG_COLOR_TYPE_GRAY:
        if(bitdepth < 8) {
            png_set_expand_gray_1_2_4_to_8(p);
        }

    default:
        LOG("%s: unsupported (grayscale?) color type\n");
        goto oops;
    }

    if(bitdepth == 16) {
        png_set_strip_16(p);
    }

    data    = (unsigned char*) malloc((width * 4) * height);
    rowptrs = (unsigned char **) malloc(sizeof(unsigned char*) * height);

    if((data == 0) || (rowptrs == 0)){
        LOG("could not allocate data buffer\n");
        goto oops;
    }

    for(i = 0; i < height; i++) {
        rowptrs[i] = data + ((width * 4) * i);
    }

    png_read_image(p, rowptrs);

    png_destroy_read_struct(&p, &pi, 0);
    if(rowptrs != 0) free(rowptrs);

    *_width = width;
    *_height = height;

    return (void*) data;
}


#if 0
int main(int argc, char **argv)
{
    unsigned w,h;
    unsigned char *data;

    if(argc < 2) return 0;


    data = loadpng(argv[1], &w, &h);

    if(data != 0) {
        printf("w: %d  h: %d\n", w, h);
    }

    return 0;
}
#endif
