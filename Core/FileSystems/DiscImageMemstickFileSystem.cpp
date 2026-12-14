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

#include <algorithm>
#include <cstring>
#include <memory>

#include "ext/xxhash.h"

#include "Common/File/DirListing.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/FileSystems/BlockDevices.h"
#include "Core/FileSystems/DiscImageMemstickFileSystem.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/Loaders.h"

// The XMB reads every entry when it opens the list.
static constexpr size_t MAX_IMAGES = 150;
// Images that aren't PSP games (other consoles' discs, UMD Video) don't count towards MAX_IMAGES,
// but have to be opened to find out.
static constexpr size_t MAX_IMAGES_TO_OPEN = 200;
static constexpr s64 MAX_PART_SIZE = 16 * 1024 * 1024;

static const char * const EBOOT_NAME = "EBOOT.PBP";

// In PBP order, up to the program.
static const char * const g_partFiles[PBP_EXECUTABLE_PSP] = {
	"/PSP_GAME/PARAM.SFO",
	"/PSP_GAME/ICON0.PNG",
	"/PSP_GAME/ICON1.PMF",
	"/PSP_GAME/PIC0.PNG",
	"/PSP_GAME/PIC1.PNG",
	"/PSP_GAME/SND0.AT3",
};

static std::vector<u8> ReadDiscFile(IFileSystem *disc, const char *name) {
	std::vector<u8> data;
	const PSPFileInfo info = disc->GetFileInfo(name);
	if (!info.exists || info.size <= 0 || info.size > MAX_PART_SIZE) {
		return data;
	}
	const int handle = disc->OpenFile(name, FILEACCESS_READ);
	if (handle < 0) {
		return data;
	}
	data.resize((size_t)info.size);
	if (disc->ReadFile(handle, data.data(), info.size) != data.size()) {
		data.clear();
	}
	disc->CloseFile(handle);
	return data;
}

// Opens a disc image for as long as it takes to read a few files from it.
class ScopedDiscImage {
public:
	ScopedDiscImage(const Path &path) : loader_(ConstructFileLoader(path)) {
		std::string error;
		std::shared_ptr<BlockDevice> device(ConstructBlockDevice(loader_.get(), &error));
		if (device) {
			disc_ = std::make_unique<ISOFileSystem>(&handles_, device);
		} else {
			WARN_LOG(Log::FileSystem, "XMB game list: couldn't open %s: %s", path.ToVisualString().c_str(), error.c_str());
		}
	}
	// Null if it couldn't be opened.
	IFileSystem *Get() { return disc_.get(); }

private:
	SequentialHandleAllocator handles_;
	std::unique_ptr<FileLoader> loader_;  // The block device uses it but doesn't own it.
	std::unique_ptr<ISOFileSystem> disc_;
};

// The disc's PARAM.SFO, changed to what the XMB accepts for a game on the memory stick. Empty if
// it's not valid.
static std::vector<u8> ConvertParamSFO(const std::vector<u8> &discSFO, const Path &path) {
	ParamSFOData sfo;
	if (!sfo.ReadSFO(discSFO)) {
		return std::vector<u8>();
	}
	// With the disc's UG, the XMB says "This game cannot be started. The data is corrupted."
	sfo.SetValue("CATEGORY", "MG", 4);
	// It also refuses a game that needs newer firmware than what's installed, which we don't.
	sfo.SetValue("PSP_SYSTEM_VER", "1.00", 8);
	if (sfo.GetValueString("TITLE").empty()) {
		sfo.SetValue("TITLE", path.GetFilename(), 128);
	}
	u8 *data;
	size_t size;
	sfo.WriteSFO(&data, &size);
	std::vector<u8> result(data, data + size);
	delete[] data;
	return result;
}

u32 DiscImageMemstickFileSystem::Image::PartOffset(int part) const {
	u32 offset = sizeof(PBPHeader);
	for (int i = 0; i < part; i++) {
		offset += parts[i].size;
	}
	return offset;
}

DiscImageMemstickFileSystem::DiscImageMemstickFileSystem(IHandleAllocator *hAlloc, const Path &basePath, FileSystemFlags flags, const Path &imageDir)
	: DirectoryFileSystem(hAlloc, basePath, flags), alloc_(hAlloc) {
	// The XMB takes a few seconds to get to its game list, so start reading the images now.
	scanThread_ = std::thread([this, imageDir] {
		SetCurrentThreadName("DiscImageScan");
		AndroidJNIThreadContext jniContext;
		Scan(imageDir);
	});
}

DiscImageMemstickFileSystem::~DiscImageMemstickFileSystem() {
	cancelScan_ = true;
	WaitForScan();
}

void DiscImageMemstickFileSystem::WaitForScan() {
	if (scanThread_.joinable()) {
		scanThread_.join();
	}
}

void DiscImageMemstickFileSystem::Scan(const Path &imageDir) {
	const double startTime = time_now_d();

	std::vector<File::FileInfo> files;
	File::GetFilesInDir(imageDir, &files, "iso:cso:zso:chd:", 0, std::string_view(), &cancelScan_);
	files.erase(std::remove_if(files.begin(), files.end(), [](const File::FileInfo &file) {
		return file.isDirectory;
	}), files.end());
	// If there are too many, list the newest ones.
	std::stable_sort(files.begin(), files.end(), [](const File::FileInfo &a, const File::FileInfo &b) {
		return a.mtime > b.mtime;
	});

	size_t opened = 0;
	for (const File::FileInfo &file : files) {
		if (cancelScan_ || images_.size() >= MAX_IMAGES || opened >= MAX_IMAGES_TO_OPEN) {
			break;
		}
		opened++;
		ScopedDiscImage image(file.fullName);
		IFileSystem *disc = image.Get();
		if (!disc) {
			continue;
		}

		Image entry;
		entry.path = file.fullName;
		entry.imageSize = file.size;
		entry.parts[PBP_PARAM_SFO].data = ConvertParamSFO(ReadDiscFile(disc, g_partFiles[PBP_PARAM_SFO]), file.fullName);
		if (entry.parts[PBP_PARAM_SFO].data.empty()) {
			// Not a PSP game.
			continue;
		}
		// The XMB reads the icon for the list, and the rest when the game is selected.
		entry.parts[PBP_ICON0_PNG].data = ReadDiscFile(disc, g_partFiles[PBP_ICON0_PNG]);
		entry.parts[PBP_PARAM_SFO].size = (u32)entry.parts[PBP_PARAM_SFO].data.size();
		entry.parts[PBP_ICON0_PNG].size = (u32)entry.parts[PBP_ICON0_PNG].data.size();
		for (int i = PBP_ICON1_PMF; i <= PBP_SND0_AT3; i++) {
			const PSPFileInfo info = disc->GetFileInfo(g_partFiles[i]);
			if (info.exists && info.size > 0 && info.size <= MAX_PART_SIZE) {
				entry.parts[i].size = (u32)info.size;
			}
		}
		// Just enough to look like a program.
		std::vector<u8> &program = entry.parts[PBP_EXECUTABLE_PSP].data;
		program.resize(0x150);
		memcpy(program.data(), "~PSP", 4);
		entry.parts[PBP_EXECUTABLE_PSP].size = (u32)program.size();

		// The name comes from the image's, so that it stays the same when others are added or removed:
		// the XMB uses the path to get back to the game it launched.
		const std::string name = file.fullName.GetFilename();
		u32 hash = XXH32(name.data(), name.size(), 0);
		do {
			entry.folder = StringFromFormat("PPSSPP_%08X", hash++);
		} while (std::any_of(images_.begin(), images_.end(), [&](const Image &other) { return other.folder == entry.folder; }));

		const time_t atime = (time_t)file.atime;
		const time_t ctime = (time_t)file.ctime;
		const time_t mtime = (time_t)file.mtime;
		localtime_r(&atime, &entry.atime);
		localtime_r(&ctime, &entry.ctime);
		localtime_r(&mtime, &entry.mtime);
		images_.push_back(std::move(entry));
	}
	INFO_LOG(Log::FileSystem, "XMB game list: %d of %d disc images in %s, took %0.2f s", (int)images_.size(), (int)files.size(),
		imageDir.ToVisualString().c_str(), time_now_d() - startTime);
}

static std::vector<std::string_view> SplitPath(std::string_view path) {
	std::vector<std::string_view> components;
	SplitString(path, '/', components);
	components.erase(std::remove_if(components.begin(), components.end(), [](std::string_view component) {
		return component.empty();
	}), components.end());
	return components;
}

static bool IsInGameFolder(const std::vector<std::string_view> &components) {
	return components.size() >= 2 && equalsNoCase(components[0], "PSP") && equalsNoCase(components[1], "GAME");
}

DiscImageMemstickFileSystem::PathKind DiscImageMemstickFileSystem::Classify(std::string_view path, size_t *index) {
	const std::vector<std::string_view> components = SplitPath(path);
	if (!IsInGameFolder(components) || components.size() < 3 || components.size() > 4 || !startsWithNoCase(components[2], "PPSSPP_")) {
		return PathKind::REAL;
	}
	if (components.size() == 4 && !equalsNoCase(components[3], EBOOT_NAME)) {
		return PathKind::REAL;
	}
	WaitForScan();
	for (size_t i = 0; i < images_.size(); i++) {
		if (equalsNoCase(components[2], images_[i].folder)) {
			*index = i;
			return components.size() == 4 ? PathKind::IMAGE_EBOOT : PathKind::IMAGE_FOLDER;
		}
	}
	return PathKind::REAL;
}

PSPFileInfo DiscImageMemstickFileSystem::MakeInfo(const Image &image, PathKind kind) {
	PSPFileInfo info;
	info.exists = true;
	info.access = 0777;
	info.atime = image.atime;
	info.ctime = image.ctime;
	info.mtime = image.mtime;
	if (kind == PathKind::IMAGE_FOLDER) {
		info.name = image.folder;
		info.type = FILETYPE_DIRECTORY;
	} else {
		info.name = EBOOT_NAME;
		info.type = FILETYPE_NORMAL;
		info.size = image.FileSize();
	}
	return info;
}

std::vector<PSPFileInfo> DiscImageMemstickFileSystem::GetDirListing(std::string_view path, bool *exists) {
	size_t index;
	if (Classify(path, &index) == PathKind::IMAGE_FOLDER) {
		std::vector<PSPFileInfo> listing;
		for (const char *name : { ".", ".." }) {
			PSPFileInfo info = MakeInfo(images_[index], PathKind::IMAGE_FOLDER);
			info.name = name;
			listing.push_back(info);
		}
		listing.push_back(MakeInfo(images_[index], PathKind::IMAGE_EBOOT));
		if (exists) {
			*exists = true;
		}
		return listing;
	}

	std::vector<PSPFileInfo> listing = DirectoryFileSystem::GetDirListing(path, exists);
	const std::vector<std::string_view> components = SplitPath(path);
	if (IsInGameFolder(components) && components.size() == 2) {
		WaitForScan();
		// Before the real folders, after "." and "..".
		size_t insertPos = 0;
		while (insertPos < listing.size() && (listing[insertPos].name == "." || listing[insertPos].name == "..")) {
			insertPos++;
		}
		std::vector<PSPFileInfo> imageFolders;
		imageFolders.reserve(images_.size());
		for (const Image &image : images_) {
			imageFolders.push_back(MakeInfo(image, PathKind::IMAGE_FOLDER));
		}
		listing.insert(listing.begin() + insertPos, imageFolders.begin(), imageFolders.end());
	}
	return listing;
}

int DiscImageMemstickFileSystem::OpenFile(std::string filename, FileAccess access, const char *devicename) {
	size_t index;
	if (Classify(filename, &index) != PathKind::IMAGE_EBOOT) {
		return DirectoryFileSystem::OpenFile(filename, access, devicename);
	}
	if (access & FILEACCESS_WRITE) {
		return SCE_KERNEL_ERROR_ERRNO_READ_ONLY;
	}
	const u32 handle = alloc_->GetNewHandle();
	openImages_[handle] = { index, 0 };
	return handle;
}

void DiscImageMemstickFileSystem::CloseFile(u32 handle) {
	if (openImages_.erase(handle)) {
		alloc_->FreeHandle(handle);
		return;
	}
	DirectoryFileSystem::CloseFile(handle);
}

// Reads the parts that Scan didn't, and lets go of those of the last image this was called for.
void DiscImageMemstickFileSystem::LoadParts(size_t index) {
	if (loadedIndex_ == (int)index) {
		return;
	}
	if (loadedIndex_ >= 0) {
		for (int i = PBP_ICON1_PMF; i <= PBP_SND0_AT3; i++) {
			images_[loadedIndex_].parts[i].data = std::vector<u8>();
		}
	}
	loadedIndex_ = (int)index;

	Image &image = images_[index];
	ScopedDiscImage disc(image.path);
	if (!disc.Get()) {
		return;
	}
	for (int i = PBP_ICON1_PMF; i <= PBP_SND0_AT3; i++) {
		Part &part = image.parts[i];
		if (part.size != 0) {
			part.data = ReadDiscFile(disc.Get(), g_partFiles[i]);
			// The XMB has the size from Scan, whatever happened to the image since.
			part.data.resize(part.size);
		}
	}
}

size_t DiscImageMemstickFileSystem::ReadFile(u32 handle, u8 *pointer, s64 size) {
	auto iter = openImages_.find(handle);
	if (iter == openImages_.end()) {
		return DirectoryFileSystem::ReadFile(handle, pointer, size);
	}

	const size_t index = iter->second.image;
	const Image &image = images_[index];
	const s64 begin = iter->second.pos;
	const s64 end = std::min(begin + size, image.FileSize());
	if (end <= begin) {
		return 0;
	}

	PBPHeader header{};
	memcpy(header.magic, "\0PBP", 4);
	header.version = 0x00010000;
	for (int i = 0; i < (int)ARRAY_SIZE(header.offsets); i++) {
		header.offsets[i] = image.PartOffset(i);
	}
	if (begin < header.offsets[PBP_EXECUTABLE_PSP] && end > header.offsets[PBP_ICON1_PMF]) {
		LoadParts(index);
	}

	// What comes after the parts is only there for the size, and reads as zeroes.
	memset(pointer, 0, (size_t)(end - begin));
	const auto copyOverlap = [&](s64 offset, const u8 *data, size_t dataSize) {
		const s64 from = std::max(begin, offset);
		const s64 to = std::min(end, offset + (s64)dataSize);
		if (from < to) {
			memcpy(pointer + (from - begin), data + (from - offset), (size_t)(to - from));
		}
	};
	copyOverlap(0, (const u8 *)&header, sizeof(header));
	for (int i = 0; i < NUM_PARTS; i++) {
		copyOverlap(header.offsets[i], image.parts[i].data.data(), image.parts[i].data.size());
	}
	iter->second.pos = end;
	return (size_t)(end - begin);
}

size_t DiscImageMemstickFileSystem::ReadFile(u32 handle, u8 *pointer, s64 size, int &usec) {
	if (openImages_.find(handle) == openImages_.end()) {
		return DirectoryFileSystem::ReadFile(handle, pointer, size, usec);
	}
	return ReadFile(handle, pointer, size);
}

// The images can't be opened for writing.
size_t DiscImageMemstickFileSystem::WriteFile(u32 handle, const u8 *pointer, s64 size) {
	if (openImages_.find(handle) == openImages_.end()) {
		return DirectoryFileSystem::WriteFile(handle, pointer, size);
	}
	return 0;
}

size_t DiscImageMemstickFileSystem::WriteFile(u32 handle, const u8 *pointer, s64 size, int &usec) {
	if (openImages_.find(handle) == openImages_.end()) {
		return DirectoryFileSystem::WriteFile(handle, pointer, size, usec);
	}
	return 0;
}

size_t DiscImageMemstickFileSystem::SeekFile(u32 handle, s64 position, FileMove type) {
	auto iter = openImages_.find(handle);
	if (iter == openImages_.end()) {
		return DirectoryFileSystem::SeekFile(handle, position, type);
	}
	s64 pos = position;
	if (type == FILEMOVE_CURRENT) {
		pos += iter->second.pos;
	} else if (type == FILEMOVE_END) {
		pos += images_[iter->second.image].FileSize();
	}
	if (pos < 0) {
		return (size_t)-1;
	}
	iter->second.pos = pos;
	return (size_t)pos;
}

PSPFileInfo DiscImageMemstickFileSystem::GetFileInfo(std::string filename) {
	size_t index;
	const PathKind kind = Classify(filename, &index);
	if (kind == PathKind::REAL) {
		return DirectoryFileSystem::GetFileInfo(filename);
	}
	return MakeInfo(images_[index], kind);
}

PSPFileInfo DiscImageMemstickFileSystem::GetFileInfoByHandle(u32 handle) {
	auto iter = openImages_.find(handle);
	if (iter == openImages_.end()) {
		return DirectoryFileSystem::GetFileInfoByHandle(handle);
	}
	return MakeInfo(images_[iter->second.image], PathKind::IMAGE_EBOOT);
}

bool DiscImageMemstickFileSystem::OwnsHandle(u32 handle) {
	return openImages_.find(handle) != openImages_.end() || DirectoryFileSystem::OwnsHandle(handle);
}

Path DiscImageMemstickFileSystem::GetDiscImage(std::string_view path) {
	size_t index;
	if (Classify(path, &index) != PathKind::IMAGE_EBOOT) {
		return Path();
	}
	return images_[index].path;
}
