# Testing on an iOS device

How to get a development build onto a real iPhone or iPad, launch it, and find out why it crashed. The
simulator build is in [building.md](building.md#ios-simulator-build). Frame dumps on a device are in
[frametest.md](frametest.md#running-on-ios).

## Building and installing

Configure once with your team ID, then build with `xcodebuild`:

```sh
cmake -S . -B build-ios-device -GXcode -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchains/ios.cmake \
    -DIOS_PLATFORM=OS -DIOS_APP_STORE=ON -DDEVELOPMENT_TEAM_ID=<team>
cmake -DSOURCE_DIR=. -DOUTPUT_DIR=build-ios-device -P git-version.cmake   # Xcode needs git-version.cpp first
xcodebuild -project build-ios-device/PPSSPP.xcodeproj -scheme PPSSPP -configuration Debug \
    -destination 'id=<udid>' -allowProvisioningUpdates -allowProvisioningDeviceRegistration -quiet build
```

On iOS 17 and later, `devicectl` installs, launches and lists devices:

```sh
xcrun devicectl list devices
xcrun devicectl device install app --device <udid> build-ios-device/Debug-iphoneos/PPSSPP.app
xcrun devicectl device process launch --device <udid> --terminate-existing org.ppsspp.ppsspp-free
```

Launch options (`--graphics=metal` and the like) go after the bundle ID; the app passes `--` options in its
launch arguments on to the command line parser.

## Devices on iOS 15 and 16

Current Xcode and `devicectl` don't handle iOS 15 or 16: the device shows up in `devicectl list devices`
only as an unpaired ECID, and can't be a run destination. These devices still matter, since iOS 15 is the
minimum and it's the newest iOS the A8 and A8X iPads (iPad Air 2, iPad mini 4) get. Their GPU is the
oldest Metal family we support (see [metal-backend.md](metal-backend.md#gpu-families)).

libimobiledevice does what's needed (`brew install libimobiledevice ideviceinstaller`):

```sh
idevice_id -l                                    # UDIDs of connected devices
ideviceinfo -u <udid> -k ProductVersion
idevicepair -u <udid> validate                   # trust the computer on the device if this fails
```

1. **Register the device with the team.** Xcode does this for devices it can see; for this one, add the UDID
   by hand at developer.apple.com, under Certificates, Identifiers & Profiles > Devices.
2. **Build for a generic destination,** `-destination 'generic/platform=iOS' -allowProvisioningUpdates`.
3. **Check that the profile has the device.** Xcode keeps signing with the cached team profiles in
   `~/Library/Developer/Xcode/UserData/Provisioning Profiles` even after a device is registered, both the
   app's (`iOS Team Provisioning Profile: org.ppsspp.ppsspp-free`) and the wildcard one. Move the stale ones
   out of that folder and build again, and Xcode fetches new ones. To check:
   `security cms -D -i build-ios-device/Debug-iphoneos/PPSSPP.app/embedded.mobileprovision | grep <udid>`
4. **Install** with `ideviceinstaller -u <udid> install build-ios-device/Debug-iphoneos/PPSSPP.app`.
5. **Launch it by tapping the icon.** Launching from the command line (`idevicedebug`) needs the iOS 15
   developer disk image, which current Xcode no longer ships. The first launch of a development build may
   need the certificate trusted in Settings > General > VPN & Device Management.

### Debugging on iOS 15 (not tried yet)

The above gets logs and crash reports, not a debugger. If we need lldb on an iOS 15 device,
[ios-deploy](https://github.com/ios-control/ios-deploy) (`brew install ios-deploy`) is the likely route.
It's made for devices before iOS 17, and installs, launches and attaches lldb through the device's
`debugserver`:

```sh
ios-deploy -i <udid> --debug --bundle build-ios-device/Debug-iphoneos/PPSSPP.app   # install, launch, lldb
ios-deploy -i <udid> --noinstall --debug --bundle ...      # debug what's already installed
ios-deploy -i <udid> --justlaunch --bundle ... --args "--graphics=metal"
```

The catch: `debugserver` comes from the developer disk image for that iOS version, which ios-deploy mounts,
and current Xcode ships none (Xcode 27 has no `Platforms/iPhoneOS.platform/DeviceSupport` folder at all).
The iOS 15 image (`DeveloperDiskImage.dmg` and its `.signature`) is in older Xcodes (13.x), under
`Contents/Developer/Platforms/iPhoneOS.platform/DeviceSupport/15.x/`. Copying that folder into the
current Xcode's (or pointing `DEVELOPER_DIR` at an Xcode that has one) should let ios-deploy find it. Its
lookup has broken with new Xcodes before (an open issue about iOS 26, #608), so expect some fiddling.

## When the app crashes at startup

The App Store build doesn't log to stdout outside Debug builds, and the log file isn't open yet early in
startup, so a crash on the first frames leaves no PPSSPP log at all. The system has the answer:

- **The system log**, live: `idevicesyslog -u <udid> > syslog.txt` while the app starts (Console.app with the
  device selected shows the same). Our own `NSLog` output appears as `PPSSPP[pid] <Notice>: ...`. A crash
  shows up as `ReportCrash ... Parsing corpse data for pid N`; a jetsam kill (out of memory) leaves a
  `JetsamEvent` report instead, and an `exit()` leaves nothing.
- **Crash reports:** `idevicecrashreport -u <udid> -k -e DIR` copies them off the device, as `.ips` files
  (also in Settings > Privacy & Security > Analytics & Improvements > Analytics Data). An `.ips` file is a
  JSON header line followed by a JSON body. The crashing thread is the one with `"triggered": true`, and
  each frame's `imageIndex` points into `usedImages`:

```python
import json, sys
header, body = open(sys.argv[1]).read().split('\n', 1)
report = json.loads(body)
print(report.get('exception'))
images = report['usedImages']
for thread in report['threads']:
    if thread.get('triggered'):
        for frame in thread['frames'][:25]:
            print(images[frame['imageIndex']].get('name'), frame.get('symbol'))
```

A Debug build gives symbol names in the report directly. A Metal feature the GPU doesn't have shows up as
`MTLReportFailure` under `MTLValidateFeatureSupport` (or another `validate` call), which asserts even
without the validation layer, with our call that made the object a few frames further down.
