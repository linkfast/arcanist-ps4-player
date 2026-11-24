// One piece of blocking work (HTTP) at a time, on a thread of its own, so the screen keeps moving. The work writes its
// results into its own context and the drawing loop reads them once job_done() says so.
#ifndef JOB_H
#define JOB_H

typedef void (*job_fn)(void *ctx);

// Starts `fn(ctx)`. False when a job is still running.
int job_start(job_fn fn, void *ctx);
// True while the last job runs.
int job_busy(void);

#endif
