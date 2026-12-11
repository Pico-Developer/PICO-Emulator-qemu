#include "OpenglInfo.h"

#include "aemu/base/files/PathUtils.h"
#include "aemu/base/GLObjectCounter.h"
#include "aemu/base/system/System.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include "host-common/GraphicsAgentFactory.h"
#include "host-common/MultiDisplay.h"
#include "host-common/multi_display_agent.h"
#include "host-common/window_agent.h"
#include "host-common/misc.h"

//Do not modify the order of these two header files
#include "vulkan_gfxstream_structure_type.h"
#include "frame_buffer.h"
#include "OpenGLESDispatch/OpenGLDispatchLoader.h"


#ifdef _MSC_VER
#include "aemu/base/msvc.h"
#else
#include <sys/time.h>
#endif

#ifdef _WIN32
static void addDllSearchDirectory(const std::string& path) {
    const auto widePath = android::base::PathUtils::asUnicodePath(path.c_str());
    if (!AddDllDirectory(widePath.c_str())) {
        const DWORD error = GetLastError();
        fprintf(stderr, "AddDllDirectory failed for %s: %lu\n", path.c_str(),
                error);
    }
}
#endif

static void setupStandaloneLibrarySearchPaths() {
#ifdef _WIN32
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                  LOAD_LIBRARY_SEARCH_USER_DIRS)) {
        fprintf(stderr, "SetDefaultDllDirectories failed: %lu\n",
                GetLastError());
        return;
    }

    const std::string lib64Path = android::base::PathUtils::join(
            android::base::getProgramDirectory(), "lib64");
    addDllSearchDirectory(lib64Path);
    addDllSearchDirectory(
            android::base::PathUtils::join(lib64Path, "gles_angle"));
#endif
}

namespace emugl{
OpenglInfo::OpenglInfo()
{
    setupStandaloneLibrarySearchPaths();
    emugl::set_emugl_window_operations(*getGraphicsAgents()->emu);
    emugl::set_emugl_multi_display_operations(
            *getGraphicsAgents()->multi_display);
    const gfxstream::host::gl::EGLDispatch* egl =
            gfxstream::host::gl::LazyLoadedEGLDispatch::get();
    const gfxstream::host::gl::GLESv2Dispatch* glesv2 =
            gfxstream::host::gl::LazyLoadedGLESv2Dispatch::get();

    if (!egl) {
        printf("opengl info egl is null");
        return;
    }
    if (!glesv2) {
        printf("opengl info glesv2 is null");
        return;
    }

    gfxstream::host::FrameBuffer::initialize(256, 256, {}, false);

    const char *glVendor = nullptr, *glRenderer = nullptr, *glVersion = nullptr;
    gfxstream::host::FrameBuffer::getFB()->getDeviceInfo(&glVendor, &glRenderer,
                                                  &glVersion);
    printf("glvendor: %s; renderer: %s, glversion: %s\n", glVendor, glRenderer, glVersion);
    m_glVendor = glVendor;
    m_glRenderer = glRenderer;
    m_glVersion = glVersion;
}

OpenglInfo* OpenglInfo::getInstance()
{
    static OpenglInfo mOpenglInfo;
    return &mOpenglInfo;
}

}
