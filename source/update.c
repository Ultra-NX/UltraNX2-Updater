// SPDX-License-Identifier: GPL-2.0-only
#include "update.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <json-c/json.h>
#include <minizip/unzip.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include "host.h"
#endif
#include "http.h"

#ifndef SD_ROOT
#define SD_ROOT "sdmc:"
#endif
/// The GitHub repository whose releases are installed.
#ifndef REPOSITORY
#define REPOSITORY "Ultra-NX/UltraNX2"
#endif
#define WORK_FOLDER SD_ROOT "/ultranx2/ultranx2-updater"
#define ZIP_FILE WORK_FOLDER "/update.zip"
#define NEW_FOLDER WORK_FOLDER "/new"
#define OLD_FOLDER WORK_FOLDER "/old"
#define SYSTEM_FILE "kaihen/system.json"
#define HEN_FILE "kaihen/bin/hen/main"
#define BOOTSTRAP_FILE "kaihen/bin/bootstrap.bin"
#define ULTRANX2_VERSION_FILE "config/UltraNX2/Ver.ini"
/// The version of the handover between two HENs (common/hen_reload.h).
#define HEN_RELOAD_VERSION 1

#define MAX_FILES 512
#define MAX_NAME 256
/// A folder inside a zip, and a file in it.
#define MAX_ENTRY_NAME (2 * MAX_NAME)
#define MAX_SYSTEM_FILE 0x10000
#define MAX_ZIPS 64
/// A zip with more files is something else, such as a copy of an SD card.
#define MAX_ZIP_ENTRIES 4096
#define MAX_PATH_LENGTH 600
#define MAX_JSON (4u << 20)
#define MAX_ZIP (512ull << 20)
#define COPY_SIZE 0x40000

typedef struct {
    char tag[64];
    char url[2048];
    char sha256[65];
    uint64_t size;
} Release;

typedef struct {
    char names[MAX_FILES][MAX_NAME]; ///< Below the SD card's root.
    unsigned count;
} FileList;

//-----------------------------------------------------------------------------
// Files
//-----------------------------------------------------------------------------

static bool fileExists(const char* path) {
    struct stat info;
    return !stat(path, &info);
}

/// Makes the folders that a file needs.
static bool makeParents(const char* path) {
    char folder[MAX_PATH_LENGTH];
    if (strlen(path) >= sizeof(folder)) return false;
    strcpy(folder, path);
    for (char* at = strchr(folder + strlen(SD_ROOT) + 1, '/'); at; at = strchr(at + 1, '/')) {
        *at = '\0';
        if (mkdir(folder, 0777) && errno != EEXIST && !fileExists(folder)) return false;
        *at = '/';
    }
    return true;
}

/// Only ever called with folders below WORK_FOLDER.
static void removeTree(const char* path) {
    for (;;) {
        // Deleting while reading a folder can skip entries: start again.
        char child[MAX_PATH_LENGTH] = "";
        DIR* folder = opendir(path);
        if (!folder) break;
        struct dirent* entry;
        while ((entry = readdir(folder))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            break;
        }
        closedir(folder);
        if (!child[0]) break;
        struct stat info;
        if (stat(child, &info)) return;
        if (S_ISDIR(info.st_mode)) removeTree(child);
        else unlink(child);
        if (fileExists(child)) return;
    }
    rmdir(path);
}

static char* readText(const char* path) {
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    char* text = calloc(1, MAX_SYSTEM_FILE);
    if (text) text[fread(text, 1, MAX_SYSTEM_FILE - 1, file)] = '\0';
    fclose(file);
    return text;
}

/// Reads the text of a system.json.
static bool parseSystem(const char* text, char* version, size_t size, int* hen_reload) {
    json_object* root = json_tokener_parse(text);
    json_object* value = NULL;
    const bool found = json_object_object_get_ex(root, "version", &value) &&
        json_object_is_type(value, json_type_string);
    if (found) snprintf(version, size, "%s", json_object_get_string(value));
    *hen_reload = json_object_object_get_ex(root, "hen_reload", &value)
        ? json_object_get_int(value) : 0;
    json_object_put(root);
    return found;
}

static bool readSystemFile(const char* path, char* version, size_t size, int* hen_reload) {
    char* text = readText(path);
    const bool found = text && parseSystem(text, version, size, hen_reload);
    free(text);
    return found;
}

static void trim(char* text) {
    char* end = text + strlen(text);
    while (end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
    *end = '\0';
    while (*text == ' ' || *text == '\t') memmove(text, text + 1, strlen(text));
}

static bool parseIniValue(const char* text, const char* section, const char* key,
                          char* value, size_t size) {
    bool in_section = false;
    while (*text) {
        const char* end = strchr(text, '\n');
        char line[512];
        size_t length = end ? (size_t)(end - text) : strlen(text);
        if (length >= sizeof(line)) length = sizeof(line) - 1;
        memcpy(line, text, length);
        line[length] = '\0';
        trim(line);
        if (line[0] == '[') {
            char* close = strchr(line, ']');
            if (close) {
                *close = '\0';
                in_section = !strcmp(line + 1, section);
            }
        } else if (in_section) {
            char* equals = strchr(line, '=');
            if (equals) {
                *equals = '\0';
                trim(line);
                if (!strcmp(line, key)) {
                    char* result = equals + 1;
                    trim(result);
                    if (!*result) return false;
                    snprintf(value, size, "%s", result);
                    return true;
                }
            }
        }
        text = end ? end + 1 : text + strlen(text);
    }
    return false;
}

void updateInstalledVersion(char* version, size_t size) {
    int hen_reload = 0;
    if (!readSystemFile(SD_ROOT "/" SYSTEM_FILE, version, size, &hen_reload))
        snprintf(version, size, "unknown");
}

void updateInstalledUltraNX2Version(char* version, size_t size) {
    char* text = readText(SD_ROOT "/" ULTRANX2_VERSION_FILE);
    if (!text || !parseIniValue(text, "UltraNX2", "version", version, size))
        snprintf(version, size, "unknown");
    free(text);
}

bool updateCanReload(void) {
    char version[64];
    int hen_reload = 0;
    return !readSystemFile(SD_ROOT "/" SYSTEM_FILE, version, sizeof(version), &hen_reload) ||
        hen_reload == HEN_RELOAD_VERSION;
}

//-----------------------------------------------------------------------------
// The latest release
//-----------------------------------------------------------------------------

typedef struct {
    unsigned major, minor, release;
    bool candidate;
    unsigned variant;
} UltraNX2Version;

static bool parseUltraNX2Version(const char* text, UltraNX2Version* version) {
    unsigned major = 0, minor = 0, release = 0;
    const char* separator = strstr(text, "-R");
    if (!separator || separator == text) return false;
    char prefix[64];
    const size_t prefix_size = (size_t)(separator - text);
    if (prefix_size >= sizeof(prefix)) return false;
    memcpy(prefix, text, prefix_size);
    prefix[prefix_size] = '\0';
    char* dot = strchr(prefix, '.');
    if (!dot || dot == prefix || dot[1] == '\0' || dot[1] == '.') return false;
    char* end_major = NULL;
    char* end_minor = NULL;
    major = strtoul(prefix, &end_major, 10);
    if (!end_major || end_major != dot) return false;
    minor = strtoul(dot + 1, &end_minor, 10);
    if (!end_minor || *end_minor) return false;
    const char* suffix = separator + 2;
    bool candidate = false;
    if (*suffix == 'C') {
        candidate = true;
        suffix++;
    }
    char* end = NULL;
    release = strtoul(suffix, &end, 10);
    if (!end || end == suffix || release == 0) return false;
    unsigned variant = 0;
    if (!*end) {
        variant = 0;
    } else if (!strcmp(end, "x")) {
        variant = 1;
    } else if (!strcmp(end, "+")) {
        variant = 2;
    } else {
        return false;
    }
    *version = (UltraNX2Version){major, minor, release, candidate, variant};
    return true;
}

static int compareUltraNX2(const char* a, const char* b) {
    UltraNX2Version left, right;
    if (!parseUltraNX2Version(a, &left) || !parseUltraNX2Version(b, &right)) return 0;
    if (left.major != right.major) return left.major > right.major ? 1 : -1;
    if (left.minor != right.minor) return left.minor > right.minor ? 1 : -1;
    if (left.release != right.release) return left.release > right.release ? 1 : -1;
    if (left.candidate != right.candidate)
        return left.candidate ? -1 : 1;
    if (left.variant != right.variant)
        return left.variant > right.variant ? 1 : -1;
    return 0;
}

static bool isUltraNX2Newer(const char* latest, const char* installed) {
    UltraNX2Version new_version, old_version;
    if (!parseUltraNX2Version(latest, &new_version)) return false;
    if (!parseUltraNX2Version(installed, &old_version)) return true;
    return compareUltraNX2(latest, installed) > 0;
}

typedef struct {
    char* text;
    size_t size;
} TextBuffer;

static bool appendText(void* context, const void* bytes, size_t size) {
    TextBuffer* buffer = context;
    if (size > MAX_JSON - buffer->size) return false;
    char* text = realloc(buffer->text, buffer->size + size + 1);
    if (!text) return false;
    memcpy(text + buffer->size, bytes, size);
    buffer->text = text;
    buffer->size += size;
    text[buffer->size] = '\0';
    return true;
}

static const char* getString(json_object* object, const char* key) {
    json_object* value = NULL;
    const char* text = json_object_object_get_ex(object, key, &value)
        ? json_object_get_string(value) : NULL;
    return text ? text : "";
}

/// Reads GitHub's answer about a release: its title and UltraNX2.zip.
/// Release titles such as "UltraNX2 1.0|R2" are normalized to "1.0-R2".
static bool normalizeReleaseName(const char* name, char* version, size_t size) {
    const char* pipe = strchr(name, '|');
    if (!pipe) return false;
    const char* start = name;
    while (*start && !(*start >= '0' && *start <= '9')) start++;
    if (!*start) return false;
    char* dot = NULL;
    unsigned major = (unsigned)strtoul(start, &dot, 10);
    if (!dot || *dot != '.' || dot >= pipe) return false;
    char* end = NULL;
    unsigned minor = (unsigned)strtoul(dot + 1, &end, 10);
    if (!end || end > pipe || (end != pipe && *end != '|')) return false;
    const char* suffix = pipe + 1;
    if (suffix[0] != 'R') return false;
    suffix++;
    const bool candidate = suffix[0] == 'C';
    if (candidate) suffix++;
    char* number_end = NULL;
    unsigned release = (unsigned)strtoul(suffix, &number_end, 10);
    if (!number_end || number_end == suffix) return false;
    const char* variant = "";
    if (!*number_end) {
        variant = "";
    } else if (!strcmp(number_end, "x")) {
        variant = "x";
    } else if (!strcmp(number_end, "+")) {
        variant = "+";
    } else {
        return false;
    }
    snprintf(version, size, "%u.%u-%s%u%s", major, minor, candidate ? "RC" : "R", release, variant);
    return true;
}

static bool parseRelease(const char* text, Release* release) {
    json_object* root = json_tokener_parse(text);
    json_object* assets = NULL;
    const char* name = getString(root, "name");
    if (!normalizeReleaseName(name, release->tag, sizeof(release->tag)))
        snprintf(release->tag, sizeof(release->tag), "%s", getString(root, "tag_name"));
    bool found = false;
    if (release->tag[0] && json_object_object_get_ex(root, "assets", &assets) &&
        json_object_is_type(assets, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(assets) && !found; i++) {
            json_object* asset = json_object_array_get_idx(assets, i);
            const char* digest = getString(asset, "digest");
            const char* url = getString(asset, "browser_download_url");
            json_object* size = NULL;
            if (strcmp(getString(asset, "name"), "UltraNX2.zip") || strncmp(digest, "sha256:", 7) ||
                strlen(digest) != 7 + 64 || strlen(url) >= sizeof(release->url) ||
                !json_object_object_get_ex(asset, "size", &size)) continue;
            strcpy(release->sha256, digest + 7);
            strcpy(release->url, url);
            release->size = (uint64_t)json_object_get_int64(size);
            found = release->size > 0 && release->size <= MAX_ZIP;
        }
    }
    json_object_put(root);
    return found;
}

//-----------------------------------------------------------------------------
// Download
//-----------------------------------------------------------------------------

typedef struct {
    FILE* file;
    const Release* release;
    uint64_t size;
    Sha256Context hash;
    UpdateProgress progress;
    bool write_failed;
} Download;

static bool writeDownload(void* context, const void* bytes, size_t size) {
    Download* download = context;
    if (size > download->release->size - download->size) return false;
    if (fwrite(bytes, 1, size, download->file) != size) {
        download->write_failed = true;
        return false;
    }
    sha256ContextUpdate(&download->hash, bytes, size);
    download->size += size;
    char text[96];
    snprintf(text, sizeof(text), "UltraNX2 %s: %.1f of %.1f MB", download->release->tag,
             (double)download->size / 1e6, (double)download->release->size / 1e6);
    download->progress("Downloading", text,
                       (float)download->size / (float)download->release->size);
    return true;
}

static bool downloadZip(const Release* release, UpdateProgress progress, char* error,
                        size_t error_size) {
    static Download download;
    memset(&download, 0, sizeof(download));
    download.release = release;
    download.progress = progress;
    download.file = makeParents(ZIP_FILE) ? fopen(ZIP_FILE, "wb") : NULL;
    if (!download.file) {
        snprintf(error, error_size, "Could not write to the SD card.");
        return false;
    }
    setvbuf(download.file, NULL, _IOFBF, COPY_SIZE);
    sha256ContextCreate(&download.hash);
    bool ok = httpGet(release->url, writeDownload, &download, error, error_size);
    if (fclose(download.file) && ok) {
        download.write_failed = true;
        ok = false;
    }
    if (download.write_failed) snprintf(error, error_size, "The SD card is full or write-protected.");
    if (!ok) return false;

    unsigned char hash[32];
    char hex[65];
    sha256ContextGetHash(&download.hash, hash);
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", hash[i]);
    if (download.size != release->size || strcmp(hex, release->sha256)) {
        snprintf(error, error_size, "The downloaded file is damaged. Try again.");
        return false;
    }
    return true;
}

//-----------------------------------------------------------------------------
// Unpacking and installing
//-----------------------------------------------------------------------------

/// A relative path that stays below the folder it is put in.
static bool safeName(const char* name) {
    if (!*name || *name == '/' || strpbrk(name, "\\:*?\"<>|")) return false;
    for (const char* part = name; part; part = strchr(part, '/')) {
        if (*part == '/') part++;
        const size_t length = strcspn(part, "/");
        if (!length || !strncmp(part, "..", length < 2 ? 2 : length) ||
            (length == 1 && *part == '.')) return false;
    }
    return true;
}

static bool unpackFile(unzFile zip, const char* path, char* buffer) {
    if (!makeParents(path) || unzOpenCurrentFile(zip) != UNZ_OK) return false;
    FILE* file = fopen(path, "wb");
    int size = file ? 1 : -1;
    while (size > 0) {
        size = unzReadCurrentFile(zip, buffer, COPY_SIZE);
        if (size > 0 && fwrite(buffer, 1, (size_t)size, file) != (size_t)size) size = -1;
    }
    if (file && fclose(file)) size = -1;
    // Also checks the file's CRC.
    return unzCloseCurrentFile(zip) == UNZ_OK && !size;
}

static bool hasFile(const FileList* files, const char* name) {
    for (unsigned i = 0; i < files->count; i++)
        if (!strcmp(files->names[i], name)) return true;
    return false;
}

/// Unpacks the complete CFW contents below folder into NEW_FOLDER.
static bool unpackZip(const char* zip_path, const char* folder, FileList* files,
                      UpdateProgress progress) {
    const size_t prefix = strlen(folder);
    unzFile zip = unzOpen64(zip_path);
    char* buffer = malloc(COPY_SIZE);
    unz_global_info64 global;
    bool ok = zip && buffer && unzGetGlobalInfo64(zip, &global) == UNZ_OK;
    for (uint64_t i = 0; ok && i < global.number_entry; i++) {
        char name[MAX_ENTRY_NAME] = "";
        unz_file_info64 info;
        ok = (i ? unzGoToNextFile(zip) : unzGoToFirstFile(zip)) == UNZ_OK &&
            unzGetCurrentFileInfo64(zip, &info, name, sizeof(name) - 1, NULL, 0, NULL, 0) == UNZ_OK;
        if (!ok || strncmp(name, folder, prefix)) continue;
        const char* relative = name + prefix;
        if (!*relative || name[strlen(name) - 1] == '/') continue;
        ok = info.size_filename < sizeof(name) - 1 && strlen(relative) < MAX_NAME &&
            files->count < MAX_FILES && safeName(relative);
        if (!ok) break;
        char path[MAX_PATH_LENGTH];
        snprintf(path, sizeof(path), "%s/%s", NEW_FOLDER, relative);
        progress("Unpacking", relative, (float)i / (float)global.number_entry);
        ok = unpackFile(zip, path, buffer);
        if (ok) strcpy(files->names[files->count++], relative);
    }
    free(buffer);
    if (zip) unzClose(zip);
    return ok;
}

static void filePaths(const FileList* files, unsigned index, char* source, char* target,
                      char* backup) {
    snprintf(source, MAX_PATH_LENGTH, "%s/%s", NEW_FOLDER, files->names[index]);
    snprintf(target, MAX_PATH_LENGTH, "%s/%s", SD_ROOT, files->names[index]);
    snprintf(backup, MAX_PATH_LENGTH, "%s/%u", OLD_FOLDER, index);
}

/// Moves the unpacked files into place. A failure puts the old ones back.
static bool installFiles(const FileList* files, UpdateProgress progress) {
    char source[MAX_PATH_LENGTH], target[MAX_PATH_LENGTH], backup[MAX_PATH_LENGTH];
    if (!makeParents(OLD_FOLDER "/0")) return false;
    unsigned done = 0;
    bool ok = true;
    for (; ok && done < files->count; done++) {
        filePaths(files, done, source, target, backup);
        progress("Installing", files->names[done], (float)done / (float)files->count);
        ok = makeParents(target) && (!fileExists(target) || !rename(target, backup)) &&
            !rename(source, target);
    }
    while (!ok && done) {
        filePaths(files, --done, source, target, backup);
        if (fileExists(backup)) {
            unlink(target);
            rename(backup, target);
        } else if (!fileExists(source)) {
            // It was new, and is in place.
            unlink(target);
        }
    }
    return ok;
}

static bool unpackAndInstall(const char* zip_path, const char* folder, UpdateProgress progress,
                             void (*before_install)(void), UpdateInfo* info) {
    static FileList files;
    files.count = 0;
    if (!unpackZip(zip_path, folder, &files, progress)) {
        snprintf(info->error, sizeof(info->error), "The release could not be unpacked. "
                 "The zip is damaged, or the SD card is full.");
        return false;
    }
    char version[64];
    int hen_reload = 0;
    if (!hasFile(&files, HEN_FILE) || !hasFile(&files, SYSTEM_FILE) ||
        !readSystemFile(NEW_FOLDER "/" SYSTEM_FILE, version, sizeof(version), &hen_reload)) {
        snprintf(info->error, sizeof(info->error), "The archive is not a UltraNX2 CFW release.");
        return false;
    }
    char* ultranx2_text = readText(NEW_FOLDER "/" ULTRANX2_VERSION_FILE);
    if (ultranx2_text &&
        parseIniValue(ultranx2_text, "UltraNX2", "version", info->version, sizeof(info->version))) {
        // The archive's UltraNX2 version is the displayed/compared version.
    } else if (!info->version[0]) {
        snprintf(info->version, sizeof(info->version), "unknown");
    }
    free(ultranx2_text);
    if (hen_reload != HEN_RELOAD_VERSION && !info->no_reload) {
        snprintf(info->error, sizeof(info->error),
                 "kaiHEN %s cannot be reloaded without a restart, so it was not installed.",
                 info->version);
        return false;
    }
    // The version file last: after a power cut the update is offered again.
    for (unsigned i = 0; i + 1 < files.count; i++) {
        if (strcmp(files.names[i], SYSTEM_FILE)) continue;
        strcpy(files.names[i], files.names[files.count - 1]);
        strcpy(files.names[files.count - 1], SYSTEM_FILE);
    }
    before_install();
    if (!installFiles(&files, progress)) {
        snprintf(info->error, sizeof(info->error),
                 "The files could not be replaced. The old ones were put back.");
        return false;
    }
    return true;
}

/// What updateCheck found.
static Release g_release;

UpdateResult updateCheck(const char* server, UpdateProgress progress, UpdateInfo* info) {
    memset(info, 0, sizeof(*info));
    progress("Checking for an update", "", -1);
    char url[512];
    snprintf(url, sizeof(url), "%s/repos/" REPOSITORY "/releases/latest", server);
    TextBuffer answer = {0};
    bool ok = httpGet(url, appendText, &answer, info->error, sizeof(info->error));
    if (ok && (!answer.text || !parseRelease(answer.text, &g_release))) {
        snprintf(info->error, sizeof(info->error), "The server's answer names no UltraNX2.zip release.");
        ok = false;
    }
    free(answer.text);
    if (!ok) return UpdateResult_Failed;

    char ultranx2[64];
    updateInstalledUltraNX2Version(ultranx2, sizeof(ultranx2));
    strcpy(info->version, g_release.tag);
    info->megabytes = (double)g_release.size / 1e6;
    UltraNX2Version latest, installed;
    const bool latest_valid = parseUltraNX2Version(g_release.tag, &latest);
    const bool installed_valid = parseUltraNX2Version(ultranx2, &installed);
    info->unknown_version = !installed_valid;
    if (!latest_valid) {
        snprintf(info->error, sizeof(info->error), "The latest UltraNX2 version could not be read.");
        return UpdateResult_Failed;
    }
    if (!installed_valid) return UpdateResult_Available;
    const int comparison = compareUltraNX2(g_release.tag, ultranx2);
    info->same_version = comparison == 0;
    return comparison > 0 ? UpdateResult_Available : UpdateResult_Current;
}

UpdateResult updateInstall(UpdateProgress progress, void (*before_install)(void),
                           UpdateInfo* info) {
    removeTree(WORK_FOLDER);
    const bool ok = downloadZip(&g_release, progress, info->error, sizeof(info->error)) &&
        unpackAndInstall(ZIP_FILE, "", progress, before_install, info);
    progress("Cleaning up", "", -1);
    removeTree(WORK_FOLDER);
    return ok ? UpdateResult_Installed : UpdateResult_Failed;
}

//-----------------------------------------------------------------------------
// Zips on the SD card
//-----------------------------------------------------------------------------

static UpdateZip g_zips[MAX_ZIPS];

/// Reads the version from the zip's current file, its system.json.
static bool readZipVersion(unzFile zip, UpdateZip* out) {
    char* text = calloc(1, MAX_SYSTEM_FILE);
    if (!text || unzOpenCurrentFile(zip) != UNZ_OK) {
        free(text);
        return false;
    }
    int used = 0, size = 0;
    while (used < MAX_SYSTEM_FILE - 1 &&
           (size = unzReadCurrentFile(zip, text + used, (unsigned)(MAX_SYSTEM_FILE - 1 - used))) > 0)
        used += size;
    const bool read = unzCloseCurrentFile(zip) == UNZ_OK && size >= 0;
    int hen_reload = 0;
    const bool found = read && parseSystem(text, out->version, sizeof(out->version), &hen_reload);
    free(text);
    out->no_reload = hen_reload != HEN_RELOAD_VERSION;
    return found;
}

static bool readZipUltraNX2Version(unzFile zip, UpdateZip* out) {
    char* text = calloc(1, MAX_SYSTEM_FILE);
    if (!text || unzOpenCurrentFile(zip) != UNZ_OK) {
        free(text);
        return false;
    }
    int used = 0, size = 0;
    while (used < MAX_SYSTEM_FILE - 1 &&
           (size = unzReadCurrentFile(zip, text + used, (unsigned)(MAX_SYSTEM_FILE - 1 - used))) > 0)
        used += size;
    const bool read = unzCloseCurrentFile(zip) == UNZ_OK && size >= 0;
    const bool found = read &&
        parseIniValue(text, "UltraNX2", "version", out->ultranx2, sizeof(out->ultranx2));
    free(text);
    return found;
}

/// Looks for a folder with kaihen/system.json and HEN, wherever the zip has it.
static bool inspectZip(const char* path, UpdateZip* out) {
    unzFile zip = unzOpen64(path);
    unz_global_info64 global;
    bool found = false;
    bool ok = zip && unzGetGlobalInfo64(zip, &global) == UNZ_OK &&
        global.number_entry <= MAX_ZIP_ENTRIES;
    for (uint64_t i = 0; ok && !found && i < global.number_entry; i++) {
        char name[MAX_ENTRY_NAME] = "";
        unz64_file_pos position;
        ok = (i ? unzGoToNextFile(zip) : unzGoToFirstFile(zip)) == UNZ_OK &&
            unzGetCurrentFileInfo64(zip, NULL, name, sizeof(name) - 1, NULL, 0, NULL, 0) == UNZ_OK;
        const size_t length = strlen(name), end = strlen(SYSTEM_FILE);
        if (!ok || length < end || strcmp(name + length - end, SYSTEM_FILE)) continue;
        const size_t folder = length - end;
        if (folder >= sizeof(out->folder) || (folder && name[folder - 1] != '/')) continue;
        memcpy(out->folder, name, folder);
        out->folder[folder] = '\0';
        strcpy(name + folder, HEN_FILE);
        ok = unzGetFilePos64(zip, &position) == UNZ_OK;
        const bool hen = ok && unzLocateFile(zip, name, 1) == UNZ_OK;
        ok = ok && unzGoToFilePos64(zip, &position) == UNZ_OK;
        found = ok && hen && readZipVersion(zip, out);
    }
    snprintf(out->ultranx2, sizeof(out->ultranx2), "unknown");
    for (uint64_t i = 0; i < global.number_entry; i++) {
        char name[MAX_ENTRY_NAME] = "";
        unz64_file_pos position;
        ok = (i ? unzGoToNextFile(zip) : unzGoToFirstFile(zip)) == UNZ_OK &&
            unzGetCurrentFileInfo64(zip, NULL, name, sizeof(name) - 1, NULL, 0, NULL, 0) == UNZ_OK &&
            unzGetFilePos64(zip, &position) == UNZ_OK;
        const size_t length = strlen(name), suffix = strlen(ULTRANX2_VERSION_FILE);
        if (!ok) break;
        if (length < suffix || strcmp(name + length - suffix, ULTRANX2_VERSION_FILE)) continue;
        if (unzLocateFile(zip, name, 1) == UNZ_OK)
            readZipUltraNX2Version(zip, out);
        unzGoToFilePos64(zip, &position);
    }
    if (zip) unzClose(zip);
    return found;
}

const UpdateZip* updateFindZips(UpdateProgress progress, unsigned* count) {
    static UpdateZip zip;
    char installed_ultranx2[64];
    updateInstalledUltraNX2Version(installed_ultranx2, sizeof(installed_ultranx2));
    *count = 0;
    progress("Looking for UltraNX2 zips", "", -1);
    DIR* folder = opendir(SD_ROOT "/");
    struct dirent* entry;
    while (folder && (entry = readdir(folder))) {
        const size_t length = strlen(entry->d_name);
        char path[MAX_PATH_LENGTH];
        struct stat file;
        memset(&zip, 0, sizeof(zip));
        // macOS puts a "._" file beside each one it copies.
        if (length < 4 || length >= sizeof(zip.name) || entry->d_name[0] == '.' ||
            strcasecmp(entry->d_name + length - 4, ".zip")) continue;
        snprintf(path, sizeof(path), "%s/%s", SD_ROOT, entry->d_name);
        if (stat(path, &file) || !S_ISREG(file.st_mode)) continue;
        progress("Looking for UltraNX2 zips", entry->d_name, -1);
        if (!inspectZip(path, &zip)) continue;
        strcpy(zip.name, entry->d_name);
        zip.megabytes = (double)file.st_size / 1e6;
        zip.installed = !strcmp(zip.ultranx2, installed_ultranx2);
        zip.older = isUltraNX2Newer(installed_ultranx2, zip.ultranx2);
        unsigned at = *count;
        while (at && isUltraNX2Newer(zip.ultranx2, g_zips[at - 1].ultranx2)) at--;
        if (at == MAX_ZIPS) continue;
        if (*count < MAX_ZIPS) (*count)++;
        memmove(&g_zips[at + 1], &g_zips[at], (*count - at - 1) * sizeof(zip));
        g_zips[at] = zip;
    }
    if (folder) closedir(folder);
    UltraNX2Version parsed_installed;
    const bool installed_valid =
        parseUltraNX2Version(installed_ultranx2, &parsed_installed);
    for (unsigned i = 0; i < *count; i++) {
        UltraNX2Version parsed_archive, parsed_max;
        g_zips[i].latest = parseUltraNX2Version(g_zips[i].ultranx2, &parsed_archive) &&
            parseUltraNX2Version(g_zips[0].ultranx2, &parsed_max) &&
            compareUltraNX2(g_zips[i].ultranx2, g_zips[0].ultranx2) == 0 &&
            (!installed_valid ||
             compareUltraNX2(g_zips[0].ultranx2, installed_ultranx2) >= 0);
    }
    return g_zips;
}

UpdateResult updateInstallZip(const UpdateZip* zip, bool delete_zip, UpdateProgress progress,
                              void (*before_install)(void), UpdateInfo* info) {
    memset(info, 0, sizeof(*info));
    strcpy(info->version, zip->ultranx2);
    info->no_reload = zip->no_reload;
    char path[MAX_PATH_LENGTH];
    snprintf(path, sizeof(path), "%s/%s", SD_ROOT, zip->name);
    removeTree(WORK_FOLDER);
    const bool ok = unpackAndInstall(path, zip->folder, progress, before_install, info);
    progress("Cleaning up", "", -1);
    removeTree(WORK_FOLDER);
    if (ok && delete_zip) info->zip_left = unlink(path) != 0;
    return ok ? UpdateResult_Installed : UpdateResult_Failed;
}
