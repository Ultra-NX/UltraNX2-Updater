// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>

/// Shows what is being done. fraction is negative when it is not known.
typedef void (*UpdateProgress)(const char* title, const char* text, float fraction);

typedef enum {
    UpdateResult_Failed,    ///< Nothing on the SD card has changed. error says why.
    UpdateResult_Current,   ///< No newer release. updateInstall would install it again.
    UpdateResult_Available, ///< updateInstall would install the release.
    UpdateResult_Installed,
} UpdateResult;

typedef struct {
    char version[64]; ///< The release that was found.
    double megabytes; ///< The size of its download.
    bool zip_left;    ///< updateInstallZip could not delete the zip.
    bool same_version; ///< The latest GitHub and installed UltraNX2 versions match.
    bool unknown_version; ///< The installed UltraNX2 version could not be read.
    char apps[128];   ///< The apps that were installed, for the user.
    char error[512];
} UpdateInfo;

/// A UltraNX2 CFW archive on the SD card's root.
typedef struct {
    char name[256];
    char folder[256]; ///< What the zip has before "kaihen/": "sdcard/" in a release.
    char version[64]; ///< From its system.json. The zip's name does not matter.
    char ultranx2[64]; ///< From config/UltraNX2/Ver.ini.
    double megabytes;
    bool latest;      ///< No other zip has a newer version, and it is not a date.
    bool installed;   ///< The installed version.
    bool older;       ///< Older than the installed version.
    bool apps;        ///< It has hbmenu, or apps in its switch/ folder.
} UpdateZip;

/// The version in /kaihen/system.json, or "unknown".
void updateInstalledVersion(char* version, size_t size);

/// The version in /config/UltraNX2/Ver.ini, or "unknown".
void updateInstalledUltraNX2Version(char* version, size_t size);

#define UPDATE_SERVER "https://api.github.com"

/// Asks the server, which is UPDATE_SERVER except in the host test, for the
/// latest release. It changes nothing.
UpdateResult updateCheck(const char* server, UpdateProgress progress, UpdateInfo* info);

/// Installs the release that updateCheck found, with the same info: downloads
/// its zip, checks it, puts the files of its sdcard/kaihen/ folder in place,
/// and its bootstrap.bin in /kaihen and /kaihen/bin, where loaders read it, with
/// apps also hbmenu and its sdcard/switch/ folder, and deletes what is left. No
/// other file on the SD card changes, except that
/// plugins are moved to where the installed kaiHEN looks for them.
/// before_install is called before the first file is replaced.
UpdateResult updateInstall(bool apps, UpdateProgress progress, void (*before_install)(void),
                           UpdateInfo* info);

/// As updateInstall, but installs only the apps.
UpdateResult updateInstallApps(UpdateProgress progress, void (*before_install)(void),
                               UpdateInfo* info);

/// As updateInstall, but installs only the apps.
UpdateResult updateInstallApps(UpdateProgress progress, void (*before_install)(void),
                               UpdateInfo* info);

/// Looks into every zip on the SD card's root for a CFW pack. Returns
/// those that have them, the newest version first, until the next call. It
/// changes nothing.
const UpdateZip* updateFindZips(UpdateProgress progress, unsigned* count);

/// As updateInstall, with a zip that updateFindZips found. A failure never deletes the zip.
UpdateResult updateInstallZip(const UpdateZip* zip, bool apps, bool delete_zip,
                              UpdateProgress progress, void (*before_install)(void),
                              UpdateInfo* info);
