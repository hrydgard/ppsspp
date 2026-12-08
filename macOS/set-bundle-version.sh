#!/bin/bash
# Writes the version from git-version.cpp into the app bundle's Info.plist.
# Usage: set-bundle-version.sh <path to .app> <path to git-version.cpp>

APP="${1}"
GIT_VERSION_FILE="${2}"
PLIST="${APP}/Contents/Info.plist"

GIT_VERSION_LINE=$(grep "PPSSPP_GIT_VERSION = " "${GIT_VERSION_FILE}")

# "v2.0-123-gabcdef" gives the short version 2.0-123, the full one 2.0-123-gabcdef.
SHORT_VERSION_MATCH='.*"v([0-9\.]+(-[0-9]+)?).*";'
LONG_VERSION_MATCH='.*"v(.*)";'
if [[ "${GIT_VERSION_LINE}" =~ ^${SHORT_VERSION_MATCH}$ ]]; then
	plutil -replace CFBundleShortVersionString -string "$(echo "${GIT_VERSION_LINE}" | perl -pe "s/${SHORT_VERSION_MATCH}/\$1/g")" "${PLIST}"
	plutil -replace CFBundleVersion            -string "$(echo "${GIT_VERSION_LINE}" | perl -pe "s/${LONG_VERSION_MATCH}/\$1/g")" "${PLIST}"
else
	echo "set-bundle-version.sh: No version in ${GIT_VERSION_FILE}, leaving Info.plist alone."
fi
