#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* nftw */
#endif
#include "disks.h"

#include <axsdk/axstorage.h>
#include <errno.h>
#include <ftw.h>
#include <glib.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "cameras.h"
#include "recorder.h"

#define TICK_MS     250
#define RESCAN_S    30  /* disks that AXIS OS lists later, such as a new network share */
#define BUSY_MS     4000 /* after a change of its settings, MediaMTX is asked at every tick */
#define IDLE_MS     5000 /* otherwise this often, while a disk is away or full */
#define LEAVE_MS    9000 /* AXIS OS waits about 10 s before it kills what holds the disk */
#define HELPER_MS   2000 /* then the start script's find is ended, */
#define RESTART_MS  5000 /* and then MediaMTX is restarted without recording */
#define SILENT_MS   10000 /* the Control API does not answer: MediaMTX may still be starting */
#define KILL_MS     7000 /* or killed, when it does not stop */
#define FULL_BYTES  (2ull * 1024 * 1024) /* full: a file that cannot be written stays behind empty */
#define ROOM_BYTES  (4ull * 1024 * 1024)
#define HOLDERS_MAX 32

typedef struct {
    gchar*     id;
    AXStorage* storage;
    gboolean   setting_up;
    gboolean   complained;
    dev_t      dev; /* while mounted */
} disk_t;

static struct disks_hooks hooks;
static GList*             disks; /* used by the thread of this file only */
static time_t             started;

/* Names of the disks that are about to go; also read by the request threads. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char            leaving[8][STORAGE_AREA_NAME_MAX + 1];

static int leaving_change(const char* area, int add) {
    int at = -1, empty = -1;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < (int)G_N_ELEMENTS(leaving); i++) {
        if (strcmp(leaving[i], area) == 0)
            at = i;
        else if (!leaving[i][0] && empty < 0)
            empty = i;
    }
    if (add > 0 && at < 0 && empty >= 0)
        g_strlcpy(leaving[empty], area, sizeof(leaving[empty]));
    else if (add < 0 && at >= 0)
        leaving[at][0] = '\0';
    pthread_mutex_unlock(&lock);
    return at >= 0;
}

int disk_mounted(const char* area, struct statvfs* vfs) {
    char        root[256];
    struct stat disk, above;
    snprintf(root, sizeof(root), STORAGE_AREAS_DIR "/%s/root", area);
    return stat(root, &disk) == 0 && S_ISDIR(disk.st_mode) && stat(STORAGE_AREAS_DIR, &above) == 0 &&
           disk.st_dev != above.st_dev && statvfs(root, vfs) == 0;
}

int disk_of_path(const char* path, char* area, size_t areasz) {
    static const char* const tops[] = {STORAGE_AREAS_DIR "/", "/var/volatile/spool/storage/areas/", "/var/spool/storage/",
                                       "/var/volatile/spool/storage/"};
    for (size_t i = 0; i < G_N_ELEMENTS(tops); i++) {
        size_t n = strlen(tops[i]);
        if (strncmp(path, tops[i], n) != 0)
            continue;
        size_t len = strcspn(path + n, "/");
        if (len == 0 || len >= areasz)
            return 0;
        snprintf(area, areasz, "%.*s", (int)len, path + n);
        return 1;
    }
    return 0;
}

int disk_away(const char* path) {
    char           area[STORAGE_AREA_NAME_MAX + 1];
    struct statvfs vfs;
    return disk_of_path(path, area, sizeof(area)) && (leaving_change(area, 0) || !disk_mounted(area, &vfs));
}

/* --- MediaMTX ------------------------------------------------------------------- */

/* The disks that MediaMTX records to, and whether it may now. */
typedef struct {
    char     area[STORAGE_AREA_NAME_MAX + 1];
    gboolean stop;
} target_t;

static target_t targets[8];
static int      target_count;

static gboolean must_stop_now(const char* area, gboolean stopped) {
    struct statvfs vfs;
    if (leaving_change(area, 0) || !disk_mounted(area, &vfs))
        return TRUE;
    guint64 room = (guint64)vfs.f_bavail * vfs.f_frsize;
    return room < (stopped ? ROOM_BYTES : FULL_BYTES);
}

static int must_stop(const char* record_path, void* arg) {
    char area[STORAGE_AREA_NAME_MAX + 1];
    (void)arg;
    if (!disk_of_path(record_path, area, sizeof(area)))
        return 0;
    for (int i = 0; i < target_count; i++)
        if (strcmp(targets[i].area, area) == 0)
            return targets[i].stop;
    gboolean stop = must_stop_now(area, FALSE);
    if (target_count < (int)G_N_ELEMENTS(targets)) {
        g_strlcpy(targets[target_count].area, area, sizeof(targets[target_count].area));
        targets[target_count++].stop = stop;
    }
    return stop;
}

static gint64 now_ms(void) {
    return g_get_monotonic_time() / 1000;
}

/* Something about MediaMTX's settings changed: its files, or it started again. */
static gboolean settings_changed(void) {
    static struct timespec seen[8];
    gboolean               changed = FALSE;
    for (int i = 0; i < (int)G_N_ELEMENTS(seen) && hooks.watch[i]; i++) {
        struct stat st = {0};
        if (stat(hooks.watch[i], &st) != 0)
            memset(&st, 0, sizeof(st));
        if (st.st_mtim.tv_sec != seen[i].tv_sec || st.st_mtim.tv_nsec != seen[i].tv_nsec)
            changed = TRUE;
        seen[i] = st.st_mtim;
    }
    return changed;
}

/* Left in memory in the moment before recording was turned off, or by MediaMTX
 * while its Control API was off: only files of this run, never on a disk. */
static dev_t memory;

static int remove_entry(const char* path, const struct stat* st, int type, struct FTW* ftw) {
    (void)ftw;
    if (st->st_dev != memory || st->st_uid != geteuid())
        return 0;
    if (type == FTW_DP)
        rmdir(path); /* stays when it is not empty */
    else if (type == FTW_F && st->st_mtime >= started)
        unlink(path);
    return 0;
}

static void clear_memory(const char* area) {
    char           root[256];
    struct stat    above;
    struct statvfs vfs;
    snprintf(root, sizeof(root), STORAGE_AREAS_DIR "/%s/root", area);
    if (access(root, F_OK) != 0 || stat(STORAGE_AREAS_DIR, &above) != 0 || disk_mounted(area, &vfs))
        return;
    memory = above.st_dev;
    nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
}

/* For when the Control API does not do it. */
static void restart_without_recording(void) {
    FILE* f = fopen(hooks.record_off_file, "w");
    if (f)
        fclose(f);
    syslog(LOG_WARNING, "restarting MediaMTX without recording");
    hooks.restart();
}

/* Turns recording off or on where it has to be. Cheap while nothing changes. */
static void check_recording(gboolean force) {
    static gint64   busy_until, asked, silent_since;
    static gboolean trouble;
    gint64          now    = now_ms();
    gboolean        change = force;
    if (settings_changed()) {
        recorder_forget();
        busy_until = now + BUSY_MS;
    }
    for (int i = 0; i < target_count; i++) {
        gboolean stop = must_stop_now(targets[i].area, targets[i].stop);
        if (stop != targets[i].stop) {
            targets[i].stop = stop;
            change          = TRUE;
            syslog(LOG_INFO, "%s: recording %s", targets[i].area, stop ? "stops, the disk is away or full" : "goes on");
            if (!stop && access(hooks.record_off_file, F_OK) == 0) {
                unlink(hooks.record_off_file);
                hooks.restart();
            }
        }
        trouble = trouble || stop;
    }
    if (!change && now >= busy_until && !(trouble && now - asked >= IDLE_MS))
        return;
    asked   = now;
    int port = hooks.api_port();
    int off  = recorder_update(port, must_stop, NULL);
    trouble  = off > 0 || (off < 0 && port > 0);
    if (off >= 0)
        silent_since = 0;
    else {
        char base[PATH_MAX];
        hooks.record_base(base, sizeof(base));
        must_stop(base, NULL); /* so that this disk is followed */
        if (!silent_since)
            silent_since = now;
        if ((port <= 0 || now - silent_since >= SILENT_MS) && disk_away(base) && hooks.mediamtx() > 0 &&
            access(hooks.record_off_file, F_OK) != 0)
            restart_without_recording();
    }
    for (int i = 0; i < target_count; i++) {
        trouble = trouble || targets[i].stop;
        if (targets[i].stop && (off >= 0 || access(hooks.record_off_file, F_OK) == 0))
            clear_memory(targets[i].area);
    }
}

/* Stops everything that has a file open on the disk. */
static void leave(disk_t* disk) {
    gint64   begin     = now_ms();
    gboolean restarted = FALSE;
    pid_t    stuck     = 0;
    leaving_change(disk->id, 1);
    if (!disk->dev)
        return;
    for (;;) {
        pid_t  pids[HOLDERS_MAX];
        gint64 passed = now_ms() - begin;
        hooks.stop_answers();
        check_recording(TRUE);
        int n = recorder_holders(disk->dev, pids, HOLDERS_MAX);
        if (n == 0) {
            syslog(LOG_INFO, "%s: nothing is open there after %d ms", disk->id, (int)passed);
            break;
        }
        if (passed > LEAVE_MS) {
            syslog(LOG_WARNING, "%s: still used by %d process(es), released anyway", disk->id, n);
            break;
        }
        if (passed > RESTART_MS && !restarted) {
            syslog(LOG_WARNING, "%s: MediaMTX does not let go of it", disk->id);
            stuck = hooks.mediamtx();
            restart_without_recording();
            restarted = TRUE;
        } else if (passed > KILL_MS && stuck > 0 && hooks.mediamtx() == stuck) {
            kill(stuck, SIGKILL);
            stuck = 0;
        } else if (passed > HELPER_MS && !restarted) {
            pid_t mediamtx = hooks.mediamtx();
            for (int i = 0; i < n && i < HOLDERS_MAX; i++)
                if (pids[i] != getpid() && pids[i] != mediamtx)
                    kill(pids[i], SIGKILL);
        }
        g_usleep(100 * 1000);
    }
    disk->dev = 0;
}

/* --- axstorage ------------------------------------------------------------------ */

static disk_t* find_disk(const gchar* id) {
    for (GList* l = disks; l; l = l->next)
        if (strcmp(((disk_t*)l->data)->id, id) == 0)
            return l->data;
    return NULL;
}

static void on_released(gpointer id, GError* error) {
    if (error)
        syslog(LOG_WARNING, "could not release %s: %s", (gchar*)id, error->message);
    else
        syslog(LOG_INFO, "released %s", (gchar*)id);
    g_clear_error(&error);
    g_free(id);
}

static void release(disk_t* disk) {
    GError* error = NULL;
    if (disk->storage && !ax_storage_release_async(disk->storage, on_released, g_strdup(disk->id), &error)) {
        syslog(LOG_WARNING, "could not release %s: %s", disk->id, error ? error->message : "unknown error");
        g_clear_error(&error);
    }
    disk->storage = NULL;
}

static gboolean status(const gchar* id, AXStorageStatusEventId event) {
    GError*  error = NULL;
    gboolean value = ax_storage_get_status((gchar*)id, event, &error);
    if (error) {
        g_error_free(error);
        return FALSE;
    }
    return value;
}

static void complain(disk_t* disk, const GError* error) {
    if (!disk->complained) /* it is tried again and again */
        syslog(LOG_WARNING, "could not set up %s: %s", disk->id, error ? error->message : "unknown error");
    disk->complained = TRUE;
}

static void on_setup(AXStorage* storage, gpointer user_data, GError* error) {
    disk_t* disk = find_disk(user_data);
    g_free(user_data);
    if (disk) {
        disk->setting_up = FALSE;
        disk->storage    = storage;
        if (!storage)
            complain(disk, error);
        else if (status(disk->id, AX_STORAGE_EXITING_EVENT)) {
            leave(disk);
            release(disk);
        } else {
            disk->complained = FALSE;
            syslog(LOG_INFO, "%s is set up", disk->id);
        }
    }
    g_clear_error(&error);
}

static void on_status(gchar* id, gpointer user_data, GError* error) {
    (void)user_data;
    disk_t* disk = error ? NULL : find_disk(id);
    if (error) {
        syslog(LOG_WARNING, "storage events of %s: %s", id, error->message);
        g_error_free(error);
    }
    if (!disk)
        return;
    gboolean exiting   = status(id, AX_STORAGE_EXITING_EVENT);
    gboolean available = status(id, AX_STORAGE_AVAILABLE_EVENT);
    if (exiting || !available) {
        if (!leaving_change(id, 0)) {
            syslog(LOG_INFO, "%s is %s", id, exiting ? "going away" : "not there");
            leave(disk);
        }
        release(disk);
        return;
    }
    struct statvfs vfs;
    char           root[256];
    struct stat    st;
    if (!disk_mounted(id, &vfs))
        return;
    snprintf(root, sizeof(root), STORAGE_AREAS_DIR "/%s/root", id);
    if (stat(root, &st) == 0)
        disk->dev = st.st_dev;
    leaving_change(id, -1);
    if (!disk->storage && !disk->setting_up && status(id, AX_STORAGE_WRITABLE_EVENT)) {
        GError* failed   = NULL;
        disk->setting_up = ax_storage_setup_async(id, on_setup, g_strdup(id), &failed);
        if (!disk->setting_up)
            complain(disk, failed);
        g_clear_error(&failed);
    }
}

static gboolean on_rescan(gpointer user_data) {
    static gboolean told;
    GError*         error = NULL;
    GList*          ids   = ax_storage_list(&error);
    (void)user_data;
    if (error) {
        if (!told)
            syslog(LOG_WARNING, "cannot list storage: %s", error->message);
        told = TRUE;
        g_clear_error(&error);
    }
    for (GList* l = ids; l; l = l->next) {
        gchar*  id   = l->data;
        disk_t* disk = find_disk(id);
        if (!disk) {
            disk     = g_new0(disk_t, 1);
            disk->id = g_strdup(id);
            disks    = g_list_append(disks, disk);
            if (!ax_storage_subscribe(id, on_status, NULL, &error)) {
                syslog(LOG_WARNING, "cannot follow %s: %s", id, error ? error->message : "unknown error");
                g_clear_error(&error);
            }
        }
        if (!disk->storage)
            on_status(id, NULL, NULL);
        g_free(id);
    }
    g_list_free(ids);
    return G_SOURCE_CONTINUE;
}

static gboolean on_tick(gpointer user_data) {
    static unsigned ticks;
    (void)user_data;
    /* AXIS OS can say "available" a moment before the disk is mounted. */
    if (++ticks % (1000 / TICK_MS) == 0)
        for (GList* l = disks; l; l = l->next) {
            disk_t*        disk = l->data;
            struct statvfs vfs;
            if (!disk->storage && !disk->setting_up && leaving_change(disk->id, 0) && disk_mounted(disk->id, &vfs))
                on_status(disk->id, NULL, NULL);
        }
    check_recording(FALSE);
    return G_SOURCE_CONTINUE;
}

static void* run(void* arg) {
    (void)arg;
    g_timeout_add(TICK_MS, on_tick, NULL);
    g_timeout_add_seconds(RESCAN_S, on_rescan, NULL);
    on_tick(NULL);
    on_rescan(NULL);
    g_main_loop_run(g_main_loop_new(NULL, FALSE));
    return NULL;
}

int disks_start(const struct disks_hooks* given) {
    pthread_t thread;
    hooks   = *given;
    started = time(NULL);
    unlink(hooks.record_off_file);
    if (pthread_create(&thread, NULL, run, NULL) != 0) {
        syslog(LOG_ERR, "cannot follow the disks: %s", strerror(errno));
        return -1;
    }
    pthread_detach(thread);
    return 0;
}
