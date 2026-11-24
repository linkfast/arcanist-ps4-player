// The app's log: each line to the system's debug output (shadPS4's log, klog on a console) and to
// /data/arcanist/log.txt (open-append-close per line, so it survives a crash).
#pragma once
void app_log_init(void);
void app_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
