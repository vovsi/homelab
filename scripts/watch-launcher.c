/*
 * Native launcher for the volume watcher, built by install-automations.sh
 * into "Immich Volume Watch.app".
 *
 * Why it exists: macOS TCC denies /bin/bash started directly by launchd any
 * access to removable volumes ("Operation not permitted"). A process spawned
 * by an app bundle is attributed to that bundle, so the permission is granted
 * to the .app once and inherited by the watcher script.
 *
 * It must spawn a child (not exec): after exec the process identity becomes
 * bash again. Paths come from argv so the binary stays identical between
 * reinstalls and keeps the TCC grant (ad-hoc signature = cdhash).
 *
 * Usage: watch-launcher <program> [args...]
 */
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>

extern char **environ;

int main(int argc, char *argv[])
{
    pid_t pid;
    int status;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <program> [args...]\n", argv[0]);
        return 64;
    }
    if (posix_spawn(&pid, argv[1], NULL, NULL, &argv[1], environ) != 0) {
        perror("posix_spawn");
        return 127;
    }
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return 1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
