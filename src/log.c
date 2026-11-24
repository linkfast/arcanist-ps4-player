#include "log.h"

#include <orbis/libkernel.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>

#define LOG_DIR "/data/arcanist"
#define LOG_FILE LOG_DIR "/log.txt"

void app_log_init(void)
{
    mkdir(LOG_DIR, 0777);
    FILE *f = fopen(LOG_FILE, "w");
    if (f)
        fclose(f);
}

void app_log(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 2, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int)sizeof line - 2)
        n = sizeof line - 2;
    line[n] = '\n';
    line[n + 1] = 0;
    sceKernelDebugOutText(0, line);
    FILE *f = fopen(LOG_FILE, "a");
    if (f) {
        fputs(line, f);
        fclose(f);
    }
}
