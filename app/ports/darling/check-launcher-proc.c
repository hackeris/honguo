#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int report(const char *operation, const char *path, int error)
{
    if (error) {
        printf("%s %s errno=%d (%s)\n", operation, path, error, strerror(error));
    } else {
        printf("%s %s ok\n", operation, path);
    }
    return error != 0;
}

static int check_stat(const char *path)
{
    struct stat value;
    int rc = stat(path, &value);
    return report("stat", path, rc == 0 ? 0 : errno);
}

static int read_proc_entries(DIR *directory, const char *view)
{
    do {
        errno = 0;
    } while (readdir(directory));
    int failed = report("readdir", view, errno);
    closedir(directory);
    return failed;
}

static int check_duplicated_proc_directory(void)
{
    int proc = open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (report("open", "/proc", proc < 0 ? errno : 0)) {
        return 1;
    }
    int scan = dup(proc);
    int failed = report("dup", "/proc", scan < 0 ? errno : 0);
    close(proc);
    if (failed) {
        return 1;
    }

    DIR *directory = fdopendir(scan);
    if (report("fdopendir", "/proc", directory ? 0 : errno)) {
        close(scan);
        return 1;
    }
    return read_proc_entries(directory, "/proc (dup)");
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <darlingserver>\n", argv[0]);
        return 2;
    }
    int failed = check_stat(argv[1]);
    failed |= check_stat("/proc/self/ns/user");
    failed |= check_stat("/proc/self/ns/mnt");
    failed |= check_duplicated_proc_directory();
    DIR *directory = opendir("/proc");
    if (directory) {
        failed |= read_proc_entries(directory, "/proc (direct)");
    } else {
        failed |= report("opendir", "/proc", errno);
    }
    return failed;
}
