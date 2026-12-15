// Copyright (c) 2016- PPSSPP Project.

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
#include <new>

#include "ppsspp_config.h"

#include <png.h>
#include <zstd.h>

#include "ext/basis_universal/basisu_transcoder.h"
#include "ext/basis_universal/basisu_file_headers.h"

#include "GPU/Common/ReplacedTexture.h"
#include "GPU/Common/TextureReplacer.h"
#include "Core/Util/PathUtil.h"

#include "Common/Data/Format/DDSLoad.h"
#include "Common/Data/Format/ZIMLoad.h"
#include "Common/Data/Format/PNGLoad.h"
#include "Common/Thread/Waitable.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/Log.h"
#include "Common/TimeUtil.h"

#define MK_FOURCC(str) (str[0] | ((uint8_t)str[1] << 8) | ((uint8_t)str[2] << 16) | ((uint8_t)str[3] << 24))

static ReplacedImageType IdentifyMagic(const uint8_t magic[4]) {
	if (memcmp((const char *)magic, "ZIMG", 4) == 0)
		return ReplacedImageType::ZIM;
	else if (magic[0] == 0x89 && strncmp((const char *)&magic[1], "PNG", 3) == 0)
		return ReplacedImageType::PNG;
	else if (memcmp((const char *)magic, "DDS ", 4) == 0)
		return ReplacedImageType::DDS;
	else if (magic[0] == 's' && magic[1] == 'B') {
		uint16_t ver = magic[2] | (magic[3] << 8);
		if (ver >= 0x10) {
			return ReplacedImageType::BASIS;
		}
	} else if (memcmp((const char *)magic, "\xabKTX", 4) == 0) {
		// Technically, should read 12 bytes here, but this'll do.
		return ReplacedImageType::KTX2;
	}
	return ReplacedImageType::INVALID;
}

static const uint8_t KTX2_IDENTIFIER[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
static const uint32_t VK_FORMAT_R8_UNORM_VALUE = 9;
static const uint32_t KTX2_SUPERCOMPRESSION_NONE = 0;
static const uint32_t KTX2_SUPERCOMPRESSION_ZSTD = 2;
// The KTX2 header is followed by this index of data/descriptor offsets (80 bytes in total),
// and then one entry per mip level, level 0 first.
static const size_t KTX2_LEVEL_INDEX_OFFSET = sizeof(KTXHeader) + 32;

struct KTX2LevelIndexEntry {
	uint64_t byteOffset;
	uint64_t byteLength;
	uint64_t uncompressedByteLength;
};

// Indexed replacements can be a lossless KTX2: one byte per texel (R8_UNORM), optionally zstd compressed.
static bool IsSupportedIndexedKTX2(const KTXHeader &header, std::string *reason) {
	if (memcmp(header.identifier, KTX2_IDENTIFIER, sizeof(KTX2_IDENTIFIER)) != 0) {
		*reason = "not a KTX2 file";
	} else if (header.vkFormat != VK_FORMAT_R8_UNORM_VALUE) {
		*reason = "the format must be R8_UNORM (one lossless byte per texel)";
	} else if (header.pixelWidth == 0 || header.pixelHeight == 0 || header.pixelWidth > 8192 || header.pixelHeight > 8192) {
		*reason = "unsupported dimensions";
	} else if (header.pixelDepth > 1 || header.layerCount > 1 || header.faceCount != 1) {
		*reason = "arrays, cubemaps and 3D textures are not supported";
	} else if (header.levelCount == 0) {
		*reason = "the mip levels must be stored";
	} else if (header.supercompressionScheme != KTX2_SUPERCOMPRESSION_NONE && header.supercompressionScheme != KTX2_SUPERCOMPRESSION_ZSTD) {
		*reason = "only no supercompression and zstd are supported";
	} else {
		return true;
	}
	return false;
}

static ReplacedImageType Identify(VFSBackend *vfs, VFSOpenFile *openFile, std::string *outMagic) {
	uint8_t magic[4];
	if (vfs->Read(openFile, magic, 4) != 4) {
		*outMagic = "FAIL";
		return ReplacedImageType::INVALID;
	}
	// Turn the signature into a readable string that we can display in an error message.
	*outMagic = std::string((const char *)magic, 4);
	for (int i = 0; i < outMagic->size(); i++) {
		if ((s8)(*outMagic)[i] < 32) {
			(*outMagic)[i] = '_';
		}
	}
	vfs->Rewind(openFile);
	return IdentifyMagic(magic);
}

class ReplacedTextureTask : public Task {
public:
	ReplacedTextureTask(VFSBackend *vfs, ReplacedTexture &tex, LimitedWaitable *w) : vfs_(vfs), tex_(tex), waitable_(w) {}

	TaskType Type() const override { return TaskType::IO_BLOCKING; }
	TaskPriority Priority() const override { return TaskPriority::NORMAL; }

	void Run() override {
		tex_.Prepare(vfs_);
		waitable_->Notify();
	}

private:
	VFSBackend *vfs_;
	ReplacedTexture &tex_;
	LimitedWaitable *waitable_;
};

ReplacedTexture::ReplacedTexture(VFSBackend *vfs, const ReplacementDesc &desc) : vfs_(vfs), desc_(desc) {
	logId_ = desc.logId;
}

ReplacedTexture::~ReplacedTexture() {
	if (threadWaitable_) {
		SetState(ReplacementState::CANCEL_INIT);

		threadWaitable_->WaitAndRelease();
		threadWaitable_ = nullptr;
	}

	ReleaseLevels();
}

void ReplacedTexture::ReleaseLevels() {
	for (auto &level : levels_) {
		// vfs_ is null after Unload(), which has already released them.
		if (vfs_ && level.fileRef) {
			vfs_->ReleaseFile(level.fileRef);
		}
		level.fileRef = nullptr;
	}
	levels_.clear();
}

void ReplacedTexture::Unload() {
	if (threadWaitable_) {
		// The task holds its own copy of the VFS pointer, so it has to finish first.
		threadWaitable_->WaitAndRelease();
		threadWaitable_ = nullptr;
	}

	ReleaseLevels();
	data_.clear();
	fmt = Draw::DataFormat::UNDEFINED;
	alphaStatus_ = TextureAlpha::Any;
	if (State() != ReplacementState::UNLOADED) {
		SetState(ReplacementState::UNLOADED);
	}
	vfs_ = nullptr;
}

void ReplacedTexture::PurgeIfNotUsedSinceTime(double t) {
	if (State() != ReplacementState::ACTIVE) {
		return;
	}

	// If there's some leftover threadWaitable, get rid of it.
	if (threadWaitable_) {
		if (threadWaitable_->WaitFor(0.0)) {
			delete threadWaitable_;
			threadWaitable_ = nullptr;
			// Continue with purging.
		} else {
			// Try next time.
			return;
		}
	}

	// This is the only place except shutdown where a texture can transition
	// from ACTIVE to anything else, so we don't actually need to lock here.
	if (lastUsed_ >= t) {
		return;
	}

	data_.clear();
	ReleaseLevels();
	fmt = Draw::DataFormat::UNDEFINED;
	alphaStatus_ = TextureAlpha::Any;

	// This means we have to reload.  If we never purge any, there's no need.
	SetState(ReplacementState::UNLOADED);
}

// This can only return true if ACTIVE or NOT_FOUND.
bool ReplacedTexture::Poll(double budget) {
	_assert_(vfs_ != nullptr);

	double now = time_now_d();

	switch (State()) {
	case ReplacementState::ACTIVE:
	case ReplacementState::NOT_FOUND:
		if (threadWaitable_) {
			if (!threadWaitable_->WaitFor(budget)) {
				lastUsed_ = now;
				return false;
			}
			// Successfully waited! Can get rid of it.
			threadWaitable_->WaitAndRelease();
			threadWaitable_ = nullptr;
		}
		lastUsed_ = now;
		return true;
	case ReplacementState::CANCEL_INIT:
	case ReplacementState::PENDING:
		return false;
	case ReplacementState::UNLOADED:
		// We're gonna need to spawn a task.
		break;
	default:
		break;
	}

	lastUsed_ = now;

	// Let's not even start a new texture if we're already behind.
	// Note that 0.0 is used as a signalling value that we don't want to wait (just handling already finished textures).
	if (budget < 0.0)
		return false;

	_assert_(!threadWaitable_);
	threadWaitable_ = new LimitedWaitable();
	SetState(ReplacementState::PENDING);
	g_threadManager.EnqueueTask(new ReplacedTextureTask(vfs_, *this, threadWaitable_));
	if (threadWaitable_->WaitFor(budget)) {
		// If we successfully wait here, we're done. The thread will set state accordingly.
		_assert_(State() == ReplacementState::ACTIVE || State() == ReplacementState::NOT_FOUND || State() == ReplacementState::CANCEL_INIT);
		delete threadWaitable_;
		threadWaitable_ = nullptr;
		return true;
	}
	// Still pending on thread.
	return false;
}

inline uint32_t RoundUpTo4(uint32_t value) {
	return (value + 3) & ~3;
}

void ReplacedTexture::Prepare(VFSBackend *vfs) {
	if (!vfs) {
		// Replacement was switched off while this was queued. Nothing to load from any more.
		SetState(ReplacementState::NOT_FOUND);
		return;
	}

	this->vfs_ = vfs;

	std::unique_lock<std::mutex> lock(lock_);

	fmt = Draw::DataFormat::UNDEFINED;

	Draw::DataFormat pixelFormat;
	LoadLevelResult result = LoadLevelResult::LOAD_ERROR;
	if (desc_.filenames.empty()) {
		result = LoadLevelResult::DONE;
	}
	for (int i = 0; i < std::min(MAX_REPLACEMENT_MIP_LEVELS, (int)desc_.filenames.size()); ++i) {
		if (State() == ReplacementState::CANCEL_INIT) {
			break;
		}

		if (desc_.filenames[i].empty()) {
			// Out of valid mip levels.  Bail out.
			break;
		}

		std::string path(desc_.filenames[i]);
		// Defense in depth: skip filenames that could escape the pack dir. Like a missing file, this ends
		// the levels (without any, the texture is NOT_FOUND).
		if (HasParentDirComponent(path)) {
			ERROR_LOG(Log::TexReplacement, "Ignoring texture filename with parent dir component: %s", path.c_str());
			result = LoadLevelResult::DONE;
			break;
		}
		VFSFileReference *fileRef = vfs_->GetFile(path.c_str());
		if (!fileRef) {
			if (i == 0) {
				INFO_LOG(Log::TexReplacement, "Texture replacement file '%s' not found in %s", desc_.filenames[i].c_str(), vfs_->toString().c_str());
				// No file at all. Mark as NOT_FOUND.
				SetState(ReplacementState::NOT_FOUND);
				return;
			}
			// If the file doesn't exist, let's just bail immediately here.
			// Mark as DONE, not error.
			result = LoadLevelResult::DONE;
			break;
		}

		if (i == 0) {
			fmt = Draw::DataFormat::R8G8B8A8_UNORM;
		}

		const size_t levelsBefore = levels_.size();
		try {
			result = LoadLevelData(fileRef, desc_.filenames[i], i, &pixelFormat);
		} catch (const std::bad_alloc &) {
			// A level can need hundreds of MB, which a 32-bit process often can't get. Drop what
			// this file added (a DDS or KTX2 adds several levels) and keep the levels from before,
			// or fall back to the original texture.
			ERROR_LOG(Log::TexReplacement, "Out of memory loading texture replacement %s", desc_.filenames[i].c_str());
			levels_.resize(levelsBefore);
			if (data_.size() > (size_t)i) {
				data_.resize(i);
			}
			result = LoadLevelResult::LOAD_ERROR;
		}
		// A level that got loaded owns the reference. Otherwise (error, or nothing to load) it's ours to free.
		bool kept = false;
		for (const ReplacedTextureLevel &level : levels_) {
			kept = kept || level.fileRef == fileRef;
		}
		if (!kept) {
			vfs_->ReleaseFile(fileRef);
		}
		if (result == LoadLevelResult::DONE) {
			// Loaded all the levels we're gonna get.
			fmt = pixelFormat;
			break;
		} else if (result == LoadLevelResult::CONTINUE) {
			if (i == 0) {
				fmt = pixelFormat;
			} else {
				if (fmt != pixelFormat) {
					ERROR_LOG(Log::TexReplacement, "Replacement mipmap %d doesn't have the same pixel format as mipmap 0. Stopping.", i);
					break;
				}
			}
		} else {
			// Error state.
			break;
		}
	}

	if (levels_.empty()) {
		// No replacement found.
		std::string name = TextureReplacer::HashName(desc_.cacheKey, 0);
		if (result == LoadLevelResult::LOAD_ERROR) {
			WARN_LOG(Log::TexReplacement, "Failed to load replacement texture '%s'", name.c_str());
		}
		SetState(ReplacementState::NOT_FOUND);
		return;
	}

	// Update the level dimensions.
	for (ReplacedTextureLevel &level : levels_) {
		level.fullW = (level.w * desc_.w) / desc_.newW;
		level.fullH = (level.h * desc_.h) / desc_.newH;

		int blockSize;
		bool bc = Draw::DataFormatIsBlockCompressed(fmt, &blockSize);
		if (!bc) {
			level.fullDataSize = level.fullW * level.fullH * 4;
		} else {
			level.fullDataSize = RoundUpTo4(level.fullW) * RoundUpTo4(level.fullH) * blockSize / 16;
		}
	}

	SetState(ReplacementState::ACTIVE);

	// the caller calls threadWaitable->notify().
}

// Returns true if Prepare should keep calling this to load more levels.
ReplacedTexture::LoadLevelResult ReplacedTexture::LoadLevelData(VFSFileReference *fileRef, const std::string &filename, int mipLevel, Draw::DataFormat *pixelFormat) {
	bool good = false;

	if (data_.size() <= mipLevel) {
		data_.resize(mipLevel + 1);
	}

	if (!vfs_) {
		ERROR_LOG(Log::TexReplacement, "Unexpected null vfs_ pointer in LoadLevelData");
		return LoadLevelResult::LOAD_ERROR;
	}

	ReplacedTextureLevel level;
	size_t fileSize;
	VFSOpenFile *openFile = vfs_->OpenFileForRead(fileRef, &fileSize);
	// Prepare catches std::bad_alloc from the big allocations below. Close the file if that
	// unwinds through here.
	struct FileCloser {
		VFSBackend *vfs;
		VFSOpenFile *file;
		~FileCloser() {
			if (file) {
				vfs->CloseFile(file);
			}
		}
	} fileCloser{ vfs_, openFile };
	auto closeFile = [&]() {
		vfs_->CloseFile(openFile);
		fileCloser.file = nullptr;
	};
	if (!openFile) {
		// File missing, no more levels. This is alright.
		return LoadLevelResult::DONE;
	}

	std::string magic;
	ReplacedImageType imageType = Identify(vfs_, openFile, &magic);

	if (desc_.indexed && imageType != ReplacedImageType::PNG && imageType != ReplacedImageType::KTX2) {
		ERROR_LOG(Log::TexReplacement, "Indexed replacement %s must be a palette or grayscale PNG, or an R8 KTX2", filename.c_str());
		closeFile();
		return LoadLevelResult::LOAD_ERROR;
	}

	// Disallow mixing image formats across mip levels: a KTX2/DDS container
	// manages its own mip chain, so mixing one in at a higher mip level
	// would corrupt the shared level data layout.
	if (mipLevel == 0) {
		firstImageType_ = imageType;
	} else if (imageType != firstImageType_) {
		WARN_LOG(Log::TexReplacement, "Replacement mipmap %d uses image format %d, but mip 0 uses %d. Stopping.", mipLevel, (int)imageType, (int)firstImageType_);
		closeFile();
		return LoadLevelResult::DONE;
	}

	bool ddsDX10 = false;
	int numMips = 1;

	if (imageType == ReplacedImageType::KTX2) {
		KTXHeader header;
		good = vfs_->Read(openFile, &header, sizeof(header)) == sizeof(header);

		level.w = header.pixelWidth;
		level.h = header.pixelHeight;
		numMips = header.levelCount;

		// Additional quick checks
		good = good && header.layerCount <= 1;

		if (good && desc_.indexed) {
			std::string reason;
			if (!IsSupportedIndexedKTX2(header, &reason)) {
				ERROR_LOG(Log::TexReplacement, "Indexed replacement %s can't be used: %s", filename.c_str(), reason.c_str());
				good = false;
			}
			*pixelFormat = Draw::DataFormat::R8G8B8A8_UNORM;
		}
	} else if (imageType == ReplacedImageType::BASIS) {
		WARN_LOG(Log::TexReplacement, "The basis texture format is not supported. Use KTX2 (basisu texture.png -uastc -ktx2 -mipmap)");

		// We simply don't support basis files currently.
		good = false;
	} else if (imageType == ReplacedImageType::DDS) {
		DDSHeader header;
		DDSHeaderDXT10 header10{};
		good = vfs_->Read(openFile, &header, sizeof(header)) == sizeof(header);

		*pixelFormat = Draw::DataFormat::UNDEFINED;
		u32 format;
		if (good && (header.ddspf.dwFlags & DDPF_FOURCC)) {
			char *fcc = (char *)&header.ddspf.dwFourCC;
			// INFO_LOG(Log::TexReplacement, "DDS fourcc: %c%c%c%c", fcc[0], fcc[1], fcc[2], fcc[3]);
			if (header.ddspf.dwFourCC == MK_FOURCC("DX10")) {
				ddsDX10 = true;
				good = good && vfs_->Read(openFile, &header10, sizeof(header10)) == sizeof(header10);
				format = header10.dxgiFormat;
				switch (format) {
				case 71: // DXGI_FORMAT_BC1_UNORM
				case 72: // DXGI_FORMAT_BC1_UNORM_SRGB
					if (!desc_.formatSupport.bc123) {
						WARN_LOG(Log::TexReplacement, "BC1 format not supported, skipping texture");
						good = false;
					}
					*pixelFormat = Draw::DataFormat::BC1_RGBA_UNORM_BLOCK;
					break;
				case 74: // DXGI_FORMAT_BC2_UNORM
				case 75: // DXGI_FORMAT_BC2_UNORM_SRGB
					if (!desc_.formatSupport.bc123) {
						WARN_LOG(Log::TexReplacement, "BC2 format not supported, skipping texture");
						good = false;
					}
					*pixelFormat = Draw::DataFormat::BC2_UNORM_BLOCK;
					break;
				case 77: // DXGI_FORMAT_BC3_UNORM
				case 78: // DXGI_FORMAT_BC3_UNORM_SRGB
					if (!desc_.formatSupport.bc123) {
						WARN_LOG(Log::TexReplacement, "BC3 format not supported, skipping texture");
						good = false;
					}
					*pixelFormat = Draw::DataFormat::BC3_UNORM_BLOCK;
					break;
				case 98: // DXGI_FORMAT_BC7_UNORM:
				case 99: // DXGI_FORMAT_BC7_UNORM_SRGB:
					if (!desc_.formatSupport.bc7) {
						WARN_LOG(Log::TexReplacement, "BC7 format not supported, skipping texture");
						good = false;
					}
					*pixelFormat = Draw::DataFormat::BC7_UNORM_BLOCK;
					break;
				default:
					WARN_LOG(Log::TexReplacement, "DXGI pixel format %d not supported.", header10.dxgiFormat);
					good = false;
				}
			} else {
				if (!desc_.formatSupport.bc123) {
					WARN_LOG(Log::TexReplacement, "BC1-3 formats not supported");
					good = false;
				}
				format = header.ddspf.dwFourCC;
				// OK, there are a number of possible formats we might have ended up with. We choose just a few
				// to support for now.
				switch (format) {
				case MK_FOURCC("DXT1"):
					*pixelFormat = Draw::DataFormat::BC1_RGBA_UNORM_BLOCK;
					break;
				case MK_FOURCC("DXT3"):
					*pixelFormat = Draw::DataFormat::BC2_UNORM_BLOCK;
					break;
				case MK_FOURCC("DXT5"):
					*pixelFormat = Draw::DataFormat::BC3_UNORM_BLOCK;
					break;
				default:
					ERROR_LOG(Log::TexReplacement, "DDS pixel format not supported.");
					good = false;
				}
			}
		} else if (good) {
			ERROR_LOG(Log::TexReplacement, "DDS non-fourCC format not supported.");
			good = false;
		}

		level.w = header.dwWidth;
		level.h = header.dwHeight;
		numMips = header.dwMipMapCount;
	} else if (imageType == ReplacedImageType::ZIM) {
		uint32_t ignore = 0;
		struct ZimHeader {
			uint32_t magic;
			uint32_t w;
			uint32_t h;
			uint32_t flags;
		} header;
		good = vfs_->Read(openFile, &header, sizeof(header)) == sizeof(header);
		level.w = header.w;
		level.h = header.h;
		good = good && (header.flags & ZIM_FORMAT_MASK) == ZIM_RGBA8888;
		*pixelFormat = Draw::DataFormat::R8G8B8A8_UNORM;
	} else if (imageType == ReplacedImageType::PNG) {
		PNGHeaderPeek headerPeek;
		good = vfs_->Read(openFile, &headerPeek, sizeof(headerPeek)) == sizeof(headerPeek);
		if (good && headerPeek.IsValidPNGHeader()) {
			level.w = headerPeek.Width();
			level.h = headerPeek.Height();
			good = true;
			// colorType 0 is grayscale, 3 is palette.
			if (desc_.indexed && ((headerPeek.colorType != 0 && headerPeek.colorType != 3) || headerPeek.bitDepth > 8)) {
				ERROR_LOG(Log::TexReplacement, "Indexed replacement %s must be a palette or grayscale PNG of at most 8 bits", filename.c_str());
				good = false;
			}
		} else {
			ERROR_LOG(Log::TexReplacement, "Could not get PNG dimensions: %s (zip)", filename.c_str());
			good = false;
		}
		*pixelFormat = Draw::DataFormat::R8G8B8A8_UNORM;
	} else {
		ERROR_LOG(Log::TexReplacement, "Could not load texture replacement info: %s - unsupported format %s", filename.c_str(), magic.c_str());
	}

	// The sizes come straight from the file headers, and everything below sizes buffers from them.
	if (good && (level.w <= 0 || level.h <= 0 || level.w > 8192 || level.h > 8192)) {
		ERROR_LOG(Log::TexReplacement, "Replacement texture %s has a bad size: %dx%d", filename.c_str(), level.w, level.h);
		good = false;
	}

	// TODO: We no longer really need to have a split in this function, the upper and lower parts can be merged now.

	if (good && mipLevel != 0 && levels_.empty()) {
		// The top level didn't load, so there's no size to check a mip against.
		good = false;
	} else if (good && mipLevel != 0) {
		// If loading a low mip directly (through png most likely), check that the mipmap size is correct.
		// Can't load mips of the wrong size.
		if (level.w != std::max(1, (levels_[0].w >> mipLevel)) || level.h != std::max(1, (levels_[0].h >> mipLevel))) {
			WARN_LOG(Log::TexReplacement, "Replacement mipmap invalid: size=%dx%d, expected=%dx%d (level %d)",
				level.w, level.h, levels_[0].w >> mipLevel, levels_[0].h >> mipLevel, mipLevel);
			good = false;
		}
	}

	if (!good) {
		closeFile();
		return LoadLevelResult::LOAD_ERROR;
	}

	vfs_->Rewind(openFile);

	level.fileRef = fileRef;

	if (imageType == ReplacedImageType::KTX2 && desc_.indexed) {
		std::vector<uint8_t> buffer;
		buffer.resize(fileSize);
		buffer.resize(vfs_->Read(openFile, &buffer[0], buffer.size()));
		closeFile();

		KTXHeader header{};
		std::string reason;
		if (buffer.size() < KTX2_LEVEL_INDEX_OFFSET) {
			reason = "the file is truncated";
		} else {
			memcpy(&header, buffer.data(), sizeof(header));
			IsSupportedIndexedKTX2(header, &reason);
		}
		const int numMips = reason.empty() ? std::max(1, std::min((int)header.levelCount, MAX_REPLACEMENT_MIP_LEVELS - mipLevel)) : 0;
		if (reason.empty() && buffer.size() < KTX2_LEVEL_INDEX_OFFSET + numMips * sizeof(KTX2LevelIndexEntry)) {
			reason = "the file is truncated";
		}

		std::vector<ReplacedTextureLevel> newLevels;
		if (reason.empty() && (size_t)(mipLevel + numMips) > data_.size()) {
			data_.resize(mipLevel + numMips);
		}
		for (int i = 0; reason.empty() && i < numMips; i++) {
			KTX2LevelIndexEntry entry;
			memcpy(&entry, buffer.data() + KTX2_LEVEL_INDEX_OFFSET + i * sizeof(entry), sizeof(entry));

			const int w = std::max(1, level.w >> i);
			const int h = std::max(1, level.h >> i);
			const size_t texels = (size_t)w * h;
			if (entry.byteOffset > buffer.size() || entry.byteLength > buffer.size() - entry.byteOffset) {
				reason = "a mip level is outside the file";
				break;
			}

			std::vector<uint8_t> &out = data_[mipLevel + i];
			const uint8_t *src = buffer.data() + entry.byteOffset;
			if (header.supercompressionScheme == KTX2_SUPERCOMPRESSION_ZSTD) {
				out.resize(texels);
				const size_t decoded = ZSTD_decompress(out.data(), texels, src, (size_t)entry.byteLength);
				if (ZSTD_isError(decoded) || decoded != texels) {
					reason = "a mip level didn't decompress to the expected size";
				}
			} else if (entry.byteLength == texels) {
				out.assign(src, src + texels);
			} else {
				reason = "a mip level has an unexpected size";
			}

			ReplacedTextureLevel mip = level;
			mip.w = w;
			mip.h = h;
			if (i != 0) {
				mip.fileRef = nullptr;  // We only provide a fileref on level 0 if we have mipmaps.
			}
			newLevels.push_back(mip);
		}

		if (!reason.empty()) {
			ERROR_LOG(Log::TexReplacement, "Could not load indexed texture replacement %s: %s", filename.c_str(), reason.c_str());
			for (size_t i = mipLevel; i < data_.size(); i++) {
				data_[i].clear();
			}
			return LoadLevelResult::LOAD_ERROR;
		}

		// The palette decides the alpha.
		alphaStatus_ = TextureAlpha::Any;
		levels_.insert(levels_.end(), newLevels.begin(), newLevels.end());
		return LoadLevelResult::DONE;  // don't read more levels
	} else if (imageType == ReplacedImageType::KTX2) {
		// Just slurp the whole file in one go and feed to the decoder.
		std::vector<uint8_t> buffer;
		buffer.resize(fileSize);
		buffer.resize(vfs_->Read(openFile, &buffer[0], buffer.size()));
		closeFile();

		basist::ktx2_transcoder transcoder;
		if (!transcoder.init(buffer.data(), (int)buffer.size())) {
			WARN_LOG(Log::TexReplacement, "Error reading KTX file");
			return LoadLevelResult::LOAD_ERROR;
		}

		// Figure out the target format.
		basist::transcoder_texture_format transcoderFormat;
		if (transcoder.is_etc1s()) {
			// We only support opaque colors with this compression method.
			alphaStatus_ = TextureAlpha::Solid;
			// Let's pick a suitable compatible format.
			if (desc_.formatSupport.bc123) {
				transcoderFormat = basist::transcoder_texture_format::cTFBC1;
				*pixelFormat = Draw::DataFormat::BC1_RGBA_UNORM_BLOCK;
			} else if (desc_.formatSupport.etc2) {
				transcoderFormat = basist::transcoder_texture_format::cTFETC1_RGB;
				*pixelFormat = Draw::DataFormat::ETC2_R8G8B8_UNORM_BLOCK;
			} else {
				// Transcode to RGBA8 instead as a fallback. A bit slow and takes a lot of memory, but better than nothing.
				WARN_LOG(Log::TexReplacement, "Replacement texture format not supported - transcoding to RGBA8888");
				transcoderFormat = basist::transcoder_texture_format::cTFRGBA32;
				*pixelFormat = Draw::DataFormat::R8G8B8A8_UNORM;
			}
		} else if (transcoder.is_uastc()) {
			// TODO: Try to recover some indication of alpha from the actual data blocks.
			alphaStatus_ = TextureAlpha::Any;
			// Let's pick a suitable compatible format.
			if (desc_.formatSupport.bc7) {
				transcoderFormat = basist::transcoder_texture_format::cTFBC7_RGBA;
				*pixelFormat = Draw::DataFormat::BC7_UNORM_BLOCK;
			} else if (desc_.formatSupport.astc) {
				transcoderFormat = basist::transcoder_texture_format::cTFASTC_4x4_RGBA;
				*pixelFormat = Draw::DataFormat::ASTC_4x4_UNORM_BLOCK;
			} else {
				// Transcode to RGBA8 instead as a fallback. A bit slow and takes a lot of memory, but better than nothing.
				WARN_LOG(Log::TexReplacement, "Replacement texture format not supported - transcoding to RGBA8888");
				transcoderFormat = basist::transcoder_texture_format::cTFRGBA32;
				*pixelFormat = Draw::DataFormat::R8G8B8A8_UNORM;
			}
		} else {
			WARN_LOG(Log::TexReplacement, "PPSSPP currently only supports KTX for basis/UASTC textures. This may change in the future.");
			return LoadLevelResult::LOAD_ERROR;
		}

		int blockSize = 0;
		bool bc = Draw::DataFormatIsBlockCompressed(*pixelFormat, &blockSize);
		_dbg_assert_(bc || *pixelFormat == Draw::DataFormat::R8G8B8A8_UNORM);

		if (bc && ((level.w & 3) != 0 || (level.h & 3) != 0)) {
			WARN_LOG(Log::TexReplacement, "Block compressed replacement texture '%s' not divisible by 4x4 (%dx%d). In D3D11 (only!) we will have to expand (potentially causing glitches).", filename.c_str(), level.w, level.h);
		}

		// Cap the mip count (attacker-controlled header field) and make sure
		// data_ is large enough for mipLevel + numMips; otherwise the loop
		// below indexes past the end of data_.
		numMips = std::max(1, std::min(numMips, MAX_REPLACEMENT_MIP_LEVELS - mipLevel));
		if ((size_t)(mipLevel + numMips) > data_.size()) {
			data_.resize(mipLevel + numMips);
		}

		basist::ktx2_transcoder_state transcodeState;  // Each thread needs one of these.

		transcoder.start_transcoding();
		levels_.reserve(numMips);
		for (int i = 0; i < numMips; i++) {
			std::vector<uint8_t> &out = data_[mipLevel + i];

			basist::ktx2_image_level_info levelInfo{};
			bool result = transcoder.get_image_level_info(levelInfo, i, 0, 0);
			_dbg_assert_(result);

			size_t dataSizeBytes = (size_t)levelInfo.m_total_blocks * blockSize;
			size_t outputSize = levelInfo.m_total_blocks;
			size_t outputPitch = levelInfo.m_num_blocks_x;
			// Support transcoded-to-RGBA8888 images too.
			if (!bc) {
				dataSizeBytes = (size_t)levelInfo.m_orig_width * levelInfo.m_orig_height * 4;
				outputSize = (size_t)levelInfo.m_orig_width * levelInfo.m_orig_height;
				outputPitch = levelInfo.m_orig_width;
			}
			out.resize(dataSizeBytes);

			transcodeState.clear();
			if (!result || dataSizeBytes == 0 || !transcoder.transcode_image_level(i, 0, 0, &out[0], (uint32_t)outputSize, transcoderFormat, 0, (uint32_t)outputPitch, levelInfo.m_orig_height, -1, -1, &transcodeState)) {
				WARN_LOG(Log::TexReplacement, "KTX2: Failed to transcode level %d of %s", i, filename.c_str());
				std::fill(out.begin(), out.end(), 0);
			}
			level.w = levelInfo.m_orig_width;
			level.h = levelInfo.m_orig_height;
			if (i != 0)
				level.fileRef = nullptr;
			levels_.push_back(level);
		}
		transcoder.clear();

		return LoadLevelResult::DONE;  // don't read more levels
	} else if (imageType == ReplacedImageType::DDS) {
		// TODO: Do better with alphaStatus, it's possible.
		alphaStatus_ = TextureAlpha::Any;

		DDSHeader header;
		DDSHeaderDXT10 header10{};
		vfs_->Read(openFile, &header, sizeof(header));
		if (ddsDX10) {
			vfs_->Read(openFile, &header10, sizeof(header10));
		}

		int blockSize = 0;
		bool bc = Draw::DataFormatIsBlockCompressed(*pixelFormat, &blockSize);
		_dbg_assert_(bc);

		if (bc && ((level.w & 3) != 0 || (level.h & 3) != 0)) {
			WARN_LOG(Log::TexReplacement, "Block compressed replacement texture '%s' not divisible by 4x4 (%dx%d). In D3D11 (only!) we will have to expand (potentially causing glitches).", filename.c_str(), level.w, level.h);
		}

		// Cap the mip count (attacker-controlled header field) and make sure
		// data_ is large enough for mipLevel + numMips; otherwise the loop
		// below indexes past the end of data_.
		numMips = std::max(1, std::min(numMips, MAX_REPLACEMENT_MIP_LEVELS - mipLevel));
		if ((size_t)(mipLevel + numMips) > data_.size()) {
			data_.resize(mipLevel + numMips);
		}

		// A DDS File can contain multiple mipmaps.
		levels_.reserve(numMips);
		for (int i = 0; i < numMips; i++) {
			std::vector<uint8_t> &out = data_[mipLevel + i];

			int bytesToRead = RoundUpTo4(level.w) * RoundUpTo4(level.h) * blockSize / 16;
			out.resize(bytesToRead);

			size_t read_bytes = vfs_->Read(openFile, &out[0], bytesToRead);
			if (read_bytes != bytesToRead) {
				WARN_LOG(Log::TexReplacement, "DDS: Expected %d bytes, got %d", bytesToRead, (int)read_bytes);
			}

			if (i != 0) {
				level.fileRef = nullptr;  // We only provide a fileref on level 0 if we have mipmaps.
			}
			levels_.push_back(level);
			level.w = std::max(level.w / 2, 1);
			level.h = std::max(level.h / 2, 1);
		}
		closeFile();

		return LoadLevelResult::DONE;  // don't read more levels

	} else if (imageType == ReplacedImageType::ZIM) {

		auto zim = std::make_unique<uint8_t[]>(fileSize);
		if (!zim) {
			ERROR_LOG(Log::TexReplacement, "Failed to allocate memory for texture replacement");
			closeFile();
			return LoadLevelResult::LOAD_ERROR;
		}

		if (vfs_->Read(openFile, &zim[0], fileSize) != fileSize) {
			ERROR_LOG(Log::TexReplacement, "Could not load texture replacement: %s - failed to read ZIM", filename.c_str());
			closeFile();
			return LoadLevelResult::LOAD_ERROR;
		}
		closeFile();

		// LoadZIMPtr writes to these as arrays (one entry per mip level, up to
		// ZIM_MAX_MIP_LEVELS) whenever the file has ZIM_HAS_MIPS set - passing plain
		// scalars here was an OOB stack write waiting for a mipped (or malicious) ZIM.
		int w[ZIM_MAX_MIP_LEVELS], h[ZIM_MAX_MIP_LEVELS], f;
		uint8_t *image[ZIM_MAX_MIP_LEVELS];
		std::vector<uint8_t> &out = data_[mipLevel];
		// TODO: Zim files can actually hold mipmaps (although no tool has ever been made to create them :P)
		// We only use the first level for now.
		int numLevels = LoadZIMPtr(&zim[0], fileSize, w, h, &f, image);
		if (numLevels > 0) {
			if (w[0] > level.w || h[0] > level.h || (f & ZIM_FORMAT_MASK) != ZIM_RGBA8888) {
				ERROR_LOG(Log::TexReplacement, "Texture replacement changed since header read: %s", filename.c_str());
				free(image[0]);
				return LoadLevelResult::LOAD_ERROR;
			}

			out.resize((size_t)level.w * level.h * 4);
			if (w[0] == level.w) {
				memcpy(&out[0], image[0], (size_t)level.w * 4 * h[0]);
			} else {
				for (int y = 0; y < h[0]; ++y) {
					memcpy(&out[level.w * 4 * y], image[0] + w[0] * 4 * y, w[0] * 4);
				}
			}
			free(image[0]);

			const TextureAlpha res = CheckAlpha32Rect((u32 *)&out[0], level.w, w[0], h[0], 0xFF000000);
			if (res == TextureAlpha::Any || mipLevel == 0) {
				alphaStatus_ = res;
			}
			levels_.push_back(level);
		} else {
			ERROR_LOG(Log::TexReplacement, "Failed to load ZIM replacement: %s", filename.c_str());
			return LoadLevelResult::LOAD_ERROR;
		}

		return LoadLevelResult::CONTINUE;

	} else if (imageType == ReplacedImageType::PNG && desc_.indexed) {
		std::string pngdata;
		pngdata.resize(fileSize);
		pngdata.resize(vfs_->Read(openFile, &pngdata[0], fileSize));
		closeFile();

		int w = 0, h = 0;
		unsigned char *indices = nullptr;
		if (!pngLoadIndexed((const unsigned char *)pngdata.data(), pngdata.size(), &w, &h, &indices, level.w, level.h)) {
			ERROR_LOG(Log::TexReplacement, "Could not load indexed texture replacement: %s", filename.c_str());
			return LoadLevelResult::LOAD_ERROR;
		}

		std::vector<uint8_t> &out = data_[mipLevel];
		out.resize(level.w * level.h);
		for (int y = 0; y < h; ++y) {
			memcpy(&out[level.w * y], indices + w * y, w);
		}
		free(indices);

		// The palette decides the alpha.
		alphaStatus_ = TextureAlpha::Any;
		levels_.push_back(level);
		return LoadLevelResult::CONTINUE;
	} else if (imageType == ReplacedImageType::PNG) {
		png_image png = {};
		png.version = PNG_IMAGE_VERSION;

		std::string pngdata;
		pngdata.resize(fileSize);
		pngdata.resize(vfs_->Read(openFile, &pngdata[0], fileSize));
		closeFile();
		if (!png_image_begin_read_from_memory(&png, &pngdata[0], pngdata.size())) {
			ERROR_LOG(Log::TexReplacement, "Could not load texture replacement info: %s - %s (zip)", filename.c_str(), png.message);
			return LoadLevelResult::LOAD_ERROR;
		}
		if (png.width > (uint32_t)level.w || png.height > (uint32_t)level.h) {
			ERROR_LOG(Log::TexReplacement, "Texture replacement changed since header read: %s", filename.c_str());
			png_image_free(&png);
			return LoadLevelResult::LOAD_ERROR;
		}

		bool checkedAlpha = false;
		if ((png.format & PNG_FORMAT_FLAG_ALPHA) == 0) {
			// Well, we know for sure it doesn't have alpha.
			if (mipLevel == 0) {
				alphaStatus_ = TextureAlpha::Solid;
			}
			checkedAlpha = true;
		}
		png.format = PNG_FORMAT_RGBA;

		std::vector<uint8_t> &out = data_[mipLevel];
		out.resize(level.w * level.h * 4);
		if (!png_image_finish_read(&png, nullptr, &out[0], level.w * 4, nullptr)) {
			ERROR_LOG(Log::TexReplacement, "Could not load texture replacement: %s - %s", filename.c_str(), png.message);
			out.resize(0);
			return LoadLevelResult::LOAD_ERROR;
		}
		png_image_free(&png);

		if (!checkedAlpha) {
			// This will only check the hashed bits.
			const TextureAlpha res = CheckAlpha32Rect((u32 *)&out[0], level.w, png.width, png.height, 0xFF000000);
			if (res == TextureAlpha::Any || mipLevel == 0) {
				alphaStatus_ = res;
			}
		}

		levels_.push_back(level);
		return LoadLevelResult::CONTINUE;
	} else {
		WARN_LOG(Log::TexReplacement, "Don't know how to load this image type! %d", (int)imageType);
		closeFile();
	}
	return LoadLevelResult::LOAD_ERROR;
}

bool ReplacedTexture::CopyIndexLevelTo(int level, uint8_t *out, size_t outDataSize) {
	_assert_msg_(IsIndexed(), "Not an indexed texture");
	_assert_msg_((size_t)level < levels_.size(), "Invalid miplevel");

	if (State() != ReplacementState::ACTIVE) {
		WARN_LOG(Log::TexReplacement, "Init not done yet");
		return false;
	}

	std::lock_guard<std::mutex> guard(lock_);
	const std::vector<uint8_t> &data = data_[level];
	if (data.empty() || data.size() > outDataSize) {
		WARN_LOG(Log::TexReplacement, "Level %d is empty or doesn't fit", level);
		return false;
	}
	memcpy(out, data.data(), data.size());
	return true;
}

bool ReplacedTexture::CopyIndexLevelToPitched(int level, uint8_t *out, size_t outDataSize, int rowPitch) {
	_assert_msg_(IsIndexed(), "Not an indexed texture");
	_assert_msg_((size_t)level < levels_.size(), "Invalid miplevel");

	if (State() != ReplacementState::ACTIVE) {
		WARN_LOG(Log::TexReplacement, "Init not done yet");
		return false;
	}

	std::lock_guard<std::mutex> guard(lock_);
	const ReplacedTextureLevel &info = levels_[level];
	const std::vector<uint8_t> &data = data_[level];
	const int outW = info.fullW;
	const int outH = info.fullH;
	if (data.size() != (size_t)info.w * info.h || rowPitch < outW || info.w > outW || info.h > outH) {
		WARN_LOG(Log::TexReplacement, "Level %d is empty or doesn't fit", level);
		return false;
	}
	// A zero size disables the check, like for the other copies.
	if (outDataSize != 0 && outDataSize < (size_t)rowPitch * (outH - 1) + outW) {
		WARN_LOG(Log::TexReplacement, "Level %d doesn't fit the buffer", level);
		return false;
	}

	for (int y = 0; y < info.h; ++y) {
		memcpy(out + (size_t)rowPitch * y, data.data() + (size_t)info.w * y, info.w);
		memset(out + (size_t)rowPitch * y + info.w, 0, outW - info.w);
	}
	for (int y = info.h; y < outH; ++y) {
		memset(out + (size_t)rowPitch * y, 0, outW);
	}
	return true;
}

bool ReplacedTexture::CopyLevelTo(int level, uint8_t *out, size_t outDataSize, int rowPitch) {
	_assert_msg_((size_t)level < levels_.size(), "Invalid miplevel");
	_assert_msg_(out != nullptr && rowPitch > 0, "Invalid out/pitch");

	if (State() != ReplacementState::ACTIVE) {
		WARN_LOG(Log::TexReplacement, "Init not done yet");
		return false;
	}

	// We pad the images right here during the copy.
	// TODO: Add support for the texture cache to scale texture coordinates instead.
	// It already supports this for render target textures that aren't powers of 2.

	int outW = levels_[level].fullW;
	int outH = levels_[level].fullH;

	// We probably could avoid this lock, but better to play it safe.
	std::lock_guard<std::mutex> guard(lock_);

	const ReplacedTextureLevel &info = levels_[level];
	const std::vector<uint8_t> &data = data_[level];

	if (data.empty()) {
		WARN_LOG(Log::TexReplacement, "Level %d is empty", level);
		return false;
	}
	if (info.w > outW || info.h > outH) {
		WARN_LOG(Log::TexReplacement, "Level %d (%dx%d) is bigger than its padded size %dx%d", level, info.w, info.h, outW, outH);
		return false;
	}

	int blockSize;
	const bool blockCompressed = Draw::DataFormatIsBlockCompressed(fmt, &blockSize);
	const size_t needed = blockCompressed ? (size_t)((outW + 3) / 4) * ((outH + 3) / 4) * blockSize : (size_t)rowPitch * (outH - 1) + outW * 4;
	// A zero size disables the check, like for the other copies.
	if (outDataSize != 0 && outDataSize < needed) {
		WARN_LOG(Log::TexReplacement, "Level %d doesn't fit the buffer (%d < %d)", level, (int)outDataSize, (int)needed);
		return false;
	}

	if (!blockCompressed) {
		if (fmt != Draw::DataFormat::R8G8B8A8_UNORM) {
			ERROR_LOG(Log::TexReplacement, "Unexpected linear data format");
			return false;
		}

		if (rowPitch < info.w * 4) {
			ERROR_LOG(Log::TexReplacement, "Replacement rowPitch=%d, but w=%d (level=%d) (too small)", rowPitch, info.w * 4, level);
			return false;
		}

		_assert_msg_(data.size() == info.w * info.h * 4, "Data has wrong size");

		// Plain copies: one core already saturates memory bandwidth, and pool tasks can wait behind other
		// work queued there (like pipeline compiles).
		if (rowPitch == info.w * 4) {
			memcpy(out, data.data(), info.w * 4 * info.h);
		} else {
			int extraPixels = outW - info.w;
			for (int y = 0; y < info.h; ++y) {
				memcpy((uint8_t *)out + rowPitch * y, data.data() + info.w * 4 * y, info.w * 4);
				// Fill the rest of the line with black.
				memset((uint8_t *)out + rowPitch * y + info.w * 4, 0, extraPixels * 4);
			}
			// Memset the rest of the padding to avoid leaky edge pixels.
			for (int y = info.h; y < outH; y++) {
				uint8_t *dest = (uint8_t *)out + rowPitch * y;
				memset(dest, 0, outW * 4);
			}
		}
	} else {
		if (info.w == outW && info.h == outH) {
			memcpy(out, data.data(), data.size());
			return true;
		}
		// Alright, so careful copying of blocks it is, padding with zero-blocks as needed.
		int inBlocksW = (info.w + 3) / 4;
		int inBlocksH = (info.h + 3) / 4;
		int outBlocksW = (info.fullW + 3) / 4;
		int outBlocksH = (info.fullH + 3) / 4;

		int paddingBlocksX = outBlocksW - inBlocksW;

		// Copy all the known blocks, and zero-fill out the lines.
		for (int y = 0; y < inBlocksH; y++) {
			const uint8_t *input = data.data() + y * inBlocksW * blockSize;
			uint8_t *output = (uint8_t *)out + y * outBlocksW * blockSize;
			memcpy(output, input, inBlocksW * blockSize);
			memset(output + inBlocksW * blockSize, 0, paddingBlocksX * blockSize);
		}

		// Vertical zero-padding.
		for (int y = inBlocksH; y < outBlocksH; y++) {
			uint8_t *output = (uint8_t *)out + y * outBlocksW * blockSize;
			memset(output, 0, outBlocksW * blockSize);
		}
	}

	return true;
}

const char *StateString(ReplacementState state) {
	switch (state) {
	case ReplacementState::UNLOADED: return "UNLOADED";
	case ReplacementState::PENDING: return "PENDING";
	case ReplacementState::NOT_FOUND: return "NOT_FOUND";
	case ReplacementState::ACTIVE: return "ACTIVE";
	case ReplacementState::CANCEL_INIT: return "CANCEL_INIT";
	default: return "N/A";
	}
}
