#include "OpenglInfo.h"

#include "aemu/base/files/PathUtils.h"
#include "aemu/base/GLObjectCounter.h"
#include "aemu/base/system/System.h"

#ifdef _WIN32
#include "aemu/base/SharedLibrary.h"
#endif

#include "host-common/GraphicsAgentFactory.h"
#include "host-common/MultiDisplay.h"
#include "host-common/multi_display_agent.h"
#include "host-common/opengl/misc.h"
#include "host-common/window_agent.h"
#include "host-common/misc.h"

//Do not modify the order of these two header files
#include "vulkan_gfxstream_structure_type.h"
#include "FrameBuffer.h"
#include "OpenGLESDispatch/OpenGLDispatchLoader.h"


#ifdef _MSC_VER
#include "aemu/base/msvc.h"
#else
#include <sys/time.h>
#endif

static void setupStandaloneLibrarySearchPaths() {
#ifdef _WIN32
    std::string lib64Path("lib64");
    std::string lib64SwiftshaderPath = android::base::PathUtils::join(lib64Path, "gles_swiftshader");
    android::base::SharedLibrary::addLibrarySearchPath(lib64Path.c_str());
    android::base::SharedLibrary::addLibrarySearchPath(lib64SwiftshaderPath.c_str());

    const auto egl = gfxstream::gl::LazyLoadedEGLDispatch::get();
    egl->eglAddLibrarySearchPathANDROID(lib64Path.c_str());
    egl->eglAddLibrarySearchPathANDROID(lib64SwiftshaderPath.c_str());
#endif
}

namespace emugl{
OpenglInfo::OpenglInfo()
{
    setupStandaloneLibrarySearchPaths();
    emugl::setGLObjectCounter(android::base::GLObjectCounter::get());
    emugl::set_emugl_window_operations(*getGraphicsAgents()->emu);
    emugl::set_emugl_multi_display_operations(
            *getGraphicsAgents()->multi_display);
    const gfxstream::gl::EGLDispatch* egl =
            gfxstream::gl::LazyLoadedEGLDispatch::get();
    const gfxstream::gl::GLESv2Dispatch* glesv2 =
            gfxstream::gl::LazyLoadedGLESv2Dispatch::get();

    if (!egl) {
        printf("opengl info egl is null");
        return;
    }
    if (!glesv2) {
        printf("opengl info glesv2 is null");
        return;
    }

    gfxstream::FrameBuffer::initialize(256, 256, {}, false, false);

    const char *glVendor = nullptr, *glRenderer = nullptr, *glVersion = nullptr;
    gfxstream::FrameBuffer::getFB()->getGLStrings(&glVendor, &glRenderer,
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
