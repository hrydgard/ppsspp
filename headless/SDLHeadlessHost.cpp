// Copyright (c) 2017- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

#ifdef SDL

#include <cstdio>

#include "ppsspp_config.h"
#if PPSSPP_PLATFORM(MAC)
#include "SDL2/SDL.h"
#else
#include "SDL.h"
#endif

#include "headless/SDLHeadlessHost.h"
#include "headless/VulkanHeadlessContext.h"
#include "Common/GPU/OpenGL/GLCommon.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/GPU/thin3d_create.h"
#include "Common/GPU/OpenGL/GLRenderManager.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/GraphicsContext.h"
#include "Common/TimeUtil.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "GPU/GPUState.h"

#if PPSSPP_PLATFORM(MAC)
#include "Common/StringUtils.h"
// After glew, which has its own definitions of what this would include.
#include <OpenGL/OpenGL.h>
#endif

const bool WINDOW_VISIBLE = false;
const int WINDOW_WIDTH = 480;
const int WINDOW_HEIGHT = 272;

SDL_Window *CreateHiddenWindow() {
	Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_BORDERLESS;
	if (!WINDOW_VISIBLE) {
		flags |= SDL_WINDOW_HIDDEN;
	}
	return SDL_CreateWindow("PPSSPPHeadless", 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT, flags);
}

class GLDummyGraphicsContext : public GraphicsContext {
public:
	GLDummyGraphicsContext() {
	}
	~GLDummyGraphicsContext() { delete draw_; }

	bool InitFromRenderThread(std::string *errorMessage) override;

	void ShutdownFromRenderThread() override {
		delete draw_;
		draw_ = nullptr;

		SDL_GL_DeleteContext(glContext_);
		glContext_ = nullptr;
		SDL_DestroyWindow(screen_);
		screen_ = nullptr;

		SDL_Quit();
	}

	Draw::DrawContext *GetDrawContext() override {
		return draw_;
	}

	void ThreadStart() override {
		renderManager_->ThreadStart(draw_);
	}

	bool ThreadFrame(bool waitIfEmpty) override {
		return renderManager_->ThreadFrame(waitIfEmpty);
	}

	void ThreadEnd() override {
		renderManager_->ThreadEnd();
	}

	void Shutdown() override {}
	void Resize() override {}

private:
	Draw::DrawContext *draw_ = nullptr;
	GLRenderManager *renderManager_ = nullptr;
	SDL_Window *screen_;
	SDL_GLContext glContext_;
};

bool GLDummyGraphicsContext::InitFromRenderThread(std::string *errorMessage) {
	SDL_Init(SDL_INIT_VIDEO);

	// TODO
	//SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	//SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	//SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);

	SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

	screen_ = CreateHiddenWindow();
	if (!screen_) {
		const char *err = SDL_GetError();
		printf("Failed to create offscreen window: %s\n", err ? err : "(unknown error)");
		return false;
	}
	glContext_ = SDL_GL_CreateContext(screen_);
	if (!glContext_) {
		const char *err = SDL_GetError();
		printf("Failed to create GL context: %s\n", err ? err : "(unknown error)");
		return false;
	}

	// Ensure that the swap interval is set after context creation (needed for kmsdrm)
	SDL_GL_SetSwapInterval(0);

#ifndef USING_GLES2
	// Some core profile drivers elide certain extensions from GL_EXTENSIONS/etc.
	// glewExperimental allows us to force GLEW to search for the pointers anyway.
	if (gl_extensions.IsCoreContext)
		glewExperimental = true;
	if (GLEW_OK != glewInit()) {
		printf("Failed to initialize glew!\n");
		return false;
	}
	// Unfortunately, glew will generate an invalid enum error, ignore.
	if (gl_extensions.IsCoreContext)
		glGetError();

	if (GLEW_VERSION_2_0) {
		printf("OpenGL 2.0 or higher.\n");
	} else {
		printf("Sorry, this program requires OpenGL 2.0.\n");
		return false;
	}
#endif

	CheckGLExtensions();
	draw_ = Draw::T3DCreateGLContext(false);
	renderManager_ = (GLRenderManager *)draw_->GetNativeObject(Draw::NativeObject::RENDER_MANAGER);
	renderManager_->SetInflightFrames(g_Config.iInflightFrames);
	SetGPUBackend(GPUBackend::OPENGL);
	bool success = draw_->CreatePresets();
	_assert_(success);
	renderManager_->SetSwapFunction([&]() {
		SDL_GL_SwapWindow(screen_);
	});
	return success;
}

#if PPSSPP_PLATFORM(MAC)

// Bound by the GL backend wherever it would bind the default framebuffer.
extern GLuint g_defaultFBO;

// Backported from later versions for benchmarking: SDL can't make its window off the main thread
// on macOS, so OpenGL gets a CGL context without a drawable instead, rendering into a framebuffer
// object of its own that stands in for the backbuffer. Core profile, like the SDL app on macOS.
class CGLHeadlessGraphicsContext : public GraphicsContext {
public:
	~CGLHeadlessGraphicsContext() { delete draw_; }

	bool InitFromRenderThread(std::string *errorMessage) override;
	void ShutdownFromRenderThread() override;

	Draw::DrawContext *GetDrawContext() override {
		return draw_;
	}

	void ThreadStart() override {
		renderManager_->ThreadStart(draw_);
	}

	bool ThreadFrame(bool waitIfEmpty) override {
		return renderManager_->ThreadFrame(waitIfEmpty);
	}

	void ThreadEnd() override {
		renderManager_->ThreadEnd();
	}

	void Shutdown() override {}
	void Resize() override {}

private:
	Draw::DrawContext *draw_ = nullptr;
	GLRenderManager *renderManager_ = nullptr;
	CGLContextObj context_ = nullptr;
	GLuint fbo_ = 0;
	GLuint colorBuffer_ = 0;
	GLuint depthStencilBuffer_ = 0;
};

bool CGLHeadlessGraphicsContext::InitFromRenderThread(std::string *errorMessage) {
	const CGLPixelFormatAttribute attributes[] = {
		kCGLPFAAccelerated,
		kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_GL4_Core,
		kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
		kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
		(CGLPixelFormatAttribute)0,
	};
	CGLPixelFormatObj pixelFormat = nullptr;
	GLint formatCount = 0;
	if (CGLChoosePixelFormat(attributes, &pixelFormat, &formatCount) != kCGLNoError || !pixelFormat) {
		*errorMessage = "CGLChoosePixelFormat failed";
		return false;
	}
	CGLError err = CGLCreateContext(pixelFormat, nullptr, &context_);
	CGLDestroyPixelFormat(pixelFormat);
	if (err != kCGLNoError) {
		*errorMessage = StringFromFormat("CGLCreateContext failed: %s", CGLErrorString(err));
		return false;
	}
	CGLSetCurrentContext(context_);

	// Core profile drivers leave some extensions out of the list, so glew has to look for them anyway.
	SetGLCoreContext(true);
	glewExperimental = true;
	if (glewInit() != GLEW_OK) {
		*errorMessage = "Failed to initialize glew";
		return false;
	}
	// glew causes an invalid enum error with core profiles, ignore it.
	glGetError();

	glGenRenderbuffers(1, &colorBuffer_);
	glBindRenderbuffer(GL_RENDERBUFFER, colorBuffer_);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, WINDOW_WIDTH, WINDOW_HEIGHT);
	glGenRenderbuffers(1, &depthStencilBuffer_);
	glBindRenderbuffer(GL_RENDERBUFFER, depthStencilBuffer_);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, WINDOW_WIDTH, WINDOW_HEIGHT);
	glGenFramebuffers(1, &fbo_);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colorBuffer_);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthStencilBuffer_);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		*errorMessage = "The offscreen framebuffer is incomplete";
		return false;
	}
	g_defaultFBO = fbo_;

	CheckGLExtensions();
	SetGPUBackend(GPUBackend::OPENGL);
	draw_ = Draw::T3DCreateGLContext(false);
	renderManager_ = (GLRenderManager *)draw_->GetNativeObject(Draw::NativeObject::RENDER_MANAGER);
	renderManager_->SetInflightFrames(g_Config.iInflightFrames);
	bool success = draw_->CreatePresets();
	_assert_(success);
	// Nothing to swap. Flushing keeps the frames moving like a swap would.
	renderManager_->SetSwapFunction([]() {
		glFlush();
	});
	return success;
}

void CGLHeadlessGraphicsContext::ShutdownFromRenderThread() {
	delete draw_;
	draw_ = nullptr;

	g_defaultFBO = 0;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDeleteFramebuffers(1, &fbo_);
	glDeleteRenderbuffers(1, &colorBuffer_);
	glDeleteRenderbuffers(1, &depthStencilBuffer_);
	CGLSetCurrentContext(nullptr);
	CGLDestroyContext(context_);
	context_ = nullptr;
}

#endif

bool SDLHeadlessHost::InitGraphics(std::string *error_message, GraphicsContext **ctx, GPUCore core) {
	if (core == GPUCORE_VULKAN) {
#if PPSSPP_PLATFORM(MAC)
		// MoltenVK's console logging would mix into the output.
		setenv("MVK_CONFIG_LOG_LEVEL", "1", 0);
#endif
		*ctx = CreateVulkanHeadlessContext(error_message);
		gfx_ = *ctx;
		return *ctx != nullptr;
	}

#if PPSSPP_PLATFORM(MAC)
	GraphicsContext *graphicsContext = new CGLHeadlessGraphicsContext();
#else
	GraphicsContext *graphicsContext = new GLDummyGraphicsContext();
#endif
	*ctx = graphicsContext;
	gfx_ = graphicsContext;

	std::thread th([&]{
		// This is the "EmuThread".
		SetCurrentThreadName("SDL-EmuThread");

		while (threadState_ == RenderThreadState::IDLE)
			sleep_ms(1, "sdl-idle-poll");
		threadState_ = RenderThreadState::STARTING;

		std::string err;
		if (!gfx_->InitFromRenderThread(&err)) {
			threadState_ = RenderThreadState::START_FAILED;
			return;
		}
		gfx_->ThreadStart();
		threadState_ = RenderThreadState::STARTED;

		while (threadState_ != RenderThreadState::STOP_REQUESTED) {
			if (!gfx_->ThreadFrame(true)) {
				break;
			}
		}

		threadState_ = RenderThreadState::STOPPING;
		gfx_->ThreadEnd();
		gfx_->ShutdownFromRenderThread();
		threadState_ = RenderThreadState::STOPPED;
	});
	th.detach();

	threadState_ = RenderThreadState::START_REQUESTED;
	while (threadState_ == RenderThreadState::START_REQUESTED || threadState_ == RenderThreadState::STARTING)
		sleep_ms(1, "sdl-start-poll");

	return threadState_ == RenderThreadState::STARTED;
}

void SDLHeadlessHost::ShutdownGraphics() {
	if (!gfx_) {
		return;
	}
	// Vulkan has no render thread here (its render manager runs its own).
	while (threadState_ != RenderThreadState::IDLE && threadState_ != RenderThreadState::STOPPED && threadState_ != RenderThreadState::START_FAILED)
		sleep_ms(1, "sdl-stop-poll");

	gfx_->Shutdown();
	delete gfx_;
	gfx_ = nullptr;
}

void SDLHeadlessHost::SwapBuffers() {
}

#endif
