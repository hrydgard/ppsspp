
#include "Common/Log.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/System.h"
#include "Common/GPU/OpenGL/GLFeatures.h"

#if PPSSPP_PLATFORM(SWITCH)
#include "Common/GPU/OpenGL/GLCommon.h"
#include <glsym/rglgen.h>
// not in libretro-common's glsym map (GLSwitch.h)
PPSSPP_PFNGLCLIPCONTROLPROC ppsspp_glClipControl;
#endif
#include "libretro/LibretroGLContext.h"

bool LibretroGLContext::InitAPI(void *wnd, std::string *deviceName, std::string *error_message) {
	if (!LibretroHWRenderContext::InitHW(false))
		return false;

	g_Config.iGPUBackend = (int)GPUBackend::OPENGL;
	return true;
}

void LibretroGLContext::CreateDrawContext() {
#if PPSSPP_PLATFORM(SWITCH)
    // No glew here - entry points come from eglGetProcAddress through glsym.
    if (!glewInitDone) {
#ifdef __SWITCH2__
        // A dynamic core: EGL is the frontend's
        auto getProcAddress = hw_render_.get_proc_address;
#else
        auto getProcAddress = &eglGetProcAddress;
#endif
        rglgen_resolve_symbols((rglgen_proc_address_t)getProcAddress);
        ppsspp_glClipControl = (PPSSPP_PFNGLCLIPCONTROLPROC)getProcAddress("glClipControl");
        glewInitDone = true;
    }
#elif !defined(USING_GLES2)
    // Some core profile drivers elide certain extensions from GL_EXTENSIONS/etc.
    // glewExperimental allows us to force GLEW to search for the pointers anyway.
    if (gl_extensions.IsCoreContext)
        glewExperimental = true;
    if (GLEW_OK != glewInit()) {
        printf("Failed to initialize glew!\n");
    }
    // Unfortunately, glew will generate an invalid enum error, ignore.
    if (gl_extensions.IsCoreContext)
        glGetError();
#endif

    CheckGLExtensions();
    draw_ = Draw::T3DCreateGLContext(false);
    renderManager_ = (GLRenderManager *)draw_->GetNativeObject(Draw::NativeObject::RENDER_MANAGER);
    renderManager_->SetInflightFrames(g_Config.iInflightFrames);
    SetGPUBackend(GPUBackend::OPENGL);
}

void LibretroGLContext::DestroyDrawContext() {
	LibretroHWRenderContext::DestroyDrawContext();
	renderManager_ = nullptr;
}

void LibretroGLContext::NotifyEmuThreadExit() {
   renderManager_->NotifyEmuThreadExit();
}
