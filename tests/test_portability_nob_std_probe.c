/* SPDX-License-Identifier: MIT */
#include "proven_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#if defined(_WIN32) || defined(_WIN64)
int main(void) {
    PROVEN_TEST_SUITE("test_portability_nob_std_probe", "POSIX host only: the fixture is a /bin/sh wrapper compiler.", "");
    PROVEN_TEST_PASS("Skipped on Windows: the fixture needs a POSIX shell (B-035).");
    return 0;
}
#else
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char g_tmp_dir[PATH_MAX];

static void remove_tree_no_follow(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        (void)unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            char child[PATH_MAX];
            int n = snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            if (n > 0 && (size_t)n < sizeof child) {
                remove_tree_no_follow(child);
            }
        }
        closedir(d);
    }
    (void)rmdir(path);
}

static void cleanup_tmp_dir(void) {
    if (g_tmp_dir[0] != '\0') {
        remove_tree_no_follow(g_tmp_dir);
        g_tmp_dir[0] = '\0';
    }
}

static void write_text_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    PROVEN_TEST_ASSERT(f != NULL, "create temporary wrapper", "Check local write permissions before probing the build driver.");
    PROVEN_TEST_ASSERT(fputs(text, f) >= 0, "write temporary wrapper", "Check that the wrapper script body was written in full.");
    PROVEN_TEST_ASSERT(fclose(f) == 0, "close temporary wrapper", "Inspect the test host's temporary file handling.");
}

static char *read_all_text(const char *path) {
    FILE *f = fopen(path, "rb");
    PROVEN_TEST_ASSERT(f != NULL, "open wrapper probe log", "Check that the build driver reached the wrapper and wrote a probe log.");
    PROVEN_TEST_ASSERT(fseek(f, 0, SEEK_END) == 0, "seek probe log end", "Inspect the probe log path and file permissions.");
    long size = ftell(f);
    PROVEN_TEST_ASSERT(size >= 0, "size probe log", "Inspect the probe log path and file permissions.");
    PROVEN_TEST_ASSERT(fseek(f, 0, SEEK_SET) == 0, "rewind probe log", "Inspect the probe log path and file permissions.");
    char *buf = (char *)malloc((size_t)size + 1u);
    PROVEN_TEST_ASSERT(buf != NULL, "allocate probe log buffer", "Check the test host's memory availability.");
    size_t got = fread(buf, 1u, (size_t)size, f);
    PROVEN_TEST_ASSERT(got == (size_t)size, "read probe log", "Inspect the probe log path and file permissions.");
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static bool file_contains(const char *path, const char *needle) {
    char *text = read_all_text(path);
    bool found = strstr(text, needle) != NULL;
    free(text);
    return found;
}

static int run_nob_probe(const char *build_root, const char *wrapper_path) {
    pid_t pid = fork();
    PROVEN_TEST_ASSERT(pid >= 0, "fork build driver probe", "Check host process limits.");
    if (pid == 0) {
        char *const argv[] = {
            (char *)"./nob",
            (char *)"regression",
            (char *)"-jobs",
            (char *)"2",
            (char *)"-build-root",
            (char *)build_root,
            (char *)"-cc",
            (char *)wrapper_path,
            NULL
        };
        execv("./nob", argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            PROVEN_TEST_ASSERT(false, "wait for build driver probe", "Check waitpid error handling.");
        }
    }
    return status;
}

int main(void) {
    PROVEN_TEST_SUITE(
        "test_portability_nob_std_probe",
        "Verify the build driver probes -std=c23 first and falls back to -std=c2x when the compiler rejects the newer spelling, using isolated per-run temporary paths.",
        "If this fails, inspect nob.c standard-flag selection and keep the fallback explicit, bounded, and logged."
    );

    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || base_tmp[0] == '\0') base_tmp = "/tmp";
    int tn = snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s/proven_std_probe_XXXXXX", base_tmp);
    PROVEN_TEST_ASSERT(tn > 0 && (size_t)tn < sizeof g_tmp_dir, "format temp directory template", "Shorten TMPDIR.");
    PROVEN_TEST_ASSERT(mkdtemp(g_tmp_dir) != NULL, "create isolated temp directory", "Check write permissions in TMPDIR or /tmp.");
    (void)atexit(cleanup_tmp_dir);

    char wrapper_path[PATH_MAX];
    char log_path[PATH_MAX];
    char nested_build_root[PATH_MAX];
    int wn = snprintf(wrapper_path, sizeof wrapper_path, "%s/fakecc", g_tmp_dir);
    int ln = snprintf(log_path, sizeof log_path, "%s/probe.log", g_tmp_dir);
    int bn = snprintf(nested_build_root, sizeof nested_build_root, "%s/build-root", g_tmp_dir);
    PROVEN_TEST_ASSERT(wn > 0 && (size_t)wn < sizeof wrapper_path &&
                       ln > 0 && (size_t)ln < sizeof log_path &&
                       bn > 0 && (size_t)bn < sizeof nested_build_root,
                       "format isolated probe paths", "Shorten TMPDIR.");

    const char *wrapper_body =
        "#!/bin/sh\n"
        "set -eu\n"
        "log=${PROVEN_STD_PROBE_LOG:?}\n"
        "real_cc=${PROVEN_STD_PROBE_REAL_CC:-cc}\n"
        "for arg in \"$@\"; do\n"
        "  if [ \"$arg\" = \"-std=c23\" ]; then\n"
        "    printf '%s\\n' \"reject c23: $*\" >> \"$log\"\n"
        "    exit 1\n"
        "  fi\n"
        "done\n"
        "for arg in \"$@\"; do\n"
        "  if [ \"$arg\" = \"-std=c2x\" ]; then\n"
        "    printf '%s\\n' \"accept c2x: $*\" >> \"$log\"\n"
        "    exec \"$real_cc\" \"$@\"\n"
        "  fi\n"
        "done\n"
        "printf '%s\\n' \"missing standard flag: $*\" >> \"$log\"\n"
        "exec \"$real_cc\" \"$@\"\n";

    write_text_file(wrapper_path, wrapper_body);
    PROVEN_TEST_ASSERT(chmod(wrapper_path, 0755) == 0, "mark wrapper executable", "Check the test host's chmod support.");

    PROVEN_TEST_ASSERT(setenv("PROVEN_STD_PROBE_LOG", log_path, 1) == 0, "set probe log env", "");
    PROVEN_TEST_ASSERT(setenv("PROVEN_STD_PROBE_REAL_CC", "cc", 1) == 0, "set real compiler env", "");

    int rc = run_nob_probe(nested_build_root, wrapper_path);
    PROVEN_TEST_ASSERT(WIFEXITED(rc), "build driver exits normally", "Inspect the wrapper log and build-driver output for a compiler invocation failure.");
    PROVEN_TEST_ASSERT(WEXITSTATUS(rc) == 0, "build driver completes with the fallback compiler standard", "Inspect nob.c standard-flag selection and ensure -std=c2x is selected after -std=c23 fails.");

    PROVEN_TEST_ASSERT(file_contains(log_path, "reject c23"), "wrapper saw the initial -std=c23 probe", "If this is missing, the build driver may not be probing c23 first.");
    PROVEN_TEST_ASSERT(file_contains(log_path, "accept c2x"), "wrapper saw the fallback -std=c2x probe", "If this is missing, the build driver may not be falling back to c2x.");

    cleanup_tmp_dir();

    PROVEN_TEST_PASS("Build driver standard-flag probe and fallback behavior passed.");
    return 0;
}
#endif
