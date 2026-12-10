//
//  DarwinFileSystemServices.h
//  PPSSPP
//
//  Created by Serena on 20/01/2023.
//

#pragma once

#include "ppsspp_config.h"
#include "Common/File/Path.h"
#include "Common/System/Request.h"

#if PPSSPP_PLATFORM(IOS) || PPSSPP_PLATFORM(MAC)

#define PreferredMemoryStickUserDefaultsKey "UserPreferredMemoryStickDirectoryPath"

typedef std::function<void (bool, Path)> DarwinDirectoryPanelCallback;

/// A Class providing help functions to work with the FileSystem
/// on Darwin platforms.
class DarwinFileSystemServices {
public:
	/// Present a panel to choose a file or directory.
	static void presentDirectoryPanel(
		DarwinDirectoryPanelCallback panelCallback,
		bool allowFiles = false,
		bool allowDirectories = true,
		BrowseFileType fileType = BrowseFileType::ANY);

	static Path appropriateMemoryStickDirectoryToUse();
	static void setUserPreferredMemoryStickDirectory(Path);
	static Path defaultMemoryStickPath();
	static void ClearDelegate();

	static Path reauthorizeBookmarkByPath(const Path &pathStr);
	static void stopAccessingPath(const Path &pathStr);
	static void terminate();
private:
#if PPSSPP_PLATFORM(IOS)
	// iOS only, needed for UIDocumentPickerViewController
	static void *__pickerDelegate;
#endif // PPSSPP_PLATFORM(IOS)
};

void RestartMacApp();

#if PPSSPP_PLATFORM(MAC)
// True while a panel from DarwinPresentPanel is up. SDL delivers input to its window regardless,
// so the caller has to drop it.
bool DarwinIsPanelOpen();
#endif

// iCloud Drive files can be on the server only. tvOS has no iCloud Drive.
#if (PPSSPP_PLATFORM(IOS) && !PPSSPP_PLATFORM(TVOS)) || PPSSPP_PLATFORM(MAC)
#define DARWIN_CLOUD_DOWNLOADS 1
#endif

#ifdef DARWIN_CLOUD_DOWNLOADS
// Whether path is an iCloud file with none of it on the device yet. Reading it would block until iOS
// had downloaded all of it.
bool DarwinIsNotDownloaded(const Path &path);

enum class CloudFileState {
	Local,
	Downloading,
	Busy,  // Another file is downloading. One at a time.
	Failed,
	Cancelled,
};

// If path is an iCloud file that isn't on the device, starts downloading it in the background, with a
// progress bar that can cancel it. Says Local if there's nothing to download, Downloading if it started
// (or already was), or Busy with a message in error. Then poll DarwinCloudDownloadState(). Any thread.
CloudFileState DarwinStartCloudDownload(const Path &path, std::string *error);
// Local once the download is done, or Downloading, Failed (with a message in error) or Cancelled.
// Reports how it ended once.
CloudFileState DarwinCloudDownloadState(const Path &path, std::string *error);
#endif

#if PPSSPP_PLATFORM(IOS) && defined(__OBJC__)
#import <Foundation/Foundation.h>
// For a file another app handed us, like the Files app's "Open in PPSSPP". Starts access to it if it's
// outside our sandbox, and keeps a bookmark so it can be opened again after a restart.
void DarwinAddBookmark(NSURL *url);
#endif

#if PPSSPP_PLATFORM(MAC) && defined(__OBJC__)
#import <AppKit/AppKit.h>
// Shows the panel as a sheet on the key (or main) window, so that focus returns to it afterwards.
void DarwinPresentPanel(NSSavePanel *panel, void (^handler)(NSModalResponse response));
#endif

#endif
