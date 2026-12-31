/* Runs a command and writes what it used: seconds, CPU seconds, peak memory in
 * KiB and exit status. Usage: measure INPUT COMMAND [ARGUMENT...]
 *
 * This is a small program of its own because a process starts with the peak
 * memory of the one that starts it, so starting from Python would hide
 * everything below the size of Python. Output of the command is dropped.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double seconds(struct timeval t) { return (double)t.tv_sec + (double)t.tv_usec / 1e6; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    pid_t pid = fork();
    if (pid < 0) return 2;
    if (pid == 0) {
        int in = open(argv[1], O_RDONLY), out = open("/dev/null", O_WRONLY);
        if (in < 0 || out < 0 || dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(out, 2) < 0) _exit(126);
        execvp(argv[2], argv + 2);
        _exit(127);
    }
    int status;
    struct rusage u;
    if (wait4(pid, &status, 0, &u) != pid) return 2;
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%.6f %.6f %ld %d\n", (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9, seconds(u.ru_utime) + seconds(u.ru_stime), u.ru_maxrss,
           WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
    return 0;
}
