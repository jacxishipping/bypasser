/*
 * tr4mpass-launcher -- single-file Windows distribution wrapper.
 *
 * The tr4mpass executable cannot be linked statically: the MSYS2 import
 * libraries for libplist and libusb are dllimport-only, so the build always
 * needs the MinGW DLLs beside it.  This launcher is the one-file alternative:
 *
 *   make onefile
 *
 * appends dist/ (exe, DLLs, start.ps1, README.txt) to a copy of this launcher
 * as a small uncompressed archive.  On first run it unpacks that payload next
 * to itself -- or into %LOCALAPPDATA%\tr4mpass when the install directory is
 * read-only -- and then starts tr4mpass.exe with the arguments it was given.
 *
 * The payload is located from the end of the file:
 *
 *   [launcher]
 *   [payload]
 *   [TP_PAYLOAD_MAGIC (8 bytes)]
 *   [uint64 payload size, little endian]
 *   [TP_PAYLOAD_MAGIC (8 bytes)]
 *
 * and the payload itself is:
 *
 *   [uint32 entry count]
 *   [uint32 name length][name bytes][uint64 data length][data bytes] ...
 *
 * Keeping the format this simple means the launcher needs no decompressor and
 * no shell integration -- it only writes the files out.
 */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Same bytes as scripts/onefile/build_payload.ps1. */
static const unsigned char TP_PAYLOAD_MAGIC[8] = {
    'T', 'P', 'P', 'A', 'Y', 'L', 'D', '2'
};

#define TP_TRAILER_SIZE (8u + 8u + 8u)
#define TP_EXE_NAME     "tr4mpass.exe"
#define TP_MAX_NAME     260
#define TP_IO_BUF       (1u << 16)

/* ---------------------------------------------------------------- */
/* Helpers                                                          */
/* ---------------------------------------------------------------- */

static int file_exists(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void join_path(char *out, size_t cap, const char *dir, const char *name)
{
    _snprintf(out, cap, "%s\\%s", dir, name);
    out[cap - 1] = '\0';
}

/* Full path of this launcher. */
static int self_path(char *out, size_t cap)
{
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    return n != 0 && n < cap;
}

/* Strips the file name from a path, leaving its directory. */
static void path_dir(char *path)
{
    char *slash = strrchr(path, '\\');
    if (slash)
        *slash = '\0';
}

/* Reports an error on stderr when there is somewhere to read it, and in a
 * message box otherwise (double-clicked from Explorer). */
static void report(const char *text)
{
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    DWORD type = err ? GetFileType(err) : FILE_TYPE_UNKNOWN;
    if (type != FILE_TYPE_UNKNOWN)
        fprintf(stderr, "tr4mpass: %s\n", text);
    else
        MessageBoxA(NULL, text, "tr4mpass", MB_ICONERROR);
}

/* True when this process owns its console, i.e. it was started by
 * double-clicking in Explorer rather than from an existing shell. */
static int owns_console(void)
{
    DWORD pids[2];
    return GetConsoleProcessList(pids, 2) == 1;
}

/* Keeps the window open after a double-clicked run so the output can be
 * read. Reads a line, so a redirected or closed stdin does not block. */
static int finish(int rc)
{
    if (owns_console()) {
        printf("\nPress Enter to close...");
        fflush(stdout);
        int c;
        while ((c = getchar()) != EOF && c != '\n')
            ;
    }
    return rc;
}

/* Creates path and every missing parent directory. */
static int make_dirs(const char *path)
{
    char tmp[MAX_PATH];
    _snprintf(tmp, sizeof tmp, "%s", path);
    tmp[sizeof tmp - 1] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p != '\\')
            continue;
        *p = '\0';
        CreateDirectoryA(tmp, NULL);
        *p = '\\';
    }
    CreateDirectoryA(tmp, NULL);
    return GetFileAttributesA(tmp) != INVALID_FILE_ATTRIBUTES;
}

static int read_exact(FILE *f, void *buf, size_t len)
{
    return fread(buf, 1, len, f) == len;
}

static uint32_t read_u32(FILE *f, int *ok)
{
    unsigned char b[4];
    if (!read_exact(f, b, sizeof b)) {
        *ok = 0;
        return 0;
    }
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 |
           (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static uint64_t read_u64(FILE *f, int *ok)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        unsigned char b;
        if (!read_exact(f, &b, 1)) {
            *ok = 0;
            return 0;
        }
        v |= (uint64_t)b << (8 * i);
    }
    return v;
}

/* ---------------------------------------------------------------- */
/* Payload                                                          */
/* ---------------------------------------------------------------- */

/* Reads the trailer and returns the payload offset, or 0 when this
 * executable carries no payload. */
static uint64_t payload_offset(FILE *f, uint64_t *size)
{
    unsigned char trailer[TP_TRAILER_SIZE];
    uint64_t total;

    if (_fseeki64(f, 0, SEEK_END) != 0)
        return 0;
    total = (uint64_t)_ftelli64(f);
    if (total < TP_TRAILER_SIZE)
        return 0;
    if (_fseeki64(f, (__int64)(total - TP_TRAILER_SIZE), SEEK_SET) != 0)
        return 0;
    if (!read_exact(f, trailer, TP_TRAILER_SIZE))
        return 0;

    /* [magic][size][magic] */
    if (memcmp(trailer, TP_PAYLOAD_MAGIC, 8) != 0)
        return 0;
    if (memcmp(trailer + 16, TP_PAYLOAD_MAGIC, 8) != 0)
        return 0;

    uint64_t sz = 0;
    for (int i = 0; i < 8; i++)
        sz |= (uint64_t)trailer[8 + i] << (8 * i);

    if (sz == 0 || sz > total - TP_TRAILER_SIZE)
        return 0;
    *size = sz;
    return total - TP_TRAILER_SIZE - sz;
}

/* Names come from our own build, but never trust an archive to stay inside
 * the target directory. */
static int name_is_safe(const char *name)
{
    if (name[0] == '\0' || name[0] == '/' || name[0] == '\\')
        return 0;
    if (name[1] == ':')
        return 0;

    const char *p = name;
    for (;;) {
        const char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == 0 || (len == 1 && p[0] == '.') ||
            (len == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        if (!end)
            break;
        p = end + 1;
    }
    return 1;
}

/* Unpacks every entry of the payload into dir. */
static int unpack_payload(const char *self, uint64_t off, const char *dir)
{
    FILE *in = fopen(self, "rb");
    if (!in)
        return 0;
    if (_fseeki64(in, (__int64)off, SEEK_SET) != 0) {
        fclose(in);
        return 0;
    }

    int ok = 1;
    uint32_t count = read_u32(in, &ok);
    char *buf = (char *)malloc(TP_IO_BUF);
    if (!buf)
        ok = 0;

    for (uint32_t i = 0; ok && i < count; i++) {
        uint32_t name_len = read_u32(in, &ok);
        if (!ok || name_len == 0 || name_len >= TP_MAX_NAME) {
            ok = 0;
            break;
        }
        char name[TP_MAX_NAME];
        if (!read_exact(in, name, name_len)) {
            ok = 0;
            break;
        }
        name[name_len] = '\0';
        if (!name_is_safe(name)) {
            ok = 0;
            break;
        }

        uint64_t data_len = read_u64(in, &ok);
        if (!ok)
            break;

        char path[MAX_PATH];
        join_path(path, sizeof path, dir, name);
        for (char *p = path; *p; p++)
            if (*p == '/')
                *p = '\\';
        char *slash = strrchr(path, '\\');
        if (slash) {
            *slash = '\0';
            int dirs_ok = make_dirs(path);
            *slash = '\\';
            if (!dirs_ok) {
                ok = 0;
                break;
            }
        }

        FILE *out = fopen(path, "wb");
        if (!out) {
            ok = 0;
            break;
        }
        uint64_t left = data_len;
        while (left > 0) {
            size_t want = left < TP_IO_BUF ? (size_t)left : TP_IO_BUF;
            if (!read_exact(in, buf, want) ||
                fwrite(buf, 1, want, out) != want) {
                ok = 0;
                break;
            }
            left -= want;
        }
        if (fclose(out) != 0)
            ok = 0;
    }

    free(buf);
    fclose(in);
    return ok;
}

/* Runs the unpacked tr4mpass.exe, forwarding our own arguments. */
static int run_payload(const char *dir)
{
    char exe_path[MAX_PATH];
    join_path(exe_path, sizeof exe_path, dir, TP_EXE_NAME);

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    /* One slot for the program name, one per argument, one for NULL. */
    char **args = (char **)calloc((size_t)argc + 1, sizeof(char *));
    if (!args) {
        if (argv)
            LocalFree(argv);
        return 127;
    }
    args[0] = exe_path;
    for (int i = 1; i < argc; i++) {
        int need = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, NULL, 0, NULL, NULL);
        args[i] = (char *)malloc((size_t)need);
        if (!args[i])
            break;
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, args[i], need, NULL, NULL);
    }
    if (argv)
        LocalFree(argv);

    intptr_t rc = _spawnv(_P_WAIT, exe_path, (const char *const *)args);

    for (int i = 1; i < argc; i++)
        free(args[i]);
    free(args);

    return rc < 0 ? 127 : (int)rc;
}

/* ---------------------------------------------------------------- */
/* Entry point                                                      */
/* ---------------------------------------------------------------- */

int main(void)
{
    char self[MAX_PATH];
    if (!self_path(self, sizeof self)) {
        report("Could not determine the launcher's location.");
        return 1;
    }

    char dir[MAX_PATH];
    _snprintf(dir, sizeof dir, "%s", self);
    dir[sizeof dir - 1] = '\0';
    path_dir(dir);

    char exe_path[MAX_PATH];
    join_path(exe_path, sizeof exe_path, dir, TP_EXE_NAME);
    if (file_exists(exe_path))
        return finish(run_payload(dir));

    FILE *f = fopen(self, "rb");
    if (!f) {
        char msg[MAX_PATH + 64];
        _snprintf(msg, sizeof msg, "Could not open the launcher executable: %s", self);
        msg[sizeof msg - 1] = '\0';
        report(msg);
        return 1;
    }
    uint64_t size = 0;
    uint64_t off = payload_offset(f, &size);
    fclose(f);
    if (off == 0) {
        report("No embedded payload found, and tr4mpass.exe is not next to this file.\n"
               "Download the full distribution instead.");
        return 1;
    }

    /* Prefer unpacking beside the launcher; fall back to %LOCALAPPDATA%
     * when that directory is not writable (e.g. Program Files). */
    char target[MAX_PATH];
    _snprintf(target, sizeof target, "%s", dir);
    target[sizeof target - 1] = '\0';

    char probe[MAX_PATH];
    join_path(probe, sizeof probe, dir, ".tr4mpass-write-probe");
    FILE *test = fopen(probe, "wb");
    if (test) {
        fclose(test);
        DeleteFileA(probe);
    } else {
        const char *base = getenv("LOCALAPPDATA");
        if (!base)
            base = getenv("TEMP");
        if (!base) {
            report("No writable directory to unpack into.");
            return 1;
        }
        join_path(target, sizeof target, base, "tr4mpass");
        make_dirs(target);
    }

    if (!unpack_payload(self, off, target)) {
        report("Failed to unpack the embedded files.");
        return 1;
    }

    char unpacked_exe[MAX_PATH];
    join_path(unpacked_exe, sizeof unpacked_exe, target, TP_EXE_NAME);
    if (!file_exists(unpacked_exe)) {
        report("Failed to unpack the embedded files.");
        return 1;
    }
    return finish(run_payload(target));
}
