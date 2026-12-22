/* Turns recording off and on in the running MediaMTX, through its Control API. */

#ifndef RECORDER_H
#define RECORDER_H

#include <sys/types.h>

_Static_assert(sizeof(off_t) == 8, "build every file with -D_FILE_OFFSET_BITS=64");

/* Asked for each path that records: must it stop? */
typedef int (*recorder_must_stop)(const char* record_path, void* arg);

/* Turns recording off where must_stop says so, and on again where it was turned
 * off here and may go on. Returns how many paths are off now, or -1 when
 * MediaMTX does not answer (yet). */
int recorder_update(int port, recorder_must_stop must_stop, void* arg);

/* MediaMTX has read its settings again: what was turned off here is forgotten. */
void recorder_forget(void);

/* Processes of this app's user, this one included, with a file open on the
 * device number. Returns how many, with the first max in pids. */
int recorder_holders(dev_t disk, pid_t* pids, int max);

#endif
