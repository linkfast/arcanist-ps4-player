// The app's log: the system's debug output (shadPS4's log; klog on a console) and /data/arcanist/log.txt (rewritten at
// each start, each line appended and the file closed, so a crash keeps what came before).
#ifndef APP_LOG_H
#define APP_LOG_H

#define APP_DIR "/data/arcanist"

void app_log_open(void);
void app_log(const char *fmt, ...) __attribute__((format(__printf__, 1, 2)));
void app_log_close(void);
// Where the drawing loop is (a constant string), for the watchdog; app_frame_done once a frame.
extern volatile const char *app_stage;
void app_frame_done(void);
void app_watchdog_start(void);

// Leaving the app: every thread of its own ends before main returns. Long-lived threads count themselves in and out and end when app_quitting is set.
extern volatile int app_quitting;
void app_thread_enter(void);
void app_thread_leave(void);
// Sets app_quitting and waits up to `ms` for those threads to end; how many are still running.
int app_threads_end(int ms);
int app_printf(const char *fmt, ...) __attribute__((format(__printf__, 1, 2)));

#endif
