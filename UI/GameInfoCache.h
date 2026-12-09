// Copyright (c) 2013- PPSSPP Project.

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

#include <ctime>
#include <string>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <atomic>
#include <condition_variable>

#include "Common/Thread/Event.h"
#include "Common/Thread/ThreadManager.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/Util/PSARUnpack.h"
#include "Common/File/Path.h"

namespace Draw {
	class DrawContext;
	class Texture;
}

// A GameInfo holds information about a game, and also lets you do things that the VSH
// does on the PSP, namely checking for and deleting savedata, and similar things.
// Only cares about games that are installed on the current device.

// A GameInfo object can also represent a piece of savedata.

enum class GameInfoFlags {
	EMPTY = 0x00,
	FILE_TYPE = 0x01,  // Don't need to specify this, always included.
	PARAM_SFO = 0x02,
	ICON = 0x04,
	PIC1 = 0x08,
	PIC0 = 0x10,
	SND = 0x20,
	SIZE = 0x40,
	UNCOMPRESSED_SIZE = 0x80,
	SAVEDATA_SIZE = 0x100,
	ICON1_PMF = 0x200,
	BUNDLED_UPDATE_INFO = 0x400,  // The firmware updater that most game discs carry. ISO only.
};
ENUM_CLASS_BITOPS(GameInfoFlags);

class FileLoader;
enum class IdentifiedFileType;

struct GameInfoTex {
	std::string data;
	Draw::Texture *texture = nullptr;
	// The time at which the Icon and the BG were loaded.
	// Can be useful to fade them in smoothly once they appear.
	// Also, timeLoaded != 0 && texture == nullptr means that the load failed.
	double timeLoaded = 0.0;
	std::atomic<bool> dataLoaded{};

	// Can ONLY be called from the main thread!
	void Clear();
	bool Failed() const {
		return timeLoaded != 0.0 && !texture;
	}
};

class GameInfo {
public:
	GameInfo(const Path &gamePath);
	~GameInfo();

	bool Delete();  // Better be sure what you're doing when calling this. Will move to trash if available on the system, though.
	bool DeleteAllSaveData() const;
	bool CreateLoader();

	bool HasFileLoader() const {
		return fileLoader.get() != nullptr;
	}

	std::shared_ptr<FileLoader> GetFileLoader();
	void DisposeFileLoader();

	u64 GetSizeUncompressedInBytes();  // NOTE: More expensive than GetGameSizeOnDiskInBytes().
	u64 GetSizeOnDiskInBytes();
	u64 GetGameSavedataSizeInBytes() const;  // For games
	u64 GetInstallDataSizeInBytes() const;

	// For various kinds of savedata, mainly. Read along with SIZE, empty before that.
	std::string GetMTime() const;
	// The file whose modification time GetMTime() shows.
	Path GetMTimePath() const;

	void ParseParamSFO(IdentifiedFileType type);
	const ParamSFOData &GetParamSFO() const {
		_dbg_assert_(hasFlags & GameInfoFlags::PARAM_SFO);
		return paramSFO;
	}
	void FinishPendingTextureLoads(Draw::DrawContext *draw);

	std::vector<Path> GetSaveDataDirectories() const;

	std::string GetTitle();
	std::string GetDBTitle();  // Falls back to GetTitle if not in the DB.

	void SetTitle(const std::string &newTitle);

	const Path &GetFilePath() const {
		return filePath_;
	}

	bool Ready(GameInfoFlags flags) {
		std::unique_lock<std::mutex> guard(lock);
		// Avoid the operator, we want to check all the bits.
		return ((int)hasFlags & (int)flags) == (int)flags;
	}

	// Blocks the calling thread until the specified flags have been loaded. Note that you must
	// have requested them through GetInfo first, otherwise nobody will ever compute them and
	// this will simply hang.
	// Only use this where there's really no way to wait asynchronously by polling Ready() every
	// frame - loading can take a while, especially from slow or remote storage.
	void WaitUntilReady(GameInfoFlags flags) {
		std::unique_lock<std::mutex> guard(lock);
		readyCond.wait(guard, [this, flags]() {
			// Avoid the operator, we want to check all the bits.
			return ((int)hasFlags & (int)flags) == (int)flags;
		});
	}

	void MarkReadyNoLock(GameInfoFlags flags) {
		hasFlags |= flags;
		pendingFlags &= ~flags;
		readyCond.notify_all();
	}

	GameInfoTex *GetPIC1() {
		if (pic1.texture)
			return &pic1;
		return nullptr;
	}

	// Hold this when reading or writing from the GameInfo.
	// Don't need to hold it when just passing around the pointer,
	// and obviously also not when creating it and holding the only pointer
	// to it.
	std::mutex lock;

	// Signalled whenever flags are marked as ready, see WaitUntilReady. Goes with the lock above.
	std::condition_variable readyCond;

	// Controls access to the fileLoader pointer.
	std::mutex loaderLock;

	// Keep track of what we have, or what we're processing.
	// These are protected by the mutex. While pendingFlags != 0, something is being loaded.
	GameInfoFlags hasFlags{};
	GameInfoFlags pendingFlags{};

	std::string id;
	std::string id_version;
	int disc_total = 0;
	int disc_number = 0;
	GameRegion region = GameRegion::UNKNOWN;
	IdentifiedFileType fileType;
	bool hasConfig = false;

	// Pre read the data, create a texture the next time
	GameInfoTex icon;
	GameInfoTex pic0;
	GameInfoTex pic1;
	std::string icon1pmf;

	std::string sndFileData;
	std::atomic<bool> sndDataLoaded{};

	double lastAccessedTime = 0.0;

	u64 gameSizeUncompressed = 0;
	u64 gameSizeOnDisk = 0;  // compressed size, in case of CSO
	u64 saveDataSize = 0;
	u64 installDataSize = 0;
	// With SIZE.
	bool hasMTime = false;
	tm mtime{};

	// The firmware updater bundled on the disc, if any - see GameInfoFlags::BUNDLED_UPDATE_INFO.
	// Always left empty for anything that isn't an ISO.
	BundledUpdateInfo bundledUpdate;

	std::string errorString;

	// For a ZArchive: the archive paths of its discs, and which of them the info is about (the one it
	// boots from, see RememberZArchiveDisc). Empty and -1 for anything else. Use under lock.
	std::vector<std::string> archiveDiscs;
	int archiveDisc = -1;
	// The disc IDs of all discs of a multi-disc ZArchive, to find all its save data and play time.
	// Duplicates are fine. Use under lock.
	std::vector<std::string> archiveDiscIDs;

protected:
	ParamSFOData paramSFO;
	// Note: this can change while loading, use GetTitle().
	std::string title;

	// TODO: Get rid of this shared_ptr and managae lifetime better instead.
	std::shared_ptr<FileLoader> fileLoader;
	Path filePath_;

	void SetupTexture(Draw::DrawContext *draw, GameInfoTex &tex, int maxWidth = 8192, int maxHeight = 8192);

private:
	DISALLOW_COPY_AND_ASSIGN(GameInfo);
	friend class GameInfoWorkItem;
};

class GameInfoCache {
public:
	GameInfoCache();
	~GameInfoCache();

	// Cancels in-flight loads and drops everything, textures included. Main thread only.
	void Clear();
	void PurgeType(IdentifiedFileType fileType);
	// Forgets everything about one game, so it's loaded again. Main thread only.
	void Purge(const Path &gamePath);

	// All data in GameInfo including icon.texture may be zero the first time you call this
	// but filled in later asynchronously in the background. So keep calling this,
	// redrawing the UI often. Only set flags to GAMEINFO_WANTBG or WANTSND if you really want them 
	// because they're big. bgTextures and sound may be discarded over time as well.
	// NOTE: This never returns null, so you don't need to check for that. Do check Ready() flags though.
	// It's OK to pass in nullptr for draw if you don't need the actual texture right now.
	// priority orders the background loads: NORMAL for what's on screen, LOW for speculative work like
	// search. HIGH is for a one-off request you're about to block on: it doesn't wait behind a
	// lower-priority load that's already queued for the same data, it queues its own - so don't use it
	// every frame.
	std::shared_ptr<GameInfo> GetInfo(Draw::DrawContext *draw, const Path &gamePath, GameInfoFlags wantFlags, GameInfoFlags *outHasFlags = nullptr, GameInfoFlags refetchFlags = GameInfoFlags::EMPTY, TaskPriority priority = TaskPriority::NORMAL);
	void FlushBGs();  // Gets rid of all BG textures. Also gets rid of bg sounds.

	void CancelAll();

private:
	void Shutdown();
	void PurgeIf(const std::function<bool(const GameInfo &)> &shouldPurge);

	// Maps ISO path to info. Need to use shared_ptr as we can return these pointers - 
	// and if they get destructed while being in use, that's bad.
	std::map<std::string, std::shared_ptr<GameInfo> > info_;
	std::mutex mapLock_;
};

// This one can be global, no good reason not to.
extern GameInfoCache *g_gameInfoCache;

// Whether a folder in PSP/SAVEDATA holds data a game installed (or downloaded) there, rather than a save.
// Games write those files with sceIo rather than the savedata utility, so PARAM.SFO's file list leaves them out.
bool IsInstalledGameData(const Path &saveDir);
// The name to show for a disc of a ZArchive: "Disc 2" for "Disc 2.iso".
std::string ArchiveDiscName(std::string_view disc);
// Call after changing which disc of a ZArchive is current (see RememberZArchiveDisc), so that
// everything shows that disc. Main thread only. The menu music is separate, see
// BackgroundAudio::ReloadGame (BackgroundAudio isn't part of every build that has this).
void OnArchiveDiscChanged(const Path &archivePath);
