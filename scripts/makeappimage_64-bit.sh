#!/bin/sh

set -ex

export ARCH="$(uname -m)"
export VERSION=${1:-test}
export ADD_HOOKS="self-updater.hook"
export UPINFO="gh-releases-zsync|${GITHUB_REPOSITORY%/*}|${GITHUB_REPOSITORY#*/}|latest|*$ARCH.AppImage.zsync"
export DESKTOP="$PWD"/SDL/PPSSPPSDL.desktop
export ICON="$PWD"/icons/hicolor/256x256/apps/ppsspp.png
export DEPLOY_OPENGL=1
export DEPLOY_VULKAN=1

# Pinned to a commit: we run this script, so a change on their main would change our build. Keep it in
# step with get-debloated-pkgs.sh in .github/workflows/appimage.yml.
QUICK_SHARUN="https://raw.githubusercontent.com/pkgforge-dev/Anylinux-AppImages/502d9891fb18ba458862928bf0e167369b76d21e/useful-tools/quick-sharun.sh"

# ADD LIBRARIES
wget "$QUICK_SHARUN" -O ./quick-sharun
chmod +x ./quick-sharun
./quick-sharun ./build/PPSSPPSDL ./build/PPSSPPHeadless

# copy assets dir needs to be next to the binary
cp -vr ./build/assets ./AppDir/bin

# Make AppImage with uruntime
./quick-sharun --make-appimage
