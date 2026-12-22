/*
 * The disks (SD card, hard disk, network share) that recordings are on, through
 * AXIS OS's axstorage API. MediaMTX records only while its disk is there:
 *
 * - AXIS OS says "exiting" before it unmounts or formats a disk. Everything of
 *   this app that has a file open there stops, and the disk is released. Without
 *   that the unmount fails, AXIS OS kills MediaMTX again and again, and its
 *   storage service can hang until the device restarts.
 * - Without the disk its folder is in the device's memory. MediaMTX would
 *   record there.
 *
 * Recording is turned off and on in the running MediaMTX through its Control
 * API: live video goes on, and mediamtx.yml and the settings stay as they are.
 */

#ifndef DISKS_H
#define DISKS_H

#include <sys/statvfs.h>
#include <sys/types.h>

#define STORAGE_AREA_NAME_MAX 63

_Static_assert(sizeof(off_t) == 8, "build every file with -D_FILE_OFFSET_BITS=64");

struct disks_hooks {
    int (*api_port)(void);         /* the Control API on this device, or -1 */
    void (*restart)(void);         /* restarts MediaMTX */
    pid_t (*mediamtx)(void);       /* its process, or 0 */
    void (*record_base)(char* out, size_t outsz); /* the folder for recordings, or "" */
    void (*stop_answers)(void);    /* ends the answers that MediaMTX is sending from recordings */
    const char* const* watch;      /* files whose change makes MediaMTX read its settings again; NULL ends it */
    const char* record_off_file;   /* the disks that MediaMTX must not record to when it starts, one per line */
    const char* paused_file;       /* there while recording is off through the Control API */
};

/* Starts to follow the disks, in a thread of its own. */
int disks_start(const struct disks_hooks* hooks);

/* 1 when the disk is mounted: without one, its folder is in memory. */
int disk_mounted(const char* area, struct statvfs* vfs);

/* The disk a path is on, such as SD_DISK. 0 when it is on none. */
int disk_of_path(const char* path, char* area, size_t areasz);

/* 1 when the path is on a disk that is not there or is about to go, or in a
 * folder of its area that is in memory. */
int disk_away(const char* path);

#endif
