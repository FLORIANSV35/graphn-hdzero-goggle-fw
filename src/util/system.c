#include "system.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log/log.h"
#include "util/filesystem.h"

// aww / awr go through the one address latch of /sys/class/sunxi_dump, which the module bay
// (src/module/module.c) reads registers from too: one lock for all.
static int sunxi_dump_lock(const char *command) {
    if (strncmp(command, "aww ", 4) != 0 && strncmp(command, "awr ", 4) != 0)
        return -1;
    int fd = open("/tmp/.sunxi_dump.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0 && flock(fd, LOCK_EX) != 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}

int system_exec(const char *command) {
    LOGI("System Execute: %s", command);
#ifdef EMULATOR_BUILD
    // The emulator stands in for the goggle hardware, not the host OS. These
    // commands are device operations (display driver `dispw`, register pokes
    // `aww`, wifi bring-up + root-password scripts, writes under /etc). Running
    // them on a dev machine ranges from useless to destructive (the passwd
    // script tried to change the host user's password), so we log and report
    // success without touching the host. Real file I/O goes through fopen/minIni,
    // not this path, so nothing the emulator legitimately needs is lost.
    LOGI("  [emulator] not executed (host-safe no-op)");
    return 0;
#else
    const int lock_fd = sunxi_dump_lock(command);
    const int ret = system(command);
    if (lock_fd >= 0)
        close(lock_fd);
    return ret;
#endif
}

int system_script(const char *command) {
    LOGI("System Script: %s", command);
#ifdef EMULATOR_BUILD
    LOGI("  [emulator] not executed (host-safe no-op)");
    return 0;
#else

    // basename may edit argument
    const char *script = fs_basename(command);

    // Modify command to log std out and error to a temporary file
    char buffer[256];
    snprintf(buffer,
             sizeof(buffer), "%s > /tmp/%s.log 2>&1",
             command,
             script);
    int retval = system(buffer);

    // Read contents of temporary file and use logging framework
    snprintf(buffer, sizeof(buffer), "/tmp/%s.log", script);
    FILE *fp = fopen(buffer, "r");
    if (fp) {
        char *line = NULL;
        size_t len = 0;
        ssize_t read = 0;
        while ((read = getline(&line, &len, fp)) != -1) {
            line[strcspn(line, "\r\n")] = 0;
            LOGD("%s", line);
        }
        if (line) {
            free(line);
        }
        fclose(fp);
    }

    return retval;
#endif
}
