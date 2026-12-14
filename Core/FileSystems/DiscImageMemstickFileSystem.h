// Copyright (c) 2012- PPSSPP Project.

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

#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "Common/File/Path.h"
#include "Core/ELF/PBPReader.h"
#include "Core/FileSystems/DirectoryFileSystem.h"

// The memory stick as the XMB sees it: the real one, plus a made-up folder in PSP/GAME for each PSP
// disc image in a folder on the host, so that they show up in the XMB's game list. Such a folder
// holds an EBOOT.PBP with the disc's PARAM.SFO, icon, background and so on, but no program. When the
// XMB launches it, GetDiscImage says which image to boot. Nothing is written to the real memory stick.
// No DoState, since there are no savestates on the XMB.
class DiscImageMemstickFileSystem : public DirectoryFileSystem {
public:
	DiscImageMemstickFileSystem(IHandleAllocator *hAlloc, const Path &basePath, FileSystemFlags flags, const Path &imageDir);
	~DiscImageMemstickFileSystem();

	std::vector<PSPFileInfo> GetDirListing(std::string_view path, bool *exists = nullptr) override;
	int      OpenFile(std::string filename, FileAccess access, const char *devicename = nullptr) override;
	void     CloseFile(u32 handle) override;
	size_t   ReadFile(u32 handle, u8 *pointer, s64 size) override;
	size_t   ReadFile(u32 handle, u8 *pointer, s64 size, int &usec) override;
	size_t   WriteFile(u32 handle, const u8 *pointer, s64 size) override;
	size_t   WriteFile(u32 handle, const u8 *pointer, s64 size, int &usec) override;
	size_t   SeekFile(u32 handle, s64 position, FileMove type) override;
	PSPFileInfo GetFileInfo(std::string filename) override;
	PSPFileInfo GetFileInfoByHandle(u32 handle) override;
	bool     OwnsHandle(u32 handle) override;

	Path GetDiscImage(std::string_view path) override;

private:
	// All the parts of a PBP except the last, which makes up the rest of the size.
	static constexpr int NUM_PARTS = PBP_UNKNOWN_PSAR;

	struct Part {
		u32 size = 0;
		std::vector<u8> data;  // Not always in memory, see LoadParts.
	};

	struct Image {
		Path path;
		std::string folder;  // The name of the made-up folder.
		u64 imageSize = 0;
		tm atime{};
		tm ctime{};
		tm mtime{};
		Part parts[NUM_PARTS];

		u32 PartOffset(int part) const;
		s64 FileSize() const { return PartOffset(NUM_PARTS) + (s64)imageSize; }
	};

	struct OpenImageEntry {
		size_t image;
		s64 pos;
	};

	// What a path is.
	enum class PathKind {
		REAL,
		IMAGE_FOLDER,
		IMAGE_EBOOT,
	};

	void Scan(const Path &imageDir);  // Runs on scanThread_.
	void WaitForScan();
	PathKind Classify(std::string_view path, size_t *index);
	void LoadParts(size_t index);
	static PSPFileInfo MakeInfo(const Image &image, PathKind kind);

	IHandleAllocator *alloc_;
	std::map<u32, OpenImageEntry> openImages_;

	std::thread scanThread_;
	bool cancelScan_ = false;
	std::vector<Image> images_;  // Belongs to the scan thread until WaitForScan returns.
	int loadedIndex_ = -1;  // The image that has all its parts in memory.
};
