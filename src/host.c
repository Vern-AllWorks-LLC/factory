/* Factory: capabilities, effects, and the effect journal.
 *
 * Every effect passes through host_effect. Recording appends the declared
 * operation, its arguments and its result as one JSON line. Replaying runs the
 * program again from the start and answers each operation from the journal
 * without touching the outside world.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "host.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "json.h"

#define MAX_IO ((size_t)64 << 20)

extern char **environ;

void host_init(Host *h) {
    memset(h, 0, sizeof *h);
    h->read_fd = h->write_fd = -1;
    h->granted[CAP_CONSOLE] = true;
}

void host_free(Host *h) {
    if (h->read_fd >= 0) close(h->read_fd);
    if (h->write_fd >= 0) close(h->write_fd);
    if (h->journal) fclose(h->journal);
    free(h->env_names.v);
    free(h->programs.v);
    buf_free(&h->out);
    buf_free(&h->err);
    buf_free(&h->recorded);
}

uint64_t next_random(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

/* The outcome of an effect: a value, or a fault that ends the run. */
typedef struct {
    Value v;
    const char *kind, *message;
} Effect;

static Effect done(Value v) { return (Effect){v, NULL, NULL}; }
static Effect fault(const char *kind, const char *msg) { return (Effect){v_unit(), kind, msg}; }
static Effect failure(Interp *in, const char *what, const char *path) {
    return done(v_err(in, arena_printf("%s: %s", path, what)));
}

/* ---- files ---- */

/* Open rel beneath root, one component at a time, without following symbolic
 * links, so that no path can name anything outside the granted folder. */
static int open_beneath(int root, const char *rel, int flags, mode_t mode) {
    int dir = dup(root);
    const char *p = rel;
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
        close(dir);
        errno = saved;
        if (last || next < 0) return next;
        dir = next;
        p += n + 1;
    }
    return -1;
}

/* Join the capability's folder and the path; NULL if the path tries to leave. */
static const char *beneath(Obj *cap, Obj *path, bool allow_dot) {
    if (memchr(path->u.s, 0, (size_t)path->n)) return NULL;
    if (allow_dot && strcmp(path->u.s, ".") == 0) return cap->n ? cap->u.s : ".";
    for (const char *p = path->u.s;;) {
        size_t n = strcspn(p, "/");
        if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) return NULL;
        if (!p[n]) break;
        p += n + 1;
    }
    return cap->n ? arena_printf("%s/%s", cap->u.s, path->u.s) : path->u.s;
}

static const char *open_error(void) {
    return errno == ELOOP ? "symbolic links are not followed" : strerror(errno);
}

static Effect file_read(Interp *in, int root, const char *rel) {
    int fd = open_beneath(root, rel, O_RDONLY | O_NONBLOCK, 0);
    if (fd < 0) return failure(in, open_error(), rel);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return failure(in, "not a regular file", rel);
    }
    Buf b = {0};
    char tmp[65536];
    ssize_t k;
    while (((k = read(fd, tmp, sizeof tmp)) > 0 || (k < 0 && errno == EINTR)) && b.len <= MAX_IO)
        if (k > 0) buf_putn(&b, tmp, (size_t)k);
    int err = k < 0 ? errno : 0;
    close(fd);
    Effect r;
    if (err) r = failure(in, strerror(err), rel);
    else if (b.len > MAX_IO) r = failure(in, "the file is larger than 64 MB", rel);
    else if (utf8_count(buf_str(&b), b.len) < 0) r = failure(in, "the file is not valid UTF-8", rel);
    else r = done(v_ok(in, new_text(in, buf_str(&b), b.len)));
    buf_free(&b);
    return r;
}

static int by_name(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static Effect file_list(Interp *in, int root, const char *rel) {
    int fd = strcmp(rel, ".") == 0 ? openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                                   : open_beneath(root, rel, O_RDONLY | O_DIRECTORY, 0);
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    if (!dir) {
        Effect r = failure(in, open_error(), rel);
        if (fd >= 0) close(fd);
        return r;
    }
    VEC(const char *) names = {0};
    bool bad = false;
    for (struct dirent *d; (d = readdir(dir));) {
        if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0) continue;
        size_t n = strlen(d->d_name);
        bad |= utf8_count(d->d_name, n) < 0;
        vec_push(names, arena_strn(d->d_name, n));
    }
    closedir(dir);
    if (names.n > 1) qsort(names.v, (size_t)names.n, sizeof *names.v, by_name);
    Effect r;
    if (bad) {
        r = failure(in, "a name in the folder is not valid UTF-8", rel);
    } else {
        Value l = new_list(in, 0);
        for (int i = 0; i < names.n; i++)
            list_push(in, l.u.o, new_text(in, names.v[i], strlen(names.v[i])));
        r = done(v_ok(in, l));
    }
    free(names.v);
    return r;
}

static Effect file_write(Interp *in, int root, const char *rel, Obj *content) {
    int fd = open_beneath(root, rel, O_WRONLY | O_CREAT | O_NONBLOCK, 0644);
    if (fd < 0) return failure(in, open_error(), rel);
    struct stat st;
    const char *err = NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) err = "not a regular file";
    else if (ftruncate(fd, 0) != 0) err = strerror(errno);
    for (int64_t off = 0; !err && off < content->n;) {
        ssize_t k = write(fd, content->u.s + off, (size_t)(content->n - off));
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) err = strerror(errno);
        else off += k;
    }
    if (close(fd) != 0 && !err) err = strerror(errno);
    return err ? failure(in, err, rel) : done(v_ok(in, v_unit()));
}

static Effect file_remove(Interp *in, int root, const char *rel) {
    const char *slash = strrchr(rel, '/');
    int dir = slash ? open_beneath(root, arena_strn(rel, (size_t)(slash - rel)), O_RDONLY | O_DIRECTORY, 0)
                    : dup(root);
    if (dir < 0) return failure(in, open_error(), rel);
    int bad = unlinkat(dir, slash ? slash + 1 : rel, 0);
    const char *err = bad ? strerror(errno) : NULL;
    close(dir);
    return err ? failure(in, err, rel) : done(v_ok(in, v_unit()));
}

/* ---- processes ---- */

static int64_t monotonic_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The child sees PATH, HOME, LANG and granted variables only. */
static char **child_env(Host *h) {
    static const char *const base[] = {"PATH", "HOME", "LANG"};
    VEC(char *) env = {0};
    for (int i = 0; i < 3 + h->env_names.n; i++) {
        const char *name = i < 3 ? base[i] : h->env_names.v[i - 3], *val = getenv(name);
        if (val) vec_push(env, arena_printf("%s=%s", name, val));
    }
    vec_push(env, NULL);
    return env.v;
}

static void close_all(int fds[4][2]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++)
            if (fds[i][j] >= 0) close(fds[i][j]), fds[i][j] = -1;
}

static Effect process_run(Interp *in, Host *h, Obj *cmd, Obj *input, int64_t timeout) {
    if (cmd->n == 0) return fault("invalid_argument", "process.run needs a command that is not empty");
    if (timeout <= 0) return fault("invalid_argument", "process.run needs a timeout above zero");
    char **argv = arena(((size_t)cmd->n + 1) * sizeof *argv);
    for (int64_t i = 0; i < cmd->n; i++) {
        Obj *t = cmd->u.v[i].u.o;
        if (memchr(t->u.s, 0, (size_t)t->n))
            return fault("invalid_argument", "a command argument contains U+0000");
        argv[i] = t->u.s;
    }
    bool allowed = false;
    for (int i = 0; i < h->programs.n; i++) allowed |= strcmp(h->programs.v[i], argv[0]) == 0;
    if (!allowed)
        return fault("permission_denied", arena_printf("program `%s` was not granted; allow it with --allow-run=%s",
                                                       argv[0], argv[0]));
    fflush(stdout);
    int fds[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}}; /* stdin, stdout, stderr, exec status */
    for (int i = 0; i < 4; i++)
        if (pipe(fds[i]) != 0) {
            Effect r = failure(in, strerror(errno), argv[0]);
            close_all(fds);
            return r;
        }
    fcntl(fds[3][1], F_SETFD, FD_CLOEXEC);
    char **env = child_env(h);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        dup2(fds[0][0], 0);
        dup2(fds[1][1], 1);
        dup2(fds[2][1], 2);
        /* Keep only the standard streams and the status pipe, which exec closes. */
        for (int fd = 3; fd < 1024; fd++)
            if (fd != fds[3][1]) close(fd);
        signal(SIGPIPE, SIG_DFL);
        environ = env;
        execvp(argv[0], argv);
        int e = errno;
        ssize_t ignored = write(fds[3][1], &e, sizeof e);
        (void)ignored;
        _exit(127);
    }
    free(env);
    if (pid < 0) {
        Effect r = failure(in, strerror(errno), argv[0]);
        close_all(fds);
        return r;
    }
    setpgid(pid, pid);
    close(fds[0][0]), close(fds[1][1]), close(fds[2][1]), close(fds[3][1]);
    fds[0][0] = fds[1][1] = fds[2][1] = fds[3][1] = -1;
    int exec_error = 0;
    ssize_t got;
    while ((got = read(fds[3][0], &exec_error, sizeof exec_error)) < 0 && errno == EINTR) {}
    if (got <= 0) exec_error = 0;

    struct sigaction ignore = {.sa_handler = SIG_IGN}, old;
    sigaction(SIGPIPE, &ignore, &old);
    fcntl(fds[0][1], F_SETFL, O_NONBLOCK);
    Buf out[2] = {{0}, {0}};
    int64_t sent = 0, deadline = monotonic_ms() + (timeout > 86400000 ? 86400000 : timeout);
    const char *err = exec_error ? strerror(exec_error) : NULL;
    while (!err && (fds[1][0] >= 0 || fds[2][0] >= 0)) {
        if (fds[0][1] >= 0 && sent == input->n) close(fds[0][1]), fds[0][1] = -1;
        struct pollfd p[3] = {{fds[1][0], POLLIN, 0}, {fds[2][0], POLLIN, 0}, {fds[0][1], POLLOUT, 0}};
        int64_t left = deadline - monotonic_ms();
        int ready = left > 0 ? poll(p, 3, (int)left) : 0;
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            err = "timed out";
            break;
        }
        for (int i = 0; i < 2; i++) {
            if (!p[i].revents) continue;
            char tmp[65536];
            ssize_t k = read(p[i].fd, tmp, sizeof tmp);
            if (k > 0) buf_putn(&out[i], tmp, (size_t)k);
            else if (k == 0 || errno != EINTR) close(fds[i + 1][0]), fds[i + 1][0] = -1;
            if (out[i].len > MAX_IO) err = "the output is larger than 64 MB";
        }
        if (p[2].revents) {
            ssize_t k = write(fds[0][1], input->u.s + sent, (size_t)(input->n - sent));
            if (k > 0) sent += k;
            else if (errno != EAGAIN && errno != EINTR) close(fds[0][1]), fds[0][1] = -1;
        }
    }
    if (err) kill(-pid, SIGKILL);
    close_all(fds);
    int status = 0;
    /* A child that closed its output may still be running. */
    while (waitpid(pid, &status, err ? 0 : WNOHANG) == 0) {
        if (monotonic_ms() >= deadline) {
            err = "timed out";
            kill(-pid, SIGKILL);
        } else {
            nanosleep(&(struct timespec){0, 2000000}, NULL);
        }
    }
    sigaction(SIGPIPE, &old, NULL);
    if (!err)
        for (int i = 0; i < 2; i++)
            if (utf8_count(buf_str(&out[i]), out[i].len) < 0) err = "the output is not valid UTF-8";
    Effect r;
    if (err) {
        r = failure(in, err, argv[0]);
    } else {
        Value v = new_agg(in, 0, 3);
        v.u.o->u.v[0] = v_int(WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
        for (int i = 0; i < 2; i++) {
            Value t = new_text(in, buf_str(&out[i]), out[i].len);
            v.u.o->u.v[i + 1] = t;
        }
        r = done(v_ok(in, v));
    }
    buf_free(&out[0]);
    buf_free(&out[1]);
    return r;
}

/* ---- the remaining effects ---- */

static Effect print_line(Host *h, bool err, Obj *t) {
    if (h->capture) {
        Buf *b = err ? &h->err : &h->out;
        if (b->len + (size_t)t->n > MAX_IO) return fault("output_limit", "the console output is larger than 64 MB");
        buf_putn(b, t->u.s, (size_t)t->n);
        buf_putc(b, '\n');
    } else {
        FILE *f = err ? stderr : stdout;
        fwrite(t->u.s, 1, (size_t)t->n, f);
        fputc('\n', f);
    }
    return done(v_unit());
}

static Effect read_line(Interp *in) {
    Buf b = {0};
    int c;
    fflush(stdout);
    while ((c = getchar()) != EOF && c != '\n' && b.len <= MAX_IO) buf_putc(&b, (char)c);
    if (c == EOF && b.len == 0) return done(v_tag(0));
    if (b.len && b.p[b.len - 1] == '\r') b.p[--b.len] = 0;
    Effect r;
    if (b.len > MAX_IO) r = fault("invalid_input", "a line of standard input is larger than 64 MB");
    else if (utf8_count(buf_str(&b), b.len) < 0) r = fault("invalid_input", "standard input is not valid UTF-8");
    else r = done(v_some(in, new_text(in, buf_str(&b), b.len)));
    buf_free(&b);
    return r;
}

static Effect random_int(Host *h, int64_t from, int64_t to) {
    if (from >= to) return fault("invalid_argument", "random.int needs from < to");
    if (!h->seeded) {
        FILE *f = fopen("/dev/urandom", "rb");
        bool ok = f && fread(&h->seed, sizeof h->seed, 1, f) == 1;
        if (f) fclose(f);
        if (!ok) return fault("invalid_input", "no source of randomness");
        h->seeded = true;
    }
    uint64_t span = (uint64_t)to - (uint64_t)from, r;
    uint64_t limit = UINT64_MAX - UINT64_MAX % span;
    do r = next_random(&h->seed);
    while (r >= limit);
    return done(v_int((int64_t)((uint64_t)from + r % span)));
}

static Effect perform(Interp *in, Host *h, const Builtin *b, Value *a) {
    int cap = b->params[0]->cap;
    if (!h->granted[cap])
        return fault("permission_denied", arena_printf("%s was not granted", cap_names[cap]));
    const char *rel = NULL;
    int root = cap == CAP_FILE_READ ? h->read_fd : h->write_fd;
    if (cap == CAP_FILE_READ || cap == CAP_FILE_WRITE) {
        rel = beneath(a[0].u.o, a[1].u.o, b->id == B_FILE_LIST);
        if (!rel)
            return fault("permission_denied",
                         "a path must be relative to the granted folder, without `.` or `..` parts");
    }
    switch (b->id) {
    case B_CONSOLE_PRINT: return print_line(h, false, a[1].u.o);
    case B_CONSOLE_ERROR: return print_line(h, true, a[1].u.o);
    case B_CONSOLE_READ_LINE: return read_line(in);
    case B_FILE_READ: return file_read(in, root, rel);
    case B_FILE_LIST: return file_list(in, root, rel);
    case B_FILE_WRITE: return file_write(in, root, rel, a[2].u.o);
    case B_FILE_REMOVE: return file_remove(in, root, rel);
    case B_ENV_GET: {
        const char *name = a[1].u.o->u.s;
        bool allowed = false;
        for (int i = 0; i < h->env_names.n; i++) allowed |= strcmp(h->env_names.v[i], name) == 0;
        if (!allowed)
            return fault("permission_denied",
                         arena_printf("variable `%s` was not granted; allow it with --allow-env=%s", name, name));
        const char *val = getenv(name);
        if (!val) return done(v_tag(0));
        if (utf8_count(val, strlen(val)) < 0) return fault("invalid_input", "the variable is not valid UTF-8");
        return done(v_some(in, new_text(in, val, strlen(val))));
    }
    case B_CLOCK_NOW_MS: {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        return done(v_int((int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000));
    }
    case B_CLOCK_SLEEP_MS: {
        int64_t ms = a[1].u.i;
        if (ms < 0) return fault("invalid_argument", "clock.sleep_ms needs a duration that is not negative");
        fflush(stdout);
        struct timespec t = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
        while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
        return done(v_unit());
    }
    case B_RANDOM_INT: return random_int(h, a[1].u.i, a[2].u.i);
    case B_PROCESS_RUN: return process_run(in, h, a[1].u.o, a[2].u.o, a[3].u.i);
    default: return fault("internal", "unknown effect");
    }
}

/* ---- journal ---- */

bool journal_line(Host *h, const char **line, size_t *n) {
    if (h->pos >= h->recorded.len) return false;
    const char *p = h->recorded.p + h->pos, *end = memchr(p, '\n', h->recorded.len - h->pos);
    *line = p;
    *n = end ? (size_t)(end - p) : h->recorded.len - h->pos;
    h->pos += *n + 1;
    return true;
}

static void encode_args(Interp *in, Buf *b, Expr *e, Value *a) {
    buf_putc(b, '[');
    for (int i = 0; i < e->nargs; i++) {
        if (i) buf_putc(b, ',');
        /* A capability is identified by the folder it was narrowed to. */
        if (a[i].k == V_OBJ && a[i].u.o->kind == O_CAP) json_cstr(b, a[i].u.o->u.s);
        else json_encode(in, b, a[i], e->args[i]->type);
    }
    buf_putc(b, ']');
}

static Effect replay(Interp *in, Host *h, Expr *e, Value *a, const char *op, Buf *args) {
    const char *line, *v;
    size_t n, vn;
#define DIVERGED(...) return fault("replay_diverged", arena_printf(__VA_ARGS__))
    unsigned long long seq = (unsigned long long)h->seq;
    if (!journal_line(h, &line, &n) || !json_member(line, n, "op", &v, &vn))
        DIVERGED("effect %llu is %s, but the journal has no more effects", seq, op);
    if (vn != strlen(op) + 2 || memcmp(v + 1, op, vn - 2) != 0)
        DIVERGED("effect %llu is %s, but the journal has %.*s", seq, op, (int)vn, v);
    if (!json_member(line, n, "arguments", &v, &vn) || vn != args->len || memcmp(v, args->p, vn) != 0)
        DIVERGED("effect %llu calls %s with other arguments: %.200s, but the journal has %.*s", seq, op,
                 buf_str(args), (int)(vn > 200 ? 200 : vn), v);
    if (json_member(line, n, "fault", &v, &vn)) {
        const char *k, *m;
        size_t kn, mn;
        if (!json_member(v, vn, "kind", &k, &kn) || !json_member(v, vn, "message", &m, &mn) || kn < 2)
            DIVERGED("effect %llu is damaged in the journal", seq);
        Value msg = v_unit();
        Buf err = {0};
        bool ok = json_decode(in, m, mn, type_make(TY_TEXT, NULL, NULL, NULL, 0, NULL), &msg, &err);
        buf_free(&err);
        return fault(intern(k + 1, kn - 2), ok ? arena_printf("%s", msg.u.o->u.s) : "damaged");
    }
    Value r = v_unit();
    Buf err = {0};
    bool ok = json_member(line, n, "result", &v, &vn) && json_decode(in, v, vn, e->builtin->result, &r, &err);
    const char *why = arena_printf("%s", err.len ? err.p : "no result");
    buf_free(&err);
    if (!ok) DIVERGED("the result of effect %llu is damaged in the journal: %s", seq, why);
#undef DIVERGED
    if (e->builtin->id == B_CONSOLE_PRINT) print_line(h, false, a[1].u.o);
    if (e->builtin->id == B_CONSOLE_ERROR) print_line(h, true, a[1].u.o);
    return done(r);
}

Value host_effect(Interp *in, Expr *e, Value *a) {
    Host *h = in->host;
    const Builtin *b = e->builtin;
    if (!h) raise_fault(in, "internal", NULL, 0, 0, "effects are not available here");
    h->seq++;
    if (!h->journal && !h->replaying) {
        Effect r = perform(in, h, b, a);
        if (r.kind) raise_fault(in, r.kind, NULL, 0, 0, "%s", r.message);
        return r.v;
    }
    char op[64];
    snprintf(op, sizeof op, "%s.%s", b->ns, b->name);
    Buf args = {0};
    encode_args(in, &args, e, a);
    Effect r;
    if (h->replaying) {
        r = replay(in, h, e, a, op, &args);
    } else {
        r = perform(in, h, b, a);
        Buf line = {0};
        buf_printf(&line, "{\"seq\":%llu,\"op\":\"%s\",\"arguments\":%s,", (unsigned long long)h->seq, op,
                   buf_str(&args));
        if (r.kind) {
            buf_printf(&line, "\"fault\":{\"kind\":\"%s\",\"message\":", r.kind);
            json_cstr(&line, r.message);
            buf_putc(&line, '}');
        } else {
            buf_puts(&line, "\"result\":");
            json_encode(in, &line, r.v, b->result);
        }
        buf_puts(&line, "}\n");
        bool ok = fwrite(line.p, 1, line.len, h->journal) == line.len && fflush(h->journal) == 0;
        buf_free(&line);
        if (!ok) r = fault("journal_failed", "the journal could not be written");
    }
    buf_free(&args);
    if (r.kind) raise_fault(in, r.kind, NULL, 0, 0, "%s", r.message);
    return r.v;
}
