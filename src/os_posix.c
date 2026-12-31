/* Factory: Linux, macOS, Android and iOS.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef _WIN32
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* for O_NOFOLLOW and mkdtemp */
#endif
#include "os.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#include <mach-o/dyld.h>
#endif

extern char **environ;

void os_setup(void) {}

static int64_t clock_ms(clockid_t id) {
    struct timespec t;
    clock_gettime(id, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
int64_t os_now_ms(void) { return clock_ms(CLOCK_REALTIME); }
int64_t os_monotonic_ms(void) { return clock_ms(CLOCK_MONOTONIC); }

void os_sleep_ms(int ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}

bool os_random(void *out, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    bool ok = f && fread(out, 1, n, f) == n;
    if (f) fclose(f);
    return ok;
}

/* ---- folders ---- */

struct Folder {
    int fd;
};
struct OsFile {
    int fd;
};

Folder *os_open_folder(const char *path, const char **error) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return *error = strerror(errno), NULL;
    Folder *f = xmalloc(sizeof *f);
    f->fd = fd;
    return f;
}

void os_close_folder(Folder *f) {
    if (!f) return;
    close(f->fd);
    free(f);
}

/* Open one component at a time, following no symbolic link. */
static int open_beneath(int root, const char *path, int flags, mode_t mode) {
    int dir = dup(root);
    const char *p = path;
    while (dir >= 0) {
        size_t n = strcspn(p, "/");
        char name[256];
        if (n >= sizeof name) {
            close(dir);
            errno = ENAMETOOLONG;
            return -1;
        }
        memcpy(name, p, n);
        name[n] = 0;
        bool last = p[n] == 0;
        int f = last ? flags | O_NOFOLLOW | O_CLOEXEC : O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
        int next = openat(dir, name, f, mode);
        int saved = errno;
        if (next < 0 && saved != ELOOP) {
            /* Some systems call a link something else, such as "not a directory". */
            struct stat st;
            if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode)) saved = ELOOP;
        }
        close(dir);
        errno = saved;
        if (last || next < 0) return next;
        dir = next;
        p += n + 1;
    }
    return -1;
}

static const char *open_error(void) { return errno == ELOOP ? "symbolic links are not followed" : strerror(errno); }

const char *os_open_beneath(Folder *f, const char *path, OsFile **out, int64_t *size) {
    int fd = open_beneath(f->fd, path, O_RDONLY | O_NONBLOCK, 0);
    if (fd < 0) return open_error();
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return "not a regular file";
    }
    *size = st.st_size;
    *out = xmalloc(sizeof **out);
    (*out)->fd = fd;
    return NULL;
}

int64_t os_read_file(OsFile *f, char *out, size_t n) {
    ssize_t k;
    do k = read(f->fd, out, n);
    while (k < 0 && errno == EINTR);
    return k;
}

void os_close_file(OsFile *f) {
    close(f->fd);
    free(f);
}

const char *os_read_beneath(Folder *f, const char *path, size_t max, Buf *out) {
    OsFile *file;
    int64_t size, k;
    const char *err = os_open_beneath(f, path, &file, &size);
    if (err) return err;
    char tmp[65536];
    while ((k = os_read_file(file, tmp, sizeof tmp)) > 0 && out->len <= max) buf_putn(out, tmp, (size_t)k);
    if (k < 0) err = strerror(errno);
    os_close_file(file);
    return err;
}

const char *os_write_beneath(Folder *f, const char *path, const char *data, size_t n, bool append) {
    int fd = open_beneath(f->fd, path, O_WRONLY | O_CREAT | O_NONBLOCK | (append ? O_APPEND : 0), 0644);
    if (fd < 0) return open_error();
    struct stat st;
    const char *err = NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) err = "not a regular file";
    else if (!append && ftruncate(fd, 0) != 0) err = strerror(errno);
    for (size_t off = 0; !err && off < n;) {
        ssize_t k = write(fd, data + off, n - off);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) err = strerror(errno);
        else off += (size_t)k;
    }
    if (close(fd) != 0 && !err) err = strerror(errno);
    return err;
}

const char *os_remove_beneath(Folder *f, const char *path) {
    const char *slash = strrchr(path, '/');
    int dir = slash ? open_beneath(f->fd, arena_strn(path, (size_t)(slash - path)), O_RDONLY | O_DIRECTORY, 0) : dup(f->fd);
    if (dir < 0) return open_error();
    const char *err = unlinkat(dir, slash ? slash + 1 : path, 0) ? strerror(errno) : NULL;
    close(dir);
    return err;
}

const char *os_list_beneath(Folder *f, const char *path, Names *out) {
    int fd = strcmp(path, ".") == 0 ? openat(f->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                                    : open_beneath(f->fd, path, O_RDONLY | O_DIRECTORY, 0);
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    if (!dir) {
        const char *err = open_error();
        if (fd >= 0) close(fd);
        return err;
    }
    for (struct dirent *d; (d = readdir(dir));)
        if (strcmp(d->d_name, ".") != 0 && strcmp(d->d_name, "..") != 0) vec_push(*out, arena_strn(d->d_name, strlen(d->d_name)));
    closedir(dir);
    return NULL;
}

/* ---- processes ---- */

const char *const os_basic_env[] = {"PATH", "HOME", "LANG", "TMPDIR"};
const int os_basic_env_count = 4;

#if defined(__APPLE__) && TARGET_OS_IPHONE

/* Apps on iOS cannot start other programs. */
const char *os_run(const OsCommand *c, OsResult *r) { return (void)c, (void)r, "this system cannot run programs"; }
int os_run_attached(char *const *argv) { return (void)argv, -1; }

#else

static void close_all(int fds[4][2]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++)
            if (fds[i][j] >= 0) close(fds[i][j]), fds[i][j] = -1;
}

const char *os_run(const OsCommand *c, OsResult *r) {
    int fds[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}}; /* stdin, stdout, stderr, exec status */
    for (int i = 0; i < 4; i++)
        if (pipe(fds[i]) != 0) {
            const char *e = strerror(errno);
            close_all(fds);
            return e;
        }
    fcntl(fds[3][1], F_SETFD, FD_CLOEXEC);
    /* Writing to a child that has gone must be an error, not a signal. The mask
     * is this thread's own, so parallel tasks do not disturb each other. */
    sigset_t pipe_set, old_mask;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, &old_mask);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        dup2(fds[0][0], 0);
        dup2(fds[1][1], 1);
        dup2(fds[2][1], 2);
        /* Keep only the standard streams and the status pipe, which exec closes. */
        for (int fd = 3; fd < 1024; fd++)
            if (fd != fds[3][1]) close(fd);
        pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
        if (c->env) environ = (char **)c->env;
        execvp(c->argv[0], c->argv);
        int e = errno;
        ssize_t ignored = write(fds[3][1], &e, sizeof e);
        (void)ignored;
        _exit(127);
    }
    if (pid < 0) {
        const char *e = strerror(errno);
        pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
        close_all(fds);
        return e;
    }
    setpgid(pid, pid);
    close(fds[0][0]), close(fds[1][1]), close(fds[2][1]), close(fds[3][1]);
    fds[0][0] = fds[1][1] = fds[2][1] = fds[3][1] = -1;
    int exec_error = 0;
    ssize_t got;
    while ((got = read(fds[3][0], &exec_error, sizeof exec_error)) < 0 && errno == EINTR) {}
    if (got <= 0) exec_error = 0;
    fcntl(fds[0][1], F_SETFL, O_NONBLOCK);
#ifdef __APPLE__
#ifndef F_SETNOSIGPIPE
#define F_SETNOSIGPIPE 73
#endif
    /* There the signal goes to the whole process, and another thread would take it. */
    fcntl(fds[0][1], F_SETNOSIGPIPE, 1);
#endif
    Buf *out[2] = {&r->out, &r->err};
    size_t sent = 0;
    int64_t deadline = os_monotonic_ms() + (c->timeout_ms > 86400000 ? 86400000 : c->timeout_ms);
    const char *err = exec_error ? strerror(exec_error) : NULL;
    while (!err && (fds[1][0] >= 0 || fds[2][0] >= 0)) {
        if (fds[0][1] >= 0 && sent == c->input_len) close(fds[0][1]), fds[0][1] = -1;
        struct pollfd p[3] = {{fds[1][0], POLLIN, 0}, {fds[2][0], POLLIN, 0}, {fds[0][1], POLLOUT, 0}};
        int64_t left = deadline - os_monotonic_ms();
        if (c->cancelled && c->cancelled(c->ctx)) {
            err = "cancelled";
            break;
        }
        int ready = left > 0 ? poll(p, 3, left < 50 ? (int)left : 50) : 0;
        if ((ready < 0 && errno == EINTR) || (ready == 0 && left > 0)) continue;
        if (ready <= 0) {
            err = "timed out";
            break;
        }
        for (int i = 0; i < 2; i++) {
            if (!p[i].revents) continue;
            char tmp[65536];
            ssize_t k = read(p[i].fd, tmp, sizeof tmp);
            if (k > 0) buf_putn(out[i], tmp, (size_t)k);
            else if (k == 0 || errno != EINTR) close(fds[i + 1][0]), fds[i + 1][0] = -1;
            if (out[i]->len > c->max_output) err = "the output is too large";
        }
        if (p[2].revents) {
            ssize_t k = write(fds[0][1], c->input + sent, c->input_len - sent);
            if (k > 0) sent += (size_t)k;
            else if (errno != EAGAIN && errno != EINTR) close(fds[0][1]), fds[0][1] = -1;
        }
    }
    if (err) kill(-pid, SIGKILL);
    close_all(fds);
    int status = 0;
    /* A child that closed its output may still be running. */
    while (waitpid(pid, &status, err ? 0 : WNOHANG) == 0) {
        if (os_monotonic_ms() >= deadline || (c->cancelled && c->cancelled(c->ctx))) {
            err = "timed out";
            kill(-pid, SIGKILL);
        } else {
            os_sleep_ms(2);
        }
    }
    sigset_t pending;
    int sig;
    if (sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) && !sigismember(&old_mask, SIGPIPE))
        sigwait(&pipe_set, &sig);
    pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
    r->status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return err;
}

int os_run_attached(char *const *argv) {
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

#endif

const char *os_self(void) {
    char path[PATH_MAX];
#ifdef __APPLE__
    uint32_t n = sizeof path;
    if (_NSGetExecutablePath(path, &n) != 0) return NULL;
    return arena_strn(path, strlen(path));
#else
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    return n > 0 ? arena_strn(path, (size_t)n) : NULL;
#endif
}

int os_read_input(char *out, int n) {
    ssize_t k;
    do k = read(0, out, (size_t)n);
    while (k < 0 && errno == EINTR);
    return (int)k;
}

/* ---- odds and ends ---- */

FILE *os_create_private(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    return fd < 0 ? NULL : fdopen(fd, "wb");
}

bool os_replace(const char *from, const char *to) {
    struct stat st;
    if (stat(to, &st) == 0) chmod(from, st.st_mode & 0777);
    return rename(from, to) == 0;
}

bool os_make_folder(const char *path) { return mkdir(path, 0777) == 0 || errno == EEXIST; }

char *os_temporary_folder(void) {
    const char *base = getenv("TMPDIR");
    char *dir = arena_printf("%s/factory-XXXXXX", base && *base ? base : "/tmp");
    return mkdtemp(dir);
}

void os_remove_file(const char *path) { unlink(path); }
void os_remove_folder(const char *path) { rmdir(path); }

bool os_inside_current(const char *path) {
    char root[PATH_MAX], real[PATH_MAX];
    if (!realpath(".", root) || !realpath(path, real)) return false;
    size_t n = strlen(root);
    return strncmp(real, root, n) == 0 && (real[n] == '/' || strcmp(root, "/") == 0);
}

bool os_append_line(const char *path, const char *line, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
    if (fd < 0) return false;
    bool ok = write(fd, line, n) == (ssize_t)n;
    return close(fd) == 0 && ok;
}

void *os_load_library(const char *const *names, int n) {
    void *lib = NULL;
    for (int i = 0; !lib && i < n; i++) lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    return lib;
}

void *os_symbol(void *library, const char *name) { return dlsym(library, name); }

#else
typedef int not_posix;
#endif
