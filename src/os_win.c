/* Factory: Windows 10 and later. The manifest of the executable makes UTF-8 the
 * code page of the process, so paths and arguments need no conversion.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "os.h"

#include <windows.h>

#include <bcrypt.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>

void os_setup(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
}

int64_t os_now_ms(void) {
    FILETIME t;
    GetSystemTimePreciseAsFileTime(&t);
    return (int64_t)(((uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime) / 10000) - INT64_C(11644473600000);
}
int64_t os_monotonic_ms(void) { return (int64_t)GetTickCount64(); }
void os_sleep_ms(int ms) { Sleep((DWORD)ms); }
bool os_random(void *out, size_t n) {
    return BCryptGenRandom(NULL, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

/* The common errors read the same on every system. */
static const char *error_text(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return "No such file or directory";
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: return "Permission denied";
    case ERROR_DIRECTORY: return "Not a directory";
    case ERROR_DISK_FULL: return "No space left on device";
    default: return arena_printf("Windows error %lu", (unsigned long)e);
    }
}

/* ---- folders ---- */

struct Folder {
    char *path; /* absolute */
    HANDLE h;   /* held open, so that the folder cannot be moved or replaced */
};
struct OsFile {
    HANDLE h;
};

static HANDLE hold_folder(const char *path, bool follow) {
    /* No FILE_SHARE_DELETE: while the handle is open, the name stays bound to this folder. */
    HANDLE h = CreateFileA(path, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), NULL);
    if (h == INVALID_HANDLE_VALUE) return h;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD bad = !GetFileInformationByHandle(h, &info) ? GetLastError()
                : info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && !follow ? ERROR_REPARSE_TAG_INVALID
                : !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? ERROR_DIRECTORY : 0;
    if (!bad) return h;
    CloseHandle(h);
    SetLastError(bad);
    return INVALID_HANDLE_VALUE;
}

Folder *os_open_folder(const char *path, const char **error) {
    char full[4096];
    DWORD n = GetFullPathNameA(path, sizeof full, full, NULL);
    HANDLE h = n && n < sizeof full ? hold_folder(full, true) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return *error = error_text(GetLastError()), NULL;
    while (n > 3 && (full[n - 1] == '\\' || full[n - 1] == '/')) full[--n] = 0;
    Folder *f = xmalloc(sizeof *f);
    f->path = xmalloc(n + 1);
    memcpy(f->path, full, n + 1);
    f->h = h;
    return f;
}

void os_close_folder(Folder *f) {
    if (!f) return;
    CloseHandle(f->h);
    free(f->path);
    free(f);
}

/* Names that Windows would read as something other than a plain file. */
static bool plain_name(const char *s, size_t n) {
    static const char *const devices[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$"};
    if (n == 0 || s[n - 1] == '.' || s[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] < 32 || strchr("\\:*?\"<>|", s[i])) return false;
    size_t stem = 0;
    while (stem < n && s[stem] != '.') stem++;
    while (stem > 0 && s[stem - 1] == ' ') stem--;
    for (size_t i = 0; i < sizeof devices / sizeof *devices; i++)
        if (strlen(devices[i]) == stem && _strnicmp(s, devices[i], stem) == 0) return false;
    /* COM1 to COM9 and LPT1 to LPT9, also with superscript digits */
    if (stem >= 4 && stem <= 5 && (_strnicmp(s, "COM", 3) == 0 || _strnicmp(s, "LPT", 3) == 0) && !(s[3] >= 'A' && s[3] <= 'z'))
        return false;
    return true;
}

typedef struct {
    VEC(HANDLE) held;
    char *full;
} Way;

static void leave(Way *w) {
    for (int i = 0; i < w->held.n; i++) CloseHandle(w->held.v[i]);
    free(w->held.v);
}

/* Hold every folder on the way to the last part, so that none can be swapped
 * for a link after it was looked at. Returns an error message or NULL. */
static const char *walk(Folder *f, const char *path, Way *w) {
    memset(w, 0, sizeof *w);
    Buf b = {0};
    buf_puts(&b, f->path);
    const char *err = NULL;
    for (const char *p = path; !err;) {
        size_t n = strcspn(p, "/");
        if (!plain_name(p, n)) {
            err = "the name is not allowed on this system";
            break;
        }
        buf_putc(&b, '\\');
        buf_putn(&b, p, n);
        if (!p[n]) break;
        HANDLE h = hold_folder(buf_str(&b), false);
        if (h == INVALID_HANDLE_VALUE)
            err = GetLastError() == ERROR_REPARSE_TAG_INVALID ? "symbolic links are not followed" : error_text(GetLastError());
        else vec_push(w->held, h);
        p += n + 1;
    }
    w->full = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    if (err) leave(w);
    return err;
}

static const char *open_file(Folder *f, const char *path, DWORD access, DWORD how, HANDLE *out) {
    Way w;
    const char *err = walk(f, path, &w);
    if (err) return err;
    HANDLE h = CreateFileA(w.full, access | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, NULL, how,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_ATTRIBUTE_NORMAL, NULL);
    BY_HANDLE_FILE_INFORMATION info;
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError(), a = GetFileAttributesA(w.full);
        bool folder = a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_DIRECTORY;
        bool link = a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_REPARSE_POINT;
        err = link ? "symbolic links are not followed" : folder ? "not a regular file" : error_text(e);
    } else if (!GetFileInformationByHandle(h, &info) || GetFileType(h) != FILE_TYPE_DISK ||
               info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        err = "not a regular file";
    } else if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        err = "symbolic links are not followed";
    }
    if (err && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    leave(&w);
    *out = h;
    return err;
}

const char *os_open_beneath(Folder *f, const char *path, OsFile **out, int64_t *size) {
    HANDLE h;
    const char *err = open_file(f, path, GENERIC_READ, OPEN_EXISTING, &h);
    if (err) return err;
    LARGE_INTEGER n;
    *size = GetFileSizeEx(h, &n) ? n.QuadPart : 0;
    *out = xmalloc(sizeof **out);
    (*out)->h = h;
    return NULL;
}

int64_t os_read_file(OsFile *f, char *out, size_t n) {
    DWORD got;
    return ReadFile(f->h, out, n > 1u << 30 ? 1u << 30 : (DWORD)n, &got, NULL) ? (int64_t)got : -1;
}

void os_close_file(OsFile *f) {
    CloseHandle(f->h);
    free(f);
}

const char *os_read_beneath(Folder *f, const char *path, size_t max, Buf *out) {
    OsFile *file;
    int64_t size, k;
    const char *err = os_open_beneath(f, path, &file, &size);
    if (err) return err;
    char tmp[65536];
    while ((k = os_read_file(file, tmp, sizeof tmp)) > 0 && out->len <= max) buf_putn(out, tmp, (size_t)k);
    if (k < 0) err = error_text(GetLastError());
    os_close_file(file);
    return err;
}

const char *os_write_beneath(Folder *f, const char *path, const char *data, size_t n, bool append) {
    HANDLE h;
    const char *err = open_file(f, path, append ? FILE_APPEND_DATA : GENERIC_WRITE, OPEN_ALWAYS, &h);
    if (err) return err;
    if (!append && !SetEndOfFile(h)) err = error_text(GetLastError());
    for (size_t off = 0; !err && off < n;) {
        DWORD k, want = n - off > 1u << 30 ? 1u << 30 : (DWORD)(n - off);
        if (WriteFile(h, data + off, want, &k, NULL)) off += k;
        else err = error_text(GetLastError());
    }
    CloseHandle(h);
    return err;
}

const char *os_remove_beneath(Folder *f, const char *path) {
    Way w;
    const char *err = walk(f, path, &w);
    if (err) return err;
    if (!DeleteFileA(w.full)) err = error_text(GetLastError());
    leave(&w);
    return err;
}

const char *os_list_beneath(Folder *f, const char *path, Names *out) {
    Way w = {0};
    const char *err = strcmp(path, ".") == 0 ? NULL : walk(f, path, &w);
    if (err) return err;
    const char *full = w.full ? w.full : f->path;
    HANDLE self = hold_folder(full, !w.full);
    if (self == INVALID_HANDLE_VALUE) {
        err = GetLastError() == ERROR_REPARSE_TAG_INVALID ? "symbolic links are not followed" : error_text(GetLastError());
    } else {
        WIN32_FIND_DATAA d;
        HANDLE h = FindFirstFileA(arena_printf("%s\\*", full), &d);
        if (h == INVALID_HANDLE_VALUE) {
            err = error_text(GetLastError());
        } else {
            do
                if (strcmp(d.cFileName, ".") != 0 && strcmp(d.cFileName, "..") != 0)
                    vec_push(*out, arena_strn(d.cFileName, strlen(d.cFileName)));
            while (FindNextFileA(h, &d));
            FindClose(h);
        }
        CloseHandle(self);
    }
    leave(&w);
    return err;
}

/* ---- processes ---- */

const char *const os_basic_env[] = {"PATH", "SYSTEMROOT", "SYSTEMDRIVE", "WINDIR", "TEMP", "TMP", "USERPROFILE", "PATHEXT", "COMSPEC"};
const int os_basic_env_count = 9;

/* Quote an argument the way the C runtime takes it apart. */
static void quote(Buf *b, const char *s) {
    buf_putc(b, '"');
    for (;; s++) {
        int slashes = 0;
        while (*s == '\\') s++, slashes++;
        if (!*s || *s == '"') slashes = slashes * 2 + (*s == '"');
        while (slashes-- > 0) buf_putc(b, '\\');
        if (!*s) break;
        buf_putc(b, *s);
    }
    buf_putc(b, '"');
}

/* Find the program. Batch files are refused, because the command interpreter
 * takes their arguments apart by rules of its own. */
static const char *find_program(const char *name, char *path, DWORD size) {
    DWORD n = strpbrk(name, "/\\") ? SearchPathA(".", name, ".exe", size, path, NULL)
                                   : SearchPathA(getenv("PATH"), name, ".exe", size, path, NULL);
    if (!n || n >= size) return "No such file or directory";
    const char *dot = strrchr(path, '.');
    if (dot && (_stricmp(dot, ".bat") == 0 || _stricmp(dot, ".cmd") == 0)) return "batch files cannot be run";
    return NULL;
}

typedef struct {
    HANDLE pipe;
    Buf *out;
    const char *data;
    size_t n;
    volatile LONG *size;
} Pump;

static unsigned __stdcall pump_out(void *arg) {
    Pump *p = arg;
    char tmp[65536];
    DWORD k;
    while (ReadFile(p->pipe, tmp, sizeof tmp, &k, NULL) && k > 0) {
        buf_putn(p->out, tmp, k);
        InterlockedExchangeAdd(p->size, (LONG)k);
    }
    CloseHandle(p->pipe);
    return 0;
}

static unsigned __stdcall pump_in(void *arg) {
    Pump *p = arg;
    DWORD k;
    for (size_t off = 0; off < p->n; off += k)
        if (!WriteFile(p->pipe, p->data + off, p->n - off > 65536 ? 65536 : (DWORD)(p->n - off), &k, NULL)) break;
    CloseHandle(p->pipe);
    return 0;
}

static HANDLE start(char *const *argv, char *const *env, HANDLE io[3], HANDLE job, HANDLE *process, const char **error) {
    char program[4096];
    if ((*error = find_program(argv[0], program, sizeof program))) return NULL;
    Buf line = {0}, vars = {0};
    for (int i = 0; argv[i]; i++) {
        if (i) buf_putc(&line, ' ');
        quote(&line, argv[i]);
    }
    for (int i = 0; env && env[i]; i++) buf_putn(&vars, env[i], strlen(env[i]) + 1);
    buf_putc(&vars, 0);
    /* The child gets these three handles and no other. */
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST list = xmalloc(size);
    STARTUPINFOEXA si = {.StartupInfo = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = io[0], .hStdOutput = io[1], .hStdError = io[2]}};
    PROCESS_INFORMATION pi = {0};
    HANDLE share[3] = {io[0], io[1], io[2]};
    int nshare = io[1] == io[2] ? 2 : 3;
    bool ok = InitializeProcThreadAttributeList(list, 1, 0, &size) &&
              UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, share, (SIZE_T)nshare * sizeof *share, NULL, NULL);
    si.lpAttributeList = list;
    ok = ok && CreateProcessA(program, line.p, NULL, NULL, TRUE,
                              EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | (job ? CREATE_NO_WINDOW : 0),
                              env ? vars.p : NULL, NULL, &si.StartupInfo, &pi);
    if (!ok) *error = error_text(GetLastError());
    DeleteProcThreadAttributeList(list);
    free(list);
    buf_free(&line);
    buf_free(&vars);
    if (!ok) return NULL;
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return *process = pi.hProcess;
}

const char *os_run(const OsCommand *c, OsResult *r) {
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
    HANDLE in[2] = {0}, out[2] = {0}, err[2] = {0}, process = NULL;
    /* Closing the job ends the process and everything it started. */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {.BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE}};
    const char *error = NULL;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) ||
        !CreatePipe(&in[0], &in[1], &sa, 0) || !CreatePipe(&out[0], &out[1], &sa, 0) || !CreatePipe(&err[0], &err[1], &sa, 0))
        error = error_text(GetLastError());
    if (!error) {
        SetHandleInformation(in[1], HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out[0], HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(err[0], HANDLE_FLAG_INHERIT, 0);
        HANDLE io[3] = {in[0], out[1], err[1]};
        start(c->argv, c->env, io, job, &process, &error);
    }
    if (in[0]) CloseHandle(in[0]);
    if (out[1]) CloseHandle(out[1]);
    if (err[1]) CloseHandle(err[1]);
    if (error) {
        if (in[1]) CloseHandle(in[1]);
        if (out[0]) CloseHandle(out[0]);
        if (err[0]) CloseHandle(err[0]);
        if (job) CloseHandle(job);
        return error;
    }
    volatile LONG size = 0;
    Pump pumps[3] = {{.pipe = in[1], .data = c->input, .n = c->input_len}, {.pipe = out[0], .out = &r->out, .size = &size},
                     {.pipe = err[0], .out = &r->err, .size = &size}};
    HANDLE threads[3];
    for (int i = 0; i < 3; i++) threads[i] = (HANDLE)_beginthreadex(NULL, 0, i ? pump_out : pump_in, &pumps[i], 0, NULL);
    int64_t deadline = os_monotonic_ms() + (c->timeout_ms > 86400000 ? 86400000 : c->timeout_ms);
    while (WaitForSingleObject(process, 20) == WAIT_TIMEOUT && !error) {
        if (os_monotonic_ms() >= deadline) error = "timed out";
        else if (c->cancelled && c->cancelled(c->ctx)) error = "cancelled";
        else if ((size_t)size > c->max_output) error = "the output is too large";
    }
    if (error) TerminateJobObject(job, 1);
    WaitForSingleObject(process, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(process, &status);
    /* Whatever still holds the pipes gets what is left of the time. */
    int64_t left = deadline - os_monotonic_ms();
    if (!error && WaitForMultipleObjects(2, threads + 1, TRUE, left > 0 ? (DWORD)left : 0) == WAIT_TIMEOUT) error = "timed out";
    CloseHandle(job);
    WaitForMultipleObjects(3, threads, TRUE, INFINITE);
    for (int i = 0; i < 3; i++) CloseHandle(threads[i]);
    CloseHandle(process);
    r->status = (int)status;
    return error;
}

int os_run_attached(char *const *argv) {
    fflush(NULL);
    HANDLE io[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)}, process;
    for (int i = 0; i < 3; i++) SetHandleInformation(io[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    const char *error = NULL;
    if (!start(argv, NULL, io, NULL, &process, &error)) return -1;
    WaitForSingleObject(process, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(process, &status);
    CloseHandle(process);
    return (int)status;
}

const char *os_self(void) {
    char path[4096];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
    return n && n < sizeof path ? arena_strn(path, n) : NULL;
}

int os_read_input(char *out, int n) { return _read(0, out, (unsigned)n); }

/* ---- odds and ends ---- */

/* The profile folders of Windows are private to their user already. */
FILE *os_create_private(const char *path) { return fopen(path, "wbx"); }
bool os_replace(const char *from, const char *to) {
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)) return true;
    errno = EACCES;
    return false;
}
bool os_make_folder(const char *path) { return _mkdir(path) == 0 || errno == EEXIST; }

char *os_temporary_folder(void) {
    char base[MAX_PATH + 1];
    uint64_t r;
    if (!GetTempPathA(sizeof base, base) || !os_random(&r, sizeof r)) return NULL;
    char *dir = arena_printf("%sfactory-%016llx", base, (unsigned long long)r);
    return _mkdir(dir) == 0 ? dir : NULL;
}

void os_remove_file(const char *path) { DeleteFileA(path); }
void os_remove_folder(const char *path) { RemoveDirectoryA(path); }

static bool final_path(const char *path, char *out, DWORD n) {
    HANDLE h = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD k = GetFinalPathNameByHandleA(h, out, n, 0);
    CloseHandle(h);
    return k && k < n;
}

bool os_inside_current(const char *path) {
    char root[4096], real[4096];
    if (strpbrk(path, ":\\") || !final_path(".", root, sizeof root) || !final_path(path, real, sizeof real)) return false;
    size_t n = strlen(root);
    return strncmp(real, root, n) == 0 && (real[n] == '\\' || root[n - 1] == '\\');
}

bool os_append_line(const char *path, const char *line, size_t n) {
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD k = 0;
    bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, line, (DWORD)n, &k, NULL) && k == n;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok;
}

void *os_load_library(const char *const *names, int n) {
    HMODULE lib = NULL;
    for (int i = 0; !lib && i < n; i++) lib = LoadLibraryExA(names[i], NULL, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    return lib;
}

void *os_symbol(void *library, const char *name) { return (void *)(uintptr_t)GetProcAddress(library, name); }

#else
typedef int not_windows;
#endif
