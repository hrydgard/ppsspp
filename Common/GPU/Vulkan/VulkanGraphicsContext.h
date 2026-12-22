// Copyright (c) 2015- PPSSPP Project.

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

#pragma once

#include "Common/GPU/GraphicsContext.h"
#include "Common/GPU/thin3d.h"

class VulkanContext;
class VulkanRenderManager;

class VulkanGraphicsContext : public GraphicsContext {
public:
	VulkanGraphicsContext() : draw_(nullptr) {}

	// Renders into images of this size instead of a window's swapchain, for when there's nothing to
	// present to (headless). Call before InitAPI. InitSurface then ignores the window system.
	void SetOffscreen(int width, int height) {
		offscreenWidth_ = width;
		offscreenHeight_ = height;
	}

	bool InitAPI(void *wnd, std::string *deviceName, std::string *errorMessage) override;
	bool InitSurface(WindowSystem winsys, void *data1, void *data2, std::string *errorMessage) override;
	void ShutdownSurface() override;
	void ShutdownAPI() override;
	void Resize() override;
	void Poll() override;

	void NotifyWindowRestored() override {
		windowRestored_ = true;
	}

	void *GetAPIContext() override;

	Draw::DrawContext *GetDrawContext() override { return draw_; }
private:
	Draw::DrawContext *draw_;
	VulkanContext *vulkan_ = nullptr;
	VulkanRenderManager *renderManager_ = nullptr;
	bool windowRestored_ = false;
	// Set when recreating the swapchain failed, to when to try again.
	double swapchainRetryTime_ = 0.0;
	int offscreenWidth_ = 0;
	int offscreenHeight_ = 0;
	// Presenting to an OpenXR swapchain instead of the window.
	bool vr_ = false;
};
