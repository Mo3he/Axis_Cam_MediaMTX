/*
 * MediaMTX ACAP configuration backend (FastCGI) at /local/MediaMTX/config.cgi (admin only).
 *
 *   GET  config.cgi                   -> current mediamtx.yml
 *   GET  config.cgi?action=defaults   -> bundled mediamtx.defaults.yml
 *   GET  config.cgi?action=backup     -> previous mediamtx.yml (pre-save)
 *   GET  config.cgi?action=status     -> JSON: MediaMTX running / crash count
 *   GET  config.cgi?action=storage    -> JSON: recordings disk usage
 *   GET  config.cgi?action=recordings -> JSON list of recorded segments
 *   GET  config.cgi?action=streams    -> JSON list of recorded stream names
 *   GET  config.cgi?action=fragidx&file=<rel>   -> fragment index for MSE
 *   GET  config.cgi?action=recording&file=<rel> -> stream a recording (Range)
 *   GET  config.cgi?action=timeline&path=<name>[&start=..&end=..] -> proxies playback /list
 *   GET  config.cgi?action=clip&path=<name>&start=<RFC3339>&duration=<secs>
 *        [&format=fmp4|mp4][&download=1] -> proxies playback /get
 *   POST config.cgi?action=whep&path=<name>     -> start live video: WebRTC offer in, answer out
 *   POST config.cgi                   -> overwrite mediamtx.yml with request body
 *   POST config.cgi?action=restart    -> restart the MediaMTX process
 *   GET  config.cgi?action=settings   -> JSON: mediamtx.yml without its secrets, and its version
 *   POST config.cgi?action=settings-save&version=<v> -> the same text changed, saved with the secrets put back
 *   GET  config.cgi?action=live, days -> JSON: as view.cgi, for administrators
 *   POST config.cgi?action=viewers    -> whether viewer accounts may use view.cgi (on=1 or 0)
 *   GET  config.cgi?action=cameras    -> JSON: cameras of the Cameras page, disks, storage choice
 *   POST config.cgi?action=camera-save, camera-delete, storage-save -> change them (form fields)
 *   POST config.cgi?action=delete&file=<rel>    -> delete a recording
 *
 * Served by a thread pool so a long-running clip stream cannot block status/timeline polls.
 */

#define _GNU_SOURCE /* pipe2 */

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcgiapp.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "cameras.h"
#include "disks.h"
#include "secrets.h"

extern char** environ;

#ifndef APPDIR /* the tests have their own */
#define APPDIR "/usr/local/packages/MediaMTX"
#endif
#define LOCALDATA    APPDIR "/localdata"
#define CONF_FILE    LOCALDATA "/mediamtx.yml"
#define DEFAULT_FILE APPDIR "/mediamtx.defaults.yml"
#define PID_FILE     APPDIR "/mediamtx.pid"
#define FAILS_FILE   APPDIR "/mediamtx.fails"
#define NOREC_FILE   APPDIR "/mediamtx.norecord" /* the disks not to record to, only when the Control API cannot turn it off */
#define PAUSED_FILE  APPDIR "/mediamtx.paused"
#define TMP_FILE     LOCALDATA "/mediamtx.yml.tmp" /* .<tid> appended per thread */
#define BAK_FILE     LOCALDATA "/mediamtx.yml.bak"

/* The two endpoints of the manifest. Both arrive on the same socket. */
#define ADMIN_CGI "/local/MediaMTX/config.cgi"
#define VIEW_CGI  "/local/MediaMTX/view.cgi"

#define CAMERAS_FILE LOCALDATA "/cameras.tsv"
#define STORAGE_FILE LOCALDATA "/storage.tsv"
#define REMOVED_FILE LOCALDATA "/removed.tsv" /* names of removed cameras that have recordings */
#define REMOVED_MAX  256
#define VIEWERS_FILE LOCALDATA "/viewers.on" /* there when viewer accounts may use view.cgi */
#define MTX_BIN      APPDIR "/lib/mediamtx"

/* A check that takes longer than this is given up, and the save goes through. */
#define CHECK_TIMEOUT_MS 20000
#define CHECK_MSG_MAX    2048

#define RELOAD_GAP_MS 1300
#define STOP_SECONDS  20 /* for MediaMTX to stop, before it is killed */

/* The page's copy of mediamtx.yml; the editor of the whole file has no limit. */
#define SETTINGS_MAX (1024 * 1024)

/* A player holds a worker for as long as it plays or is paused, so there are more
 * workers than clips: the rest of the app goes on answering. */
#define NUM_WORKERS 8
#define WHEP_MAX    3 /* videos that start at the same time; the other workers stay free */
#define OFFER_MAX   (64 * 1024)
#define WEBRTC_PORT_DEFAULT 8889
#define CLIPS_MAX   5
#define PLAYBACK_PORT_DEFAULT 9996

static void send_text_file(FCGX_Request* r, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        FCGX_FPrintF(r->out,
                     "Status: 404 Not Found\r\n"
                     "Content-Type: text/plain\r\n\r\n"
                     "file not found\n");
        return;
    }
    FCGX_FPrintF(r->out,
                 "Content-Type: text/plain; charset=utf-8\r\n"
                 "Cache-Control: no-store\r\n\r\n");
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        if (FCGX_PutStr(buf, (int)n, r->out) < 0)
            break; /* client went away */
    fclose(f);
}

static void send_json(FCGX_Request* r, const char* status, const char* json) {
    FCGX_FPrintF(r->out,
                 "Status: %s\r\n"
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "%s",
                 status,
                 json);
}

/* CSRF guard: browsers attach the ambient Basic/Digest credentials to cross-origin
 * posts too. The app's own pages send X-App-Page: a page of another site cannot,
 * because the browser asks the device first and gets no permission. Otherwise, when
 * Origin or Referer is present it must match Host; requests with neither (curl,
 * scripts) pass. Host alone is not enough: some devices hand the app a Host of
 * their own instead of the one the browser sent. */
static int same_origin(FCGX_Request* r) {
    const char* page = FCGX_GetParam("HTTP_X_APP_PAGE", r->envp);
    if (page && strcmp(page, "1") == 0)
        return 1;
    const char* host = FCGX_GetParam("HTTP_HOST", r->envp);
    if (!host || !*host)
        return 1; /* nothing to compare against */
    const char* src = FCGX_GetParam("HTTP_ORIGIN", r->envp);
    if (!src || !*src)
        src = FCGX_GetParam("HTTP_REFERER", r->envp);
    if (!src || !*src)
        return 1; /* non-browser client */
    const char* p = strstr(src, "://");
    p             = p ? p + 3 : src;
    size_t hl     = strlen(host);
    if (strncmp(p, host, hl) != 0)
        return 0;
    return p[hl] == '\0' || p[hl] == '/';
}

/* A deliberate restart applies a (possibly fixed) config, so clear the crash history.
 * The supervisor re-reads this file each loop, so it sticks even mid-backoff. The word
 * tells it that a start already under way, with the old config, does not count either. */
static void reset_failcount(void) {
    FILE* f = fopen(FAILS_FILE, "w");
    if (f) {
        fputs("0 restart\n", f);
        fclose(f);
    }
}

/* The pid the startup script recorded, or 0. */
static pid_t mediamtx_pid(void) {
    long  pid = 0;
    FILE* f   = fopen(PID_FILE, "r");
    if (!f)
        return 0;
    if (fscanf(f, "%ld", &pid) != 1 || pid <= 1)
        pid = 0;
    fclose(f);
    return (pid_t)pid;
}

/* MediaMTX waits for its own commands (runOnInit and others) without a limit. */
static void* end_mediamtx(void* arg) {
    pid_t pid = (pid_t)(intptr_t)arg;
    for (int i = 0; i < STOP_SECONDS * 10; i++) {
        usleep(100 * 1000);
        if (mediamtx_pid() != pid || kill(pid, 0) != 0)
            return NULL;
    }
    syslog(LOG_WARNING, "MediaMTX did not stop in %d s, killing it", STOP_SECONDS);
    kill(pid, SIGKILL);
    return NULL;
}

/* SIGTERM the pid the startup script recorded; its supervisor loop relaunches MediaMTX. */
static int restart_mediamtx(void) {
    pid_t pid = mediamtx_pid();
    if (!pid)
        return -1;
    reset_failcount();
    if (kill(pid, SIGTERM) != 0) {
        /* ESRCH: already exited (e.g. in the supervisor's backoff sleep); the
         * supervisor relaunches the current config anyway. */
        if (errno == ESRCH)
            return 0;
        syslog(LOG_ERR, "failed to signal pid %ld: %s", (long)pid, strerror(errno));
        return -1;
    }
    pthread_t thread;
    if (pthread_create(&thread, NULL, end_mediamtx, (void*)(intptr_t)pid) == 0)
        pthread_detach(thread);
    return 0;
}

/* Best effort copy for recovering a bad save via action=backup; never blocks the save. */
static void backup_config(void) {
    FILE* in = fopen(CONF_FILE, "rb");
    if (!in)
        return;
    FILE* out = fopen(BAK_FILE, "wb");
    if (!out) {
        fclose(in);
        return;
    }
    char   buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        if (fwrite(buf, 1, n, out) != n)
            break;
    fclose(in);
    fclose(out);
}

/* 1 when the first line that is not blank, a comment or "---" is a top-level
 * "key:", as in every MediaMTX config. MediaMTX refuses anything else (an
 * HTML error page saved by a client, an empty body) and would not start. */
static int looks_like_config(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f)
        return 0;
    char line[1024];
    int  ok = 0;
    while (fgets(line, sizeof(line), f)) {
        const char* p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == '#' || strncmp(line, "---", 3) == 0)
            continue;
        p = line;
        if (isalpha((unsigned char)*p) || *p == '_') {
            while (isalnum((unsigned char)*p) || *p == '_')
                p++;
            ok = *p == ':';
        }
        break;
    }
    fclose(f);
    return ok;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* What MediaMTX says is wrong: its output from "ERR: " on, without the
 * "configuration file: <path>" line before it. */
static void check_message(char* out) {
    char* err = strstr(out, "ERR: ");
    if (err)
        memmove(out, err + 5, strlen(err + 5) + 1);
    size_t n = strlen(out);
    while (n > 0 && isspace((unsigned char)out[n - 1]))
        out[--n] = '\0';
}

static char* camera_env(void);

/* The environment MediaMTX will start with: ours and the variables of the
 * cameras (text, one per line). An array to free; its strings are not copies. */
static char** environment_with(char* text) {
    size_t n = 0, lines = 1;
    while (environ[n])
        n++;
    for (const char* p = text; p && *p; p++)
        lines += *p == '\n';
    char** env = calloc(n + lines + 1, sizeof(*env));
    if (!env)
        return NULL;
    memcpy(env, environ, n * sizeof(*env));
    char* rest = NULL;
    for (char* line = text ? strtok_r(text, "\n", &rest) : NULL; line; line = strtok_r(NULL, "\n", &rest))
        env[n++] = line;
    return env;
}

/* Runs "mediamtx --validate-conf=<path>". Returns 1 when MediaMTX accepts the
 * file, 0 when it refuses it (the reason in msg), -1 when the check itself could
 * not run or finish; that must never block a save. */
static int validate_config(const char* bin, const char* path, int timeout_ms, char* msg, size_t msgsz) {
    msg[0] = '\0';
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0)
        return -1;

    char arg[PATH_MAX + 32];
    snprintf(arg, sizeof(arg), "--validate-conf=%s", path);
    char* const argv[] = {(char*)bin, arg, NULL};

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDERR_FILENO);
    /* A path of the Cameras page has its source there, and settings for it in the
     * file are only right together with that. */
    char*  cameras = camera_env();
    char** env     = environment_with(cameras);
    pid_t  pid;
    int    rc = posix_spawn(&pid, bin, &fa, NULL, argv, env ? env : environ);
    free(env);
    free(cameras);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) {
        syslog(LOG_WARNING, "cannot check the configuration: %s", strerror(rc));
        close(fds[0]);
        return -1;
    }

    /* Read to the end of the output; what does not fit in msg is dropped. */
    long long deadline = now_ms() + timeout_ms;
    size_t    len      = 0;
    int       done     = 0;
    while (!done) {
        long long     left = deadline - now_ms();
        struct pollfd pf   = {.fd = fds[0], .events = POLLIN};
        if (left <= 0)
            break;
        rc = poll(&pf, 1, (int)left);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            break;
        char    buf[512];
        ssize_t n = read(fds[0], buf, sizeof(buf));
        if (n < 0 && errno == EINTR)
            continue;
        done = n <= 0;
        if (n > 0 && len < msgsz - 1) {
            size_t take = (size_t)n < msgsz - 1 - len ? (size_t)n : msgsz - 1 - len;
            memcpy(msg + len, buf, take);
            len += take;
        }
    }
    close(fds[0]);
    msg[len] = '\0';

    /* The end of its output is not yet its end, so the same limit goes on. */
    int   status = 0;
    pid_t ended  = 0;
    while (done && (ended = waitpid(pid, &status, WNOHANG)) == 0) {
        if (now_ms() >= deadline)
            done = 0;
        else
            usleep(10000);
    }
    if (!done) {
        kill(pid, SIGKILL);
        while ((ended = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
            ;
    }
    if (ended < 0)
        return -1;
    if (!done || !WIFEXITED(status)) {
        syslog(LOG_WARNING, "the configuration check did not finish; saving without it");
        return -1;
    }
    if (WEXITSTATUS(status) == 0)
        return 1;
    /* Only a named error is a refusal: 127 is a program that could not start. */
    if (!strstr(msg, "ERR: "))
        return -1;
    check_message(msg);
    return 0;
}

/* Held while mediamtx.yml is replaced, so a save based on an older file is noticed. */
static pthread_mutex_t config_lock = PTHREAD_MUTEX_INITIALIZER;

/* MediaMTX reloads its file when it changes, but overlooks a change that comes
 * less than a second after another. Call with config_lock held. */
static void wait_for_reload(void) {
    static struct timespec last;
    struct timespec        now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long long passed = (now.tv_sec - last.tv_sec) * 1000LL + (now.tv_nsec - last.tv_nsec) / 1000000;
    if (last.tv_sec && passed < RELOAD_GAP_MS)
        usleep((useconds_t)(RELOAD_GAP_MS - passed) * 1000);
    clock_gettime(CLOCK_MONOTONIC, &last);
}

/* Puts a checked file in place of mediamtx.yml, with a backup of the old one.
 * Returns -2 when it is not a MediaMTX config, -3 when MediaMTX refuses it
 * (the reason in msg); the current one is kept. */
static int install_config(const char* tmppath, char* msg, size_t msgsz) {
    int rc = 0;
    if (!looks_like_config(tmppath))
        rc = -2;
    else if (validate_config(MTX_BIN, tmppath, CHECK_TIMEOUT_MS, msg, msgsz) == 0)
        rc = -3;
    if (rc != 0) {
        unlink(tmppath);
        return rc;
    }
    backup_config(); /* only after the new config arrived intact */
    wait_for_reload();
    if (rename(tmppath, CONF_FILE) != 0) {
        syslog(LOG_ERR, "rename to %s failed: %s", CONF_FILE, strerror(errno));
        return -1;
    }
    return 0;
}

/* Atomic replace via a per-thread temp file so concurrent saves cannot interleave. */
static int save_config(FCGX_Request* r, int tid, char* msg, size_t msgsz) {
    const char* cl = FCGX_GetParam("CONTENT_LENGTH", r->envp);
    long remaining  = cl ? atol(cl) : -1;

    char tmppath[PATH_MAX];
    snprintf(tmppath, sizeof(tmppath), TMP_FILE ".%d", tid);
    FILE* f = fopen(tmppath, "wb");
    if (!f) {
        syslog(LOG_ERR, "cannot open %s: %s", tmppath, strerror(errno));
        return -1;
    }

    char buf[4096];
    int n;
    if (remaining >= 0) {
        while (remaining > 0) {
            int want = remaining > (long)sizeof(buf) ? (int)sizeof(buf) : (int)remaining;
            n        = FCGX_GetStr(buf, want, r->in);
            if (n <= 0)
                break;
            if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
                fclose(f);
                return -1;
            }
            remaining -= n;
        }
        if (remaining > 0) { /* cut off: what arrived could still be valid YAML */
            fclose(f);
            unlink(tmppath);
            return -1;
        }
    } else {
        while ((n = FCGX_GetStr(buf, sizeof(buf), r->in)) > 0) {
            if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
                fclose(f);
                return -1;
            }
        }
    }

    if (fflush(f) != 0 || fsync(fileno(f)) != 0) {
        fclose(f);
        return -1;
    }
    fclose(f);

    pthread_mutex_lock(&config_lock);
    int rc = install_config(tmppath, msg, msgsz);
    pthread_mutex_unlock(&config_lock);
    return rc;
}

/* The part of a recordPath before its first placeholder. */
static void record_folder(char* path) {
    path[strcspn(path, "%")] = '\0';
    for (size_t n = strlen(path); n > 0 && (path[n - 1] == '/' || path[n - 1] == ' '); n--)
        path[n - 1] = '\0';
}

/* recordPath of mediamtx.yml for every path, as a folder. The old setting outside
 * pathDefaults goes first, as in MediaMTX. That of a single path does not count.
 * Empty when unset. */
static void get_yaml_record_base(char* out, size_t outsz) {
    if (!yaml_setting(CONF_FILE, NULL, "recordPath", out, outsz) || !out[0])
        yaml_setting(CONF_FILE, "", "recordPath", out, outsz);
    record_folder(out);
}

struct first_base {
    char*  out;
    size_t outsz;
};

static void first_path_base(const char* name, void* arg) {
    struct first_base* b = arg;
    if (!b->out[0] && yaml_setting(CONF_FILE, name, "recordPath", b->out, b->outsz))
        record_folder(b->out);
}

/* Where cameras are recorded: recordPath of mediamtx.yml, else the disk chosen on
 * the Cameras page. Empty without either: there is no safe default, since the
 * storage area is named after the disk and varies by device. */
static void get_camera_base(char* out, size_t outsz) {
    storage_t storage;
    get_yaml_record_base(out, outsz);
    if (!out[0] && storage_load(STORAGE_FILE, &storage))
        storage_base(&storage, out, outsz);
}

/* Where the Recordings page looks: the same, or else the folder of the first path
 * that has one of its own. */
static void get_record_base(char* out, size_t outsz) {
    get_camera_base(out, outsz);
    if (!out[0]) {
        struct first_base b = {out, outsz};
        yaml_paths(CONF_FILE, first_path_base, &b);
    }
}

/* Parse a top-level "key: value" line from mediamtx.yml. Returns 1 and fills
 * out (comment stripped, whitespace trimmed, surrounding quotes removed) when
 * the line defines exactly this key at indent level zero. */
static int conf_scalar_line(const char* line, const char* key, char* out,
                            size_t outsz) {
    size_t klen = strlen(key);
    if (strncmp(line, key, klen) != 0 || line[klen] != ':')
        return 0;
    const char* p = line + klen + 1;
    while (*p == ' ' || *p == '\t')
        p++;
    size_t i = 0;
    while (*p && *p != '#' && *p != '\r' && *p != '\n' && i + 1 < outsz)
        out[i++] = *p++;
    while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t'))
        i--;
    out[i] = '\0';
    if (i >= 2 && ((out[0] == '"' && out[i - 1] == '"') ||
                   (out[0] == '\'' && out[i - 1] == '\''))) {
        memmove(out, out + 1, i - 2);
        out[i - 2] = '\0';
    }
    return 1;
}

/* Read a top-level scalar setting from mediamtx.yml; empty when absent. */
static void conf_scalar(const char* key, char* out, size_t outsz) {
    out[0]  = '\0';
    FILE* f = fopen(CONF_FILE, "r");
    if (!f)
        return;
    char line[1024];
    while (fgets(line, sizeof(line), f))
        if (conf_scalar_line(line, key, out, outsz))
            break;
    fclose(f);
}

static int truthy(const char* v) {
    return v[0] && strcasecmp(v, "no") != 0 && strcasecmp(v, "false") != 0 &&
           strcasecmp(v, "off") != 0 && strcmp(v, "0") != 0;
}

/* Playback server port, or -1 when disabled (the upstream default). The proxy
 * always connects to 127.0.0.1 regardless of the configured bind address. */
static int playback_port(void) {
    char v[256];
    conf_scalar("playback", v, sizeof(v));
    if (!truthy(v))
        return -1;
    conf_scalar("playbackAddress", v, sizeof(v));
    const char* c = strrchr(v, ':');
    long port     = c ? atol(c + 1) : 0;
    if (port <= 0 || port > 65535)
        port = PLAYBACK_PORT_DEFAULT;
    return (int)port;
}

/* The web UI polls this after a restart to detect a crash-looping config. */
static void json_puts_escaped(FCGX_Stream* out, const char* s);
static void send_error(FCGX_Request* r, const char* status, const char* msg);
static char* read_body(FCGX_Request* r, size_t max);
static void find_unwritable(const char* base, char* out, size_t outsz);

/* The folder, or as long as it is not made yet, the nearest one above it. */
static void nearest_folder(const char* path, char* out, size_t outsz) {
    struct stat st;
    snprintf(out, outsz, "%s", path);
    while (stat(out, &st) != 0) {
        char* slash = strrchr(out, '/');
        if (!slash || slash == out) {
            snprintf(out, outsz, "/");
            return;
        }
        *slash = '\0';
    }
}

static void send_status(FCGX_Request* r) {
    long  pid = 0;
    FILE* f   = fopen(PID_FILE, "r");
    if (f) {
        if (fscanf(f, "%ld", &pid) != 1)
            pid = 0;
        fclose(f);
    }
    int running = pid > 1 && kill((pid_t)pid, 0) == 0;

    int failures = 0;
    f            = fopen(FAILS_FILE, "r");
    if (f) {
        if (fscanf(f, "%d", &failures) != 1)
            failures = 0;
        fclose(f);
    }

    char base[PATH_MAX], unwritable[PATH_MAX];
    get_record_base(base, sizeof(base));
    find_unwritable(base, unwritable, sizeof(unwritable));
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"running\":%s,\"failures\":%d,\"recordUnwritable\":\"",
                 running ? "true" : "false",
                 failures);
    json_puts_escaped(r->out, unwritable);
    FCGX_FPrintF(r->out, "\"}");
}

struct folder_check {
    const char* base;
    char*       out;
    size_t      outsz;
};

static void check_folder(const char* name, void* arg) {
    struct folder_check* c = arg;
    char                 dir[PATH_MAX];
    struct stat          st;
    if (c->out[0] || (size_t)snprintf(dir, sizeof(dir), "%s/%s", c->base, name) >= sizeof(dir))
        return;
    if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && access(dir, W_OK | X_OK) != 0)
        snprintf(c->out, c->outsz, "%s", dir);
}

static int is_on(const char* value) {
    static const char* const on[] = {"yes", "true", "on", "y"};
    for (size_t i = 0; i < sizeof(on) / sizeof(*on); i++)
        if (strcasecmp(value, on[i]) == 0)
            return 1;
    return 0;
}

/* The first folder MediaMTX records to and cannot write: the recordings base
 * itself (or, before it exists, its nearest existing parent), or the folder in it
 * of a camera with Record on or of a path in mediamtx.yml. AXIS OS runs every
 * install of the app as a new user, so folders left on the card by an earlier
 * install cannot be written and recording fails with "permission denied". Such a
 * folder that nothing records to anymore does no harm. Empty out when all is fine. */
static void find_unwritable(const char* base, char* out, size_t outsz) {
    out[0] = '\0';
    if (!base[0] || disk_away(base))
        return;
    char dir[PATH_MAX];
    nearest_folder(base, dir, sizeof(dir));
    if (access(dir, W_OK | X_OK) != 0) {
        snprintf(out, outsz, "%s", dir);
        return;
    }
    if (strcmp(dir, base) != 0)
        return;
    struct folder_check check = {base, out, outsz};
    char                record[16];
    if (yaml_setting(CONF_FILE, "", "record", record, sizeof(record)) && is_on(record)) {
        /* Any stream is recorded, whatever its name. */
        DIR* d = opendir(base);
        for (struct dirent* e; d && (e = readdir(d));)
            if (e->d_name[0] != '.')
                check_folder(e->d_name, &check);
        if (d)
            closedir(d);
        return;
    }
    camera_t* cams = calloc(CAMERAS_MAX, sizeof(*cams));
    int       n    = cams ? cameras_load(CAMERAS_FILE, cams, CAMERAS_MAX) : 0;
    for (int i = 0; i < n; i++)
        if (cams[i].record)
            check_folder(cams[i].name, &check);
    free(cams);
    yaml_paths(CONF_FILE, check_folder, &check);
}

/* Disk usage of the filesystem holding the recordings directory. */
static void send_storage(FCGX_Request* r, const char* base) {
    if (!base[0]) {
        send_json(r, "200 OK",
                  "{\"ok\":false,\"error\":\"no storage chosen: set recordPath in "
                  "mediamtx.yml, or choose a disk on the Cameras page\"}");
        return;
    }
    struct statvfs vfs;
    /* The folder of a disk that is away can be there all the same: in memory. */
    if (disk_away(base) || statvfs(base, &vfs) != 0) {
        send_json(r, "200 OK", "{\"ok\":false,\"error\":\"storage unavailable\"}");
        return;
    }
    unsigned long long total = (unsigned long long)vfs.f_blocks * vfs.f_frsize;
    unsigned long long avail = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
    char unwritable[PATH_MAX];
    find_unwritable(base, unwritable, sizeof(unwritable));
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"total\":%llu,\"free\":%llu,\"unwritable\":\"",
                 total,
                 avail);
    json_puts_escaped(r->out, unwritable);
    FCGX_FPrintF(r->out, "\"}");
}

/* Write a JSON-escaped string (without surrounding quotes) to the stream. */
static void json_puts_escaped(FCGX_Stream* out, const char* s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"':  FCGX_PutStr("\\\"", 2, out); break;
        case '\\': FCGX_PutStr("\\\\", 2, out); break;
        case '\n': FCGX_PutStr("\\n", 2, out); break;
        case '\r': FCGX_PutStr("\\r", 2, out); break;
        case '\t': FCGX_PutStr("\\t", 2, out); break;
        default:
            if (c < 0x20)
                FCGX_FPrintF(out, "\\u%04x", c);
            else
                FCGX_PutChar(c, out);
        }
    }
}

/* Minimal MP4 box parser for action=fragidx: reads moov/moof, seeks past mdat.
 * MediaMTX leaves the mvhd/tkhd/mdhd durations at zero ("empty moov"), so
 * fragmented files are timed from their fragments. */

#define MP4_MAX_TRACKS 8
#define MP4_MAX_BOX    (16u * 1024 * 1024)
#define MP4_BOX(a, b, c, d)                                                    \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) |    \
     (uint32_t)(d))

typedef struct {
    uint32_t id;
    uint32_t timescale;
    uint64_t media_duration;
    uint32_t default_dur; /* trex default_sample_duration */
    uint64_t frag_end;    /* max baseMediaDecodeTime + fragment duration */
    int      has_frag;
    int      is_video;
    size_t   tkhd_dur_rel; /* offset of tkhd duration field within moov buffer */
    int      tkhd_dur_len; /* 4 or 8, 0 if absent */
    size_t   mdhd_dur_rel; /* offset of mdhd duration field within moov buffer */
    int      mdhd_dur_len;
} mp4_track;

static uint32_t mp4_be32(const unsigned char* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t mp4_be64(const unsigned char* p) {
    return ((uint64_t)mp4_be32(p) << 32) | (uint64_t)mp4_be32(p + 4);
}

/* Advance over one box in [p, end). On success returns the box end and sets
 * type/body/bodylen; returns NULL when no more (or a malformed) box remains. */
static const unsigned char* mp4_next(const unsigned char* p,
                                     const unsigned char* end, uint32_t* type,
                                     const unsigned char** body,
                                     uint64_t* bodylen) {
    if (p + 8 > end)
        return NULL;
    uint64_t size            = mp4_be32(p);
    uint32_t t               = mp4_be32(p + 4);
    const unsigned char* b   = p + 8;
    if (size == 1) {
        if (p + 16 > end)
            return NULL;
        size = mp4_be64(p + 8);
        b    = p + 16;
    } else if (size == 0) {
        size = (uint64_t)(end - p);
    }
    if (size < (uint64_t)(b - p))
        return NULL;
    const unsigned char* boxend = p + size;
    if (boxend > end || boxend < p)
        return NULL;
    *type    = t;
    *body    = b;
    *bodylen = (uint64_t)(boxend - b);
    return boxend;
}

static void mp4_parse_trak(const unsigned char* base, const unsigned char* body,
                           uint64_t len, mp4_track* tk) {
    const unsigned char* p   = body;
    const unsigned char* end = body + len;
    uint32_t type;
    const unsigned char* b;
    uint64_t bl;
    while ((p = mp4_next(p, end, &type, &b, &bl))) {
        if (type == MP4_BOX('t', 'k', 'h', 'd') && bl >= 1) {
            int    v8  = (b[0] == 1);
            size_t ido = v8 ? 4 + 8 + 8 : 4 + 4 + 4;     /* track_ID */
            size_t dro = v8 ? 4 + 8 + 8 + 4 + 4          /* duration */
                            : 4 + 4 + 4 + 4 + 4;
            int    drl = v8 ? 8 : 4;
            if (bl >= ido + 4)
                tk->id = mp4_be32(b + ido);
            if (bl >= dro + (size_t)drl) {
                tk->tkhd_dur_rel = (size_t)((b + dro) - base);
                tk->tkhd_dur_len = drl;
            }
        } else if (type == MP4_BOX('m', 'd', 'i', 'a')) {
            const unsigned char* q   = b;
            const unsigned char* qe  = b + bl;
            uint32_t t2;
            const unsigned char* b2;
            uint64_t bl2;
            while ((q = mp4_next(q, qe, &t2, &b2, &bl2))) {
                if (t2 == MP4_BOX('m', 'd', 'h', 'd') && bl2 >= 1) {
                    int    v8  = (b2[0] == 1);
                    size_t tso = v8 ? 4 + 8 + 8 : 4 + 4 + 4;      /* timescale */
                    size_t dro = v8 ? 4 + 8 + 8 + 4 : 4 + 4 + 4 + 4;
                    int    drl = v8 ? 8 : 4;
                    if (bl2 >= dro + (size_t)drl) {
                        tk->timescale      = mp4_be32(b2 + tso);
                        tk->media_duration = v8 ? mp4_be64(b2 + dro)
                                                : mp4_be32(b2 + dro);
                        tk->mdhd_dur_rel   = (size_t)((b2 + dro) - base);
                        tk->mdhd_dur_len   = drl;
                    }
                } else if (t2 == MP4_BOX('h', 'd', 'l', 'r') && bl2 >= 12) {
                    if (mp4_be32(b2 + 8) == MP4_BOX('v', 'i', 'd', 'e'))
                        tk->is_video = 1;
                }
            }
        }
    }
}

static void mp4_parse_moov(const unsigned char* base, const unsigned char* body,
                           uint64_t len, uint32_t* movie_ts,
                           uint64_t* movie_dur, size_t* mvhd_dur_rel,
                           int* mvhd_dur_len, mp4_track* tracks, int* ntracks) {
    const unsigned char* p   = body;
    const unsigned char* end = body + len;
    uint32_t type;
    const unsigned char* b;
    uint64_t bl;
    while ((p = mp4_next(p, end, &type, &b, &bl))) {
        if (type == MP4_BOX('m', 'v', 'h', 'd') && bl >= 1) {
            int    v8  = (b[0] == 1);
            size_t tso = v8 ? 4 + 8 + 8 : 4 + 4 + 4;          /* timescale */
            size_t dro = v8 ? 4 + 8 + 8 + 4 : 4 + 4 + 4 + 4;  /* duration */
            int    drl = v8 ? 8 : 4;
            if (bl >= dro + (size_t)drl) {
                *movie_ts     = mp4_be32(b + tso);
                *movie_dur    = v8 ? mp4_be64(b + dro) : mp4_be32(b + dro);
                *mvhd_dur_rel = (size_t)((b + dro) - base);
                *mvhd_dur_len = drl;
            }
        } else if (type == MP4_BOX('t', 'r', 'a', 'k')) {
            if (*ntracks < MP4_MAX_TRACKS) {
                mp4_track* tk = &tracks[*ntracks];
                memset(tk, 0, sizeof(*tk));
                mp4_parse_trak(base, b, bl, tk);
                (*ntracks)++;
            }
        } else if (type == MP4_BOX('m', 'v', 'e', 'x')) {
            const unsigned char* q  = b;
            const unsigned char* qe = b + bl;
            uint32_t t2;
            const unsigned char* b2;
            uint64_t bl2;
            while ((q = mp4_next(q, qe, &t2, &b2, &bl2))) {
                if (t2 == MP4_BOX('t', 'r', 'e', 'x') && bl2 >= 16) {
                    uint32_t tid = mp4_be32(b2 + 4);
                    for (int i = 0; i < *ntracks; i++)
                        if (tracks[i].id == tid)
                            tracks[i].default_dur = mp4_be32(b2 + 12);
                }
            }
        }
    }
}

/*
 * Fragment index for MSE playback. Without a header duration or mfra index a
 * <video src> must download the whole file before starting, so the UI appends
 * the init segment plus only the fragments it needs, using:
 *   {"ok":true,"duration":<s>,"size":<bytes>,"init":<bytes>,
 *    "codecs":"avc1.640032","frags":[[<t>,<byteOffset>],...]}
 * "init" is the offset of the first moof; "frags" lists keyframe fragments.
 */

/* Build an MSE codecs string (e.g. "avc1.640032" or "avc1.640032,mp4a.40.2")
 * by scanning the moov buffer for the avcC config and any mp4a sample entry. */
static void mp4_detect_codecs(const unsigned char* moov, uint64_t len,
                              char* out, size_t outsz) {
    out[0] = '\0';
    for (uint64_t i = 0; i + 8 <= len; i++) {
        if (moov[i] == 'a' && moov[i + 1] == 'v' && moov[i + 2] == 'c' &&
            moov[i + 3] == 'C') {
            /* avcC payload follows the 4-byte type label:
             * [0]=configurationVersion [1]=profile [2]=compat [3]=level */
            unsigned prof = moov[i + 5];
            unsigned comp = moov[i + 6];
            unsigned lvl  = moov[i + 7];
            snprintf(out, outsz, "avc1.%02x%02x%02x", prof, comp, lvl);
            break;
        }
    }
    for (uint64_t i = 0; i + 4 <= len; i++) {
        if (moov[i] == 'm' && moov[i + 1] == 'p' && moov[i + 2] == '4' &&
            moov[i + 3] == 'a') {
            size_t cur = strlen(out);
            snprintf(out + cur, outsz - cur, "%smp4a.40.2", cur ? "," : "");
            break;
        }
    }
}

/* Parse one moof for the video track. Returns -1 when no matching traf is
 * found, 0 for a non-keyframe fragment, 1 when its first sample is a sync
 * sample (keyframe). On 0/1 it also reports the fragment's tfdt and duration. */
static int mp4_moof_video(const unsigned char* body, uint64_t len,
                          uint32_t video_id, uint32_t video_default_dur,
                          uint64_t* tfdt_out, uint64_t* fragdur_out) {
    const unsigned char* p   = body;
    const unsigned char* end = body + len;
    uint32_t type;
    const unsigned char* b;
    uint64_t bl;
    while ((p = mp4_next(p, end, &type, &b, &bl))) {
        if (type != MP4_BOX('t', 'r', 'a', 'f'))
            continue;
        uint32_t track_id = 0, tfhd_dur = 0, tfhd_dsf = 0;
        uint64_t base_dt = 0, trun_total = 0;
        uint32_t trun_count = 0, first_flags = 0;
        int have_tfdt = 0, have_trun = 0, trun_has_dur = 0;
        int have_dsf = 0, have_first_flags = 0;
        const unsigned char* q  = b;
        const unsigned char* qe = b + bl;
        uint32_t t2;
        const unsigned char* b2;
        uint64_t bl2;
        while ((q = mp4_next(q, qe, &t2, &b2, &bl2))) {
            if (t2 == MP4_BOX('t', 'f', 'h', 'd') && bl2 >= 8) {
                uint32_t flags = mp4_be32(b2) & 0x00FFFFFF;
                track_id       = mp4_be32(b2 + 4);
                size_t off     = 8;
                if (flags & 0x000001)
                    off += 8;
                if (flags & 0x000002)
                    off += 4;
                if (flags & 0x000008) {
                    if (bl2 >= off + 4)
                        tfhd_dur = mp4_be32(b2 + off);
                    off += 4;
                }
                if ((flags & 0x000020) && bl2 >= off + 4) {
                    tfhd_dsf = mp4_be32(b2 + off);
                    have_dsf = 1;
                }
            } else if (t2 == MP4_BOX('t', 'f', 'd', 't') && bl2 >= 5) {
                if (b2[0] == 1) {
                    if (bl2 >= 12)
                        base_dt = mp4_be64(b2 + 4);
                } else {
                    base_dt = mp4_be32(b2 + 4);
                }
                have_tfdt = 1;
            } else if (t2 == MP4_BOX('t', 'r', 'u', 'n') && bl2 >= 8) {
                uint32_t flags = mp4_be32(b2) & 0x00FFFFFF;
                trun_count     = mp4_be32(b2 + 4);
                have_trun      = 1;
                size_t off     = 8;
                if (flags & 0x000001)
                    off += 4; /* data_offset */
                if (flags & 0x000004) {
                    if (off + 4 <= bl2) {
                        first_flags      = mp4_be32(b2 + off);
                        have_first_flags = 1;
                    }
                    off += 4; /* first_sample_flags */
                }
                /* per-sample record layout */
                size_t dur_off  = 0;
                size_t rec      = 0;
                if (flags & 0x000100) {
                    dur_off = rec;
                    rec += 4;
                }
                if (flags & 0x000200)
                    rec += 4;
                size_t flag_off = rec;
                if (flags & 0x000400)
                    rec += 4;
                if (flags & 0x000800)
                    rec += 4;
                size_t recsz = rec;
                if ((flags & 0x000400) && !have_first_flags &&
                    off + flag_off + 4 <= bl2) {
                    first_flags      = mp4_be32(b2 + off + flag_off);
                    have_first_flags = 1;
                }
                if (flags & 0x000100) {
                    trun_has_dur = 1;
                    size_t o     = off;
                    for (uint32_t i = 0; i < trun_count; i++) {
                        if (o + dur_off + 4 > bl2)
                            break;
                        trun_total += mp4_be32(b2 + o + dur_off);
                        o += recsz;
                    }
                }
            }
        }
        if (video_id != 0 && track_id != video_id)
            continue;
        if (!have_tfdt)
            continue;
        uint64_t fragdur = 0;
        if (trun_has_dur)
            fragdur = trun_total;
        else if (have_trun) {
            uint32_t d = tfhd_dur ? tfhd_dur : video_default_dur;
            fragdur    = (uint64_t)d * trun_count;
        }
        *tfdt_out    = base_dt;
        *fragdur_out = fragdur;
        uint32_t sflags  = 0;
        int      have_sf = 0;
        if (have_first_flags) {
            sflags  = first_flags;
            have_sf = 1;
        } else if (have_dsf) {
            sflags  = tfhd_dsf;
            have_sf = 1;
        }
        if (!have_sf)
            return 1; /* no flag info: treat as a seek point */
        return (sflags & 0x00010000) ? 0 : 1;
    }
    return -1;
}

/* Confine a requested recording path to the recordings base directory.
 * Returns 0 and fills realfull on success; sends an error response and
 * returns -1 otherwise. */
static int resolve_recording(FCGX_Request* r, const char* base,
                             const char* file, char realfull[PATH_MAX]) {
    if (!file[0] || strstr(file, "..") || file[0] == '/') {
        send_json(r, "400 Bad Request",
                  "{\"ok\":false,\"error\":\"invalid file\"}");
        return -1;
    }
    if (disk_away(base)) {
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"The disk for the recordings is not there.\"}");
        return -1;
    }
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", base, file);
    char realbase[PATH_MAX];
    if (!realpath(base, realbase) || !realpath(full, realfull)) {
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return -1;
    }
    size_t bl = strlen(realbase);
    if (strncmp(realfull, realbase, bl) != 0 ||
        (realfull[bl] != '/' && realfull[bl] != '\0')) {
        send_json(r, "403 Forbidden", "{\"ok\":false,\"error\":\"forbidden\"}");
        return -1;
    }
    return 0;
}

static void send_fragidx(FCGX_Request* r, const char* base, const char* file) {
    char realfull[PATH_MAX];
    if (resolve_recording(r, base, file, realfull) != 0)
        return;

    FILE* f = fopen(realfull, "rb");
    if (!f) {
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(f);
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    long long fsize = (long long)st.st_size;

    mp4_track tracks[MP4_MAX_TRACKS];
    int       ntracks      = 0;
    uint32_t  movie_ts     = 0;
    uint64_t  movie_dur    = 0;
    size_t    mvhd_dur_rel = 0;
    int       mvhd_dur_len = 0;
    char      codecs[64]   = {0};
    long long init_len     = -1;
    uint32_t  vid_id = 0, vid_ts = 0, vid_default_dur = 0;
    uint64_t  frag_end = 0;
    int       have_frag = 0;

    const size_t KF_MAX = 200000;
    double*    kt   = NULL;
    long long* ko   = NULL;
    size_t     nkf  = 0;
    size_t     capkf = 0;

    unsigned char hdr[16];
    for (;;) {
        off_t pos = ftello(f);
        if (pos < 0 || fread(hdr, 1, 8, f) < 8)
            break;
        uint64_t size  = mp4_be32(hdr);
        uint32_t type  = mp4_be32(hdr + 4);
        uint64_t hsize = 8;
        if (size == 1) {
            if (fread(hdr + 8, 1, 8, f) < 8)
                break;
            size  = mp4_be64(hdr + 8);
            hsize = 16;
        } else if (size == 0) {
            break;
        }
        if (size < hsize)
            break;
        uint64_t payload = size - hsize;
        if (type == MP4_BOX('m', 'o', 'o', 'v') && payload > 0 &&
            payload <= MP4_MAX_BOX) {
            unsigned char* buf = malloc(payload);
            if (buf && fread(buf, 1, payload, f) == payload) {
                mp4_parse_moov(buf, buf, payload, &movie_ts, &movie_dur,
                               &mvhd_dur_rel, &mvhd_dur_len, tracks, &ntracks);
                mp4_detect_codecs(buf, payload, codecs, sizeof(codecs));
                for (int i = 0; i < ntracks; i++)
                    if (tracks[i].is_video) {
                        vid_id          = tracks[i].id;
                        vid_ts          = tracks[i].timescale;
                        vid_default_dur = tracks[i].default_dur;
                        break;
                    }
                if (!vid_ts && ntracks > 0) {
                    vid_id          = tracks[0].id;
                    vid_ts          = tracks[0].timescale;
                    vid_default_dur = tracks[0].default_dur;
                }
            }
            free(buf);
        } else if (type == MP4_BOX('m', 'o', 'o', 'f') && payload > 0 &&
                   payload <= MP4_MAX_BOX) {
            if (init_len < 0)
                init_len = (long long)pos; /* first moof ends the init segment */
            unsigned char* buf = malloc(payload);
            if (buf && fread(buf, 1, payload, f) == payload) {
                uint64_t tfdt = 0, fragdur = 0;
                int kf = mp4_moof_video(buf, payload, vid_id, vid_default_dur,
                                        &tfdt, &fragdur);
                if (kf >= 0) {
                    uint64_t endt = tfdt + fragdur;
                    if (endt > frag_end)
                        frag_end = endt;
                    have_frag = 1;
                    if (kf == 1 && vid_ts > 0 && nkf < KF_MAX) {
                        if (nkf == capkf) {
                            size_t nc = capkf ? capkf * 2 : 256;
                            double*    nt = realloc(kt, nc * sizeof(double));
                            long long* no = realloc(ko, nc * sizeof(long long));
                            if (nt)
                                kt = nt;
                            if (no)
                                ko = no;
                            if (!nt || !no)
                                break;
                            capkf = nc;
                        }
                        kt[nkf] = (double)tfdt / (double)vid_ts;
                        ko[nkf] = (long long)pos;
                        nkf++;
                    }
                }
            }
            free(buf);
        }
        if (fseeko(f, pos + (off_t)size, SEEK_SET) != 0)
            break;
    }
    fclose(f);

    double duration = -1.0;
    if (have_frag && vid_ts > 0)
        duration = (double)frag_end / (double)vid_ts;
    else if (movie_dur > 0 && movie_ts > 0)
        duration = (double)movie_dur / (double)movie_ts;
    if (init_len < 0)
        init_len = 0;

    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n");
    FCGX_FPrintF(r->out,
                 "{\"ok\":true,\"duration\":%.3f,\"size\":%lld,\"init\":%lld,"
                 "\"codecs\":\"%s\",\"frags\":[",
                 duration > 0 ? duration : 0.0, fsize, init_len, codecs);
    for (size_t i = 0; i < nkf; i++)
        FCGX_FPrintF(r->out, "%s[%.3f,%lld]", i ? "," : "", kt[i], ko[i]);
    FCGX_FPrintF(r->out, "]}");

    free(kt);
    free(ko);
}

/* Recording segments as MediaMTX names them: recordFormat fmp4 writes .mp4,
 * mpegts writes .ts. */
static int is_recording_name(const char* name) {
    size_t len = strlen(name);
    return (len > 4 && strcasecmp(name + len - 4, ".mp4") == 0) ||
           (len > 3 && strcasecmp(name + len - 3, ".ts") == 0);
}

static void json_write_escaped(FILE* out, const char* s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\')
            fprintf(out, "\\%c", c);
        else if (c < 0x20)
            fprintf(out, "\\u%04x", c);
        else
            fputc(c, out);
    }
}

/* Recursively emit JSON objects for every recorded segment under base/rel. */
static void list_recordings(FILE* out, const char* base, const char* rel,
                            int depth, int* first) {
    if (depth > 8)
        return;
    char dirpath[PATH_MAX];
    if (rel[0])
        snprintf(dirpath, sizeof(dirpath), "%s/%s", base, rel);
    else
        snprintf(dirpath, sizeof(dirpath), "%s", base);

    DIR* d = opendir(dirpath);
    if (!d)
        return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char childrel[PATH_MAX];
        if (rel[0])
            snprintf(childrel, sizeof(childrel), "%s/%s", rel, e->d_name);
        else
            snprintf(childrel, sizeof(childrel), "%s", e->d_name);
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", base, childrel);
        struct stat st;
        if (stat(full, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            list_recordings(out, base, childrel, depth + 1, first);
        } else if (S_ISREG(st.st_mode)) {
            if (!is_recording_name(e->d_name))
                continue;
            fprintf(out, "%s{\"path\":\"", *first ? "" : ",");
            json_write_escaped(out, childrel);
            fprintf(out,
                         "\",\"size\":%lld,\"mtime\":%lld}",
                         (long long)st.st_size, (long long)st.st_mtime);
            *first = 0;
        }
    }
    closedir(d);
}

/* Directories that directly contain segments are the stream names under the
 * default recordPath layout; recursive because %path may contain slashes. */
static void streams_walk(FILE* out, const char* base, const char* rel,
                         int depth, int* first) {
    if (depth > 8)
        return;
    char dirpath[PATH_MAX];
    if (rel[0])
        snprintf(dirpath, sizeof(dirpath), "%s/%s", base, rel);
    else
        snprintf(dirpath, sizeof(dirpath), "%s", base);

    DIR* d = opendir(dirpath);
    if (!d)
        return;
    struct dirent* e;
    int has_seg = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        if (is_recording_name(e->d_name)) {
            has_seg = 1;
            break;
        }
    }
    if (has_seg && rel[0]) {
        fprintf(out, "%s\"", *first ? "" : ",");
        json_write_escaped(out, rel);
        fprintf(out, "\"");
        *first = 0;
        closedir(d);
        return;
    }
    rewinddir(d);
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char childrel[PATH_MAX];
        if (rel[0])
            snprintf(childrel, sizeof(childrel), "%s/%s", rel, e->d_name);
        else
            snprintf(childrel, sizeof(childrel), "%s", e->d_name);
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", base, childrel);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode))
            streams_walk(out, base, childrel, depth + 1, first);
    }
    closedir(d);
}

/* The list that walk() writes, as JSON. It is made in memory first: a browser that
 * reads slowly must not keep a folder on the disk open. */
static void send_list(FCGX_Request* r, void (*walk)(FILE*, const char*, const char*, int, int*)) {
    char   base[PATH_MAX];
    char*  text  = NULL;
    size_t len   = 0;
    int    first = 1;
    FILE*  f     = open_memstream(&text, &len);
    get_record_base(base, sizeof(base));
    if (f && base[0] && !disk_away(base))
        walk(f, base, "", 0, &first);
    if (!f || fclose(f) != 0) {
        free(text);
        send_json(r, "500 Internal Server Error", "{\"ok\":false,\"error\":\"out of memory\"}");
        return;
    }
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n[");
    for (size_t sent = 0; sent < len;) {
        size_t part = len - sent < 65536 ? len - sent : 65536;
        if (FCGX_PutStr(text + sent, (int)part, r->out) < 0)
            break;
        sent += part;
    }
    FCGX_FPrintF(r->out, "]");
    free(text);
}

static int hexval(int c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static void url_decode(const char* in, char* out, size_t outsz) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < outsz; i++) {
        if (in[i] == '%' && hexval((unsigned char)in[i + 1]) >= 0 &&
            hexval((unsigned char)in[i + 2]) >= 0) {
            out[o++] = (char)(hexval((unsigned char)in[i + 1]) * 16 +
                              hexval((unsigned char)in[i + 2]));
            i += 2;
        } else if (in[i] == '+') {
            out[o++] = ' ';
        } else {
            out[o++] = in[i];
        }
    }
    out[o] = '\0';
}

/* Extract and URL-decode a query-string parameter. Returns 1 if found. */
static int query_param(const char* query, const char* key, char* out, size_t outsz) {
    size_t klen = strlen(key);
    const char* p = query;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char* v   = p + klen + 1;
            const char* amp = strchr(v, '&');
            size_t vlen     = amp ? (size_t)(amp - v) : strlen(v);
            char raw[PATH_MAX];
            if (vlen >= sizeof(raw))
                vlen = sizeof(raw) - 1;
            memcpy(raw, v, vlen);
            raw[vlen] = '\0';
            url_decode(raw, out, outsz);
            return 1;
        }
        p = strchr(p, '&');
        if (p)
            p++;
    }
    return 0;
}

/* Extract a query-string parameter without URL-decoding it, for values that
 * are forwarded verbatim to the playback server. Returns 1 if found. */
static int query_param_raw(const char* query, const char* key, char* out,
                           size_t outsz) {
    size_t klen   = strlen(key);
    const char* p = query;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char* v   = p + klen + 1;
            const char* amp = strchr(v, '&');
            size_t vlen     = amp ? (size_t)(amp - v) : strlen(v);
            if (vlen >= outsz)
                vlen = outsz - 1;
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return 1;
        }
        p = strchr(p, '&');
        if (p)
            p++;
    }
    return 0;
}

/* Validate a raw (still percent-encoded) value before embedding it in the
 * upstream HTTP request line: URL-safe characters only, so the request cannot
 * be corrupted (no spaces, CR/LF, '&', '?', etc.). */
static int is_safe_rawparam(const char* s) {
    if (!*s)
        return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') || strchr("-._~%+:/", c))
            continue;
        return 0;
    }
    return 1;
}

static int write_all(int fd, const char* buf, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n <= 0)
            return -1;
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int playback_connect(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    /* Never let a wedged playback server hang a worker thread; streaming
     * reads normally return long before this. */
    struct timeval tv = {30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family      = AF_INET;
    sa.sin_port        = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr*)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

#define AWAY_JSON "{\"ok\":false,\"error\":\"The disk for the recordings is not there.\"}"

/* Connections to the playback server: it keeps the recording open until the
 * browser has all of it, which can take long. */
static pthread_mutex_t answers_lock = PTHREAD_MUTEX_INITIALIZER;
static int             answers[NUM_WORKERS]; /* fd + 1 */

static int answer_begins(int fd) {
    int slot = -1;
    pthread_mutex_lock(&answers_lock);
    for (int i = 0; i < NUM_WORKERS && slot < 0; i++)
        if (!answers[i]) {
            answers[i] = fd + 1;
            slot       = i;
        }
    pthread_mutex_unlock(&answers_lock);
    return slot;
}

static void close_answer(int fd, int slot) {
    pthread_mutex_lock(&answers_lock);
    if (slot >= 0)
        answers[slot] = 0;
    close(fd);
    pthread_mutex_unlock(&answers_lock);
}

#define CLIP_HEAD_MAX (512 * 1024)

/* The pictures of one track in the first moof: see mp4_no_empty_pictures(). */
static void mp4_lengthen_traf(unsigned char* base, const unsigned char* traf, uint64_t len) {
    const unsigned char *p = traf, *end = traf + len, *b, *tfdt = NULL;
    uint32_t             type, longer = 0;
    uint64_t             bl, tfdt_len = 0;
    while ((p = mp4_next(p, end, &type, &b, &bl))) {
        if (type == MP4_BOX('t', 'f', 'd', 't')) {
            tfdt     = b;
            tfdt_len = bl;
        } else if (type == MP4_BOX('t', 'r', 'u', 'n') && bl >= 8) {
            uint32_t flags = mp4_be32(b) & 0xffffff, count = mp4_be32(b + 4);
            uint64_t at = 8 + (flags & 0x1 ? 4 : 0) + (flags & 0x4 ? 4 : 0), step = 0;
            for (uint32_t f = 0x100; f <= 0x800; f <<= 1)
                step += flags & f ? 4 : 0;
            if (!(flags & 0x100)) /* no length of their own */
                continue;
            for (uint32_t i = 0; i < count && at + step <= bl; i++, at += step)
                if (mp4_be32(b + at) == 0) {
                    base[(b - base) + (ptrdiff_t)at + 3] = 1;
                    longer++;
                }
        }
    }
    if (!longer || !tfdt || tfdt_len < 8)
        return;
    int      wide  = tfdt[0] == 1 && tfdt_len >= 12;
    uint64_t start = wide ? mp4_be64(tfdt + 4) : mp4_be32(tfdt + 4);
    start          = start > longer ? start - longer : 0;
    for (int i = wide ? 8 : 4, at = 4 + i; i > 0; i--, start >>= 8)
        base[(tfdt - base) + --at] = (unsigned char)start;
}

/* A clip that starts between two key pictures begins with the pictures from the
 * key picture on, each with a length of 0. Firefox (162) then mostly gives up
 * with "NS_ERROR_DOM_MEDIA_OVERFLOW_ERR", with H.264 too. So they get the
 * shortest length there is, and start that much earlier: all others keep their time.
 * Returns 1 when done, 0 when more of the clip is needed first, -1 for no fMP4. */
static int mp4_no_empty_pictures(unsigned char* d, size_t len) {
    size_t at = 0;
    while (len - at >= 8) {
        uint32_t size = mp4_be32(d + at), type = mp4_be32(d + at + 4);
        if (size < 8 || type == MP4_BOX('m', 'd', 'a', 't') || (at == 0 && type != MP4_BOX('f', 't', 'y', 'p')))
            return -1;
        if (size > len - at)
            return 0;
        if (type == MP4_BOX('m', 'o', 'o', 'f')) {
            const unsigned char *p = d + at + 8, *end = d + at + size, *b;
            uint32_t             t;
            uint64_t             bl;
            while ((p = mp4_next(p, end, &t, &b, &bl)))
                if (t == MP4_BOX('t', 'r', 'a', 'f'))
                    mp4_lengthen_traf(d, b, bl);
            return 1;
        }
        at += size;
    }
    return 0;
}

/* Passes on the start of a clip, up to its first pictures. begun: what was read
 * already. Returns -1 when the browser went away. */
static int pass_on_clip_head(FCGX_Request* r, int fd, const char* begun, size_t len) {
    unsigned char* d = malloc(CLIP_HEAD_MAX);
    if (!d || len > CLIP_HEAD_MAX) {
        free(d);
        return len ? FCGX_PutStr(begun, (int)len, r->out) : 0;
    }
    memcpy(d, begun, len);
    ssize_t n;
    while (mp4_no_empty_pictures(d, len) == 0 && len < CLIP_HEAD_MAX && (n = read(fd, d + len, CLIP_HEAD_MAX - len)) > 0)
        len += (size_t)n;
    int rc = len ? FCGX_PutStr((const char*)d, (int)len, r->out) : 0;
    free(d);
    return rc;
}

/* For when the disk is about to go: MediaMTX then closes the recordings. A
 * shutdown() alone does not reach it while its answer waits for a browser that
 * reads slowly; connecting to "nothing" resets the connection, and keeps fd. */
static void stop_answers(void) {
    static const struct sockaddr nothing = {.sa_family = AF_UNSPEC};
    pthread_mutex_lock(&answers_lock);
    for (int i = 0; i < NUM_WORKERS; i++)
        if (answers[i]) {
            shutdown(answers[i] - 1, SHUT_RDWR);
            connect(answers[i] - 1, &nothing, sizeof(nothing));
        }
    pthread_mutex_unlock(&answers_lock);
}

/* Passes on what a server of MediaMTX answers, and closes fd. With dlname the
 * browser saves it under that name. slot: from answer_begins(), or -1. clip: it
 * is a clip in fMP4, see mp4_no_empty_pictures(). */
static void pass_on_answer(FCGX_Request* r, int fd, const char* dlname, int slot, int clip) {
    /* Read the response headers (and possibly the start of the body). */
    char   hdr[8192];
    size_t hlen = 0;
    char*  body = NULL;
    while (hlen < sizeof(hdr) - 1) {
        ssize_t n = read(fd, hdr + hlen, sizeof(hdr) - 1 - hlen);
        if (n <= 0)
            break;
        hlen += (size_t)n;
        hdr[hlen] = '\0';
        if ((body = strstr(hdr, "\r\n\r\n"))) {
            body += 4;
            break;
        }
    }
    if (!body) {
        close_answer(fd, slot);
        send_json(r, "502 Bad Gateway",
                  "{\"ok\":false,\"error\":\"bad answer from MediaMTX\"}");
        return;
    }
    size_t leftover = hlen - (size_t)(body - hdr);
    body[-4]        = '\0'; /* confine header parsing to the header block */

    /* Status line: "HTTP/1.x 200 OK" -> forward "200 OK". */
    char status[64]  = "200 OK";
    const char* sp   = strchr(hdr, ' ');
    if (sp) {
        sp++;
        const char* eol = strstr(sp, "\r\n");
        size_t sl       = eol ? (size_t)(eol - sp) : strlen(sp);
        if (sl >= sizeof(status))
            sl = sizeof(status) - 1;
        memcpy(status, sp, sl);
        status[sl] = '\0';
    }

    char ctype[128] = "application/octet-stream";
    for (const char* h = strstr(hdr, "\r\n"); h; h = strstr(h, "\r\n")) {
        h += 2;
        if (strncasecmp(h, "Content-Type:", 13) == 0) {
            const char* v = h + 13;
            while (*v == ' ')
                v++;
            const char* eol = strstr(v, "\r\n");
            size_t vl       = eol ? (size_t)(eol - v) : strlen(v);
            if (vl >= sizeof(ctype))
                vl = sizeof(ctype) - 1;
            memcpy(ctype, v, vl);
            ctype[vl] = '\0';
            break;
        }
    }

    FCGX_FPrintF(r->out,
                 "Status: %s\r\n"
                 "Content-Type: %s\r\n"
                 "Cache-Control: no-store\r\n",
                 status, ctype);
    if (dlname)
        FCGX_FPrintF(r->out, "Content-Disposition: attachment; filename=\"%s\"\r\n",
                     dlname);
    FCGX_FPrintF(r->out, "\r\n");

    if (clip ? pass_on_clip_head(r, fd, body, leftover) < 0
             : leftover > 0 && FCGX_PutStr(body, (int)leftover, r->out) < 0) {
        close_answer(fd, slot);
        return; /* client went away */
    }
    char    buf[65536];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        if (FCGX_PutStr(buf, (int)n, r->out) < 0)
            break;
    close_answer(fd, slot);
}

/* Proxying keeps the playback server off the network, reuses the device's admin
 * auth and avoids CORS/mixed content. HTTP/1.0 so the response is never chunked. */
static void proxy_playback(FCGX_Request* r, const char* upath,
                           const char* query, const char* dlname) {
    char base[PATH_MAX];
    get_record_base(base, sizeof(base));
    if (disk_away(base)) {
        send_json(r, "503 Service Unavailable", AWAY_JSON);
        return;
    }
    int port = playback_port();
    if (port < 0) {
        send_json(r, "200 OK",
                  "{\"ok\":false,\"error\":\"playback server disabled\"}");
        return;
    }
    int fd = playback_connect(port);
    if (fd < 0) {
        send_json(r, "200 OK",
                  "{\"ok\":false,\"error\":\"playback server unreachable\"}");
        return;
    }

    char req[2048];
    int m = snprintf(req, sizeof(req),
                     "GET %s?%s HTTP/1.0\r\n"
                     "Host: 127.0.0.1\r\n"
                     "Connection: close\r\n\r\n",
                     upath, query);
    if (m < 0 || m >= (int)sizeof(req) || write_all(fd, req, (size_t)m) != 0) {
        close(fd);
        send_json(r, "502 Bad Gateway",
                  "{\"ok\":false,\"error\":\"playback request failed\"}");
        return;
    }

    int slot = answer_begins(fd);
    pass_on_answer(r, fd, dlname, slot, strstr(query, "&format=fmp4") != NULL);
}

/* Build a safe download filename from the (decoded) stream path and start
 * time, e.g. "cam1_2026-07-02T14-30-00Z.mp4". */
static void clip_filename(const char* path, const char* start, char* out,
                          size_t outsz) {
    size_t o = 0;
    const char* parts[2] = {path, start};
    for (int i = 0; i < 2; i++) {
        if (i && o + 1 < outsz - 5)
            out[o++] = '_';
        for (const char* p = parts[i]; *p && o + 1 < outsz - 5; p++) {
            unsigned char c = (unsigned char)*p;
            int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                     (c >= 'A' && c <= 'Z') || c == '-' || c == '.';
            out[o++] = ok ? (char)c : '-';
        }
    }
    snprintf(out + o, outsz - o, ".mp4");
}

/* GET action=timeline&path=<name>[&start=..&end=..]: recorded timespans. */
static void handle_timeline(FCGX_Request* r, const char* query) {
    char path[512], start[128], end[128], q[1024];
    if (!query_param_raw(query, "path", path, sizeof(path)) ||
        !is_safe_rawparam(path)) {
        send_json(r, "400 Bad Request", "{\"ok\":false,\"error\":\"bad path\"}");
        return;
    }
    if (!query_param_raw(query, "start", start, sizeof(start)) ||
        !is_safe_rawparam(start))
        start[0] = '\0';
    if (!query_param_raw(query, "end", end, sizeof(end)) ||
        !is_safe_rawparam(end))
        end[0] = '\0';
    snprintf(q, sizeof(q), "path=%s%s%s%s%s", path,
             start[0] ? "&start=" : "", start,
             end[0] ? "&end=" : "", end);
    proxy_playback(r, "/list", q, NULL);
}

/* GET action=clip&path=..&start=..&duration=..[&format=..][&download=1]:
 * footage for an arbitrary time window, stitched across segment files by the
 * playback server. */
static void handle_clip(FCGX_Request* r, const char* query) {
    char path[512], start[128], dur[64], fmt[16], q[1024];
    if (!query_param_raw(query, "path", path, sizeof(path)) ||
        !is_safe_rawparam(path) ||
        !query_param_raw(query, "start", start, sizeof(start)) ||
        !is_safe_rawparam(start) ||
        !query_param_raw(query, "duration", dur, sizeof(dur)) ||
        !is_safe_rawparam(dur)) {
        send_json(r, "400 Bad Request",
                  "{\"ok\":false,\"error\":\"need path, start, duration\"}");
        return;
    }
    if (!query_param_raw(query, "format", fmt, sizeof(fmt)) ||
        (strcmp(fmt, "mp4") != 0 && strcmp(fmt, "fmp4") != 0))
        snprintf(fmt, sizeof(fmt), "fmp4");
    snprintf(q, sizeof(q), "path=%s&start=%s&duration=%s&format=%s", path,
             start, dur, fmt);

    char  flag[8], dlname[512];
    char* dl = NULL;
    if (query_param_raw(query, "download", flag, sizeof(flag))) {
        char dpath[512], dstart[128];
        url_decode(path, dpath, sizeof(dpath));
        url_decode(start, dstart, sizeof(dstart));
        clip_filename(dpath, dstart, dlname, sizeof(dlname));
        dl = dlname;
    }
    static atomic_int clips;
    if (atomic_fetch_add(&clips, 1) < CLIPS_MAX)
        proxy_playback(r, "/get", q, dl);
    else
        send_json(r, "503 Service Unavailable",
                  "{\"ok\":false,\"busy\":true,\"error\":\"Too many recordings are being watched or saved at the same time.\"}");
    atomic_fetch_sub(&clips, 1);
}

/* POST action=whep&path=<name>: starts live video in the browser. The body is the
 * browser's WebRTC offer (SDP), the answer is MediaMTX's. Only this goes through
 * here: the video itself goes from MediaMTX to the browser, always encrypted, so it
 * also plays on a page that was opened over HTTPS. */
static void handle_whep(FCGX_Request* r, const char* query) {
    static atomic_int starting;
    char              path[512], v[256], head[1024];
    if (!query_param_raw(query, "path", path, sizeof(path)) || !is_safe_rawparam(path) || path[0] == '/' || strstr(path, "..")) {
        send_error(r, "400 Bad Request", "bad path");
        return;
    }
    char* offer = read_body(r, OFFER_MAX);
    if (!offer) {
        send_error(r, "400 Bad Request", "bad offer");
        return;
    }
    conf_scalar("webrtc", v, sizeof(v));
    int off = v[0] && !truthy(v); /* on unless turned off */
    conf_scalar("webrtcEncryption", v, sizeof(v));
    int encrypted = truthy(v);
    conf_scalar("webrtcAddress", v, sizeof(v));
    const char* colon = strrchr(v, ':');
    long        port  = colon ? atol(colon + 1) : WEBRTC_PORT_DEFAULT;
    if (off || encrypted || port <= 0 || port > 65535) {
        free(offer);
        send_error(r, "409 Conflict", off ? "WebRTC is turned off in the configuration." : "This page cannot start video while webrtcEncryption is on.");
        return;
    }
    if (atomic_fetch_add(&starting, 1) >= WHEP_MAX) {
        send_error(r, "503 Service Unavailable", "busy");
    } else {
        int fd = playback_connect((int)port);
        int n  = snprintf(head,
                         sizeof(head),
                         "POST /%s/whep HTTP/1.0\r\n"
                         "Host: 127.0.0.1\r\n"
                         "Content-Type: application/sdp\r\n"
                         "Content-Length: %zu\r\n"
                         "Connection: close\r\n\r\n",
                         path,
                         strlen(offer));
        if (fd < 0) {
            send_error(r, "502 Bad Gateway", "MediaMTX does not answer.");
        } else if (n < 0 || n >= (int)sizeof(head) || write_all(fd, head, (size_t)n) != 0 || write_all(fd, offer, strlen(offer)) != 0) {
            close(fd);
            send_error(r, "502 Bad Gateway", "MediaMTX does not answer.");
        } else {
            pass_on_answer(r, fd, NULL, -1, 0);
        }
    }
    atomic_fetch_sub(&starting, 1);
    free(offer);
}

/* Plain Range byte server: MSE issues many small Range requests, so no per-request
 * parsing. resolve_recording() confines the path to the recordings base (realpath). */
static void send_recording(FCGX_Request* r, const char* base, const char* file) {
    char realfull[PATH_MAX];
    if (resolve_recording(r, base, file, realfull) != 0)
        return;

    FILE* f = fopen(realfull, "rb");
    if (!f) {
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(f);
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    long long total = (long long)st.st_size;
    long long start = 0, end = total - 1;
    int partial = 0;

    const char* range = FCGX_GetParam("HTTP_RANGE", r->envp);
    if (range && strncmp(range, "bytes=", 6) == 0) {
        const char* s    = range + 6;
        const char* dash = strchr(s, '-');
        long long rs     = (*s != '-') ? atoll(s) : -1;
        long long re     = (dash && *(dash + 1)) ? atoll(dash + 1) : -1;
        if (rs < 0 && re >= 0) {
            start = total - re;
            if (start < 0)
                start = 0;
            end = total - 1;
        } else {
            start = rs < 0 ? 0 : rs;
            end   = re < 0 ? total - 1 : re;
        }
        if (end >= total)
            end = total - 1;
        if (total == 0 || start > end || start >= total) {
            FCGX_FPrintF(r->out,
                         "Status: 416 Range Not Satisfiable\r\n"
                         "Content-Range: bytes */%lld\r\n\r\n",
                         total);
            fclose(f);
            return;
        }
        partial = 1;
    }

    long long length = end - start + 1;
    size_t     flen  = strlen(file);
    const char* ctype =
        (flen > 3 && strcasecmp(file + flen - 3, ".ts") == 0) ? "video/mp2t"
                                                              : "video/mp4";
    if (partial) {
        FCGX_FPrintF(r->out,
                     "Status: 206 Partial Content\r\n"
                     "Content-Type: %s\r\n"
                     "Accept-Ranges: bytes\r\n"
                     "Content-Range: bytes %lld-%lld/%lld\r\n"
                     "Content-Length: %lld\r\n"
                     "Cache-Control: no-store\r\n\r\n",
                     ctype, start, end, total, length);
    } else {
        FCGX_FPrintF(r->out,
                     "Content-Type: %s\r\n"
                     "Accept-Ranges: bytes\r\n"
                     "Content-Length: %lld\r\n"
                     "Cache-Control: no-store\r\n\r\n",
                     ctype, length);
    }

    fclose(f);

    /* Opened again for each part: a browser that reads slowly must not keep the
     * disk from being unmounted. */
    char buf[65536];
    long long remaining = length;
    while (remaining > 0) {
        size_t  want = remaining > (long long)sizeof(buf) ? sizeof(buf) : (size_t)remaining;
        int     fd   = disk_away(realfull) ? -1 : open(realfull, O_RDONLY | O_CLOEXEC);
        ssize_t n    = fd >= 0 ? pread(fd, buf, want, (off_t)(end + 1 - remaining)) : -1;
        if (fd >= 0)
            close(fd);
        if (n <= 0)
            break;
        if (FCGX_PutStr(buf, (int)n, r->out) < 0)
            break; /* client disconnected (e.g. MSE aborted the range) */
        remaining -= n;
    }
}

/* resolve_recording() confines the path to the recordings base, same as playback. */
static void delete_recording(FCGX_Request* r, const char* base, const char* file) {
    char realfull[PATH_MAX];
    if (resolve_recording(r, base, file, realfull) != 0)
        return;
    struct stat st;
    if (stat(realfull, &st) != 0 || !S_ISREG(st.st_mode)) {
        send_json(r, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
        return;
    }
    if (unlink(realfull) != 0) {
        syslog(LOG_ERR, "delete %s failed: %s", realfull, strerror(errno));
        send_json(r, "500 Internal Server Error",
                  "{\"ok\":false,\"error\":\"delete failed\"}");
        return;
    }
    send_json(r, "200 OK", "{\"ok\":true,\"action\":\"delete\"}");
}

/* --- Cameras page ------------------------------------------------------------ */

static pthread_mutex_t cameras_lock = PTHREAD_MUTEX_INITIALIZER;

/* A file as text, to free. NULL when it cannot be read or is larger than max. */
static char* read_file(const char* path, size_t max) {
    FILE* f = fopen(path, "rb");
    if (!f)
        return NULL;
    char*  text = malloc(max + 1);
    size_t n    = text ? fread(text, 1, max + 1, f) : 0;
    int    ok   = text && !ferror(f) && n <= max;
    fclose(f);
    if (!ok || memchr(text, '\0', n)) {
        free(text);
        return NULL;
    }
    text[n] = '\0';
    return text;
}

/* Changes with every save, whoever makes it: each is a new file. */
static void config_version(char* out, size_t outsz) {
    struct stat st;
    if (stat(CONF_FILE, &st) != 0)
        memset(&st, 0, sizeof(st));
    snprintf(out,
             outsz,
             "%lld-%ld-%llu-%lld",
             (long long)st.st_mtim.tv_sec,
             (long)st.st_mtim.tv_nsec,
             (unsigned long long)st.st_ino,
             (long long)st.st_size);
}

static void send_error(FCGX_Request* r, const char* status, const char* msg);

/* mediamtx.yml for the All settings page, without its secrets. */
static void send_settings(FCGX_Request* r) {
    char version[128];
    int  line = 0;
    pthread_mutex_lock(&config_lock);
    char* text = read_file(CONF_FILE, SETTINGS_MAX);
    config_version(version, sizeof(version));
    pthread_mutex_unlock(&config_lock);
    if (!text) {
        send_error(r, "500 Internal Server Error", "Cannot read mediamtx.yml, or it is too large for this page.");
        return;
    }
    char* hidden = secrets_hide(text, &line);
    free(text);
    if (!hidden) {
        char msg[160];
        snprintf(msg,
                 sizeof(msg),
                 "Line %d of mediamtx.yml has a password or key written in a way this page cannot hide.",
                 line);
        send_error(r, "409 Conflict", line ? msg : "Out of memory.");
        return;
    }
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"version\":\"%s\",\"text\":\"",
                 version);
    json_puts_escaped(r->out, hidden);
    FCGX_FPrintF(r->out, "\"}");
    free(hidden);
}

/* The request body, to free. NULL when it is larger than max, was cut off on the
 * way (what arrived could still look complete), or memory is out. */
static char* read_body(FCGX_Request* r, size_t max) {
    const char* cl   = FCGX_GetParam("CONTENT_LENGTH", r->envp);
    char*       body = malloc(max + 1);
    size_t      len  = 0;
    int         n;
    while (body && len <= max && (n = FCGX_GetStr(body + len, (int)(max + 1 - len), r->in)) > 0)
        len += (size_t)n;
    if (body && (len > max || !cl || strtoull(cl, NULL, 10) != len || memchr(body, '\0', len))) {
        free(body);
        return NULL;
    }
    if (body)
        body[len] = '\0';
    return body;
}

/* Saves what the All settings page sends. NULL when it is saved, else what is
 * wrong, in msg or a constant; *status is the HTTP status for it. */
static const char* save_settings(const char* edited, const char* version, int tid, char* msg, size_t msgsz, const char** status) {
    char now[128], tmppath[PATH_MAX];
    *status = "409 Conflict";
    config_version(now, sizeof(now));
    if (strcmp(now, version) != 0)
        return "The configuration was changed by someone else in the meantime. Reload the page and make the change again.";
    char* current = read_file(CONF_FILE, SETTINGS_MAX);
    char* text    = current ? secrets_restore(edited, current) : NULL;
    if (!text) {
        free(current);
        return "A saved password or key could not be put back. Reload the page and make the change again.";
    }
    snprintf(tmppath, sizeof(tmppath), TMP_FILE ".%d", tid);
    FILE* f  = fopen(tmppath, "wb");
    int   ok = f && fputs(text, f) >= 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (f)
        ok = fclose(f) == 0 && ok;
    int rc = ok ? install_config(tmppath, msg, msgsz) : -1;
    secrets_blank(msg, text);
    free(text);
    free(current);
    if (rc == 0)
        return NULL;
    *status = rc == -1 ? "500 Internal Server Error" : "400 Bad Request";
    if (rc == -3)
        return msg;
    return rc == -2 ? "This is not a MediaMTX configuration." : "Cannot save mediamtx.yml.";
}

static void handle_settings_save(FCGX_Request* r, const char* query, int tid) {
    char  msg[CHECK_MSG_MAX] = "", version[128];
    char* edited             = read_body(r, SETTINGS_MAX);
    if (!edited || !query_param(query, "version", version, sizeof(version))) {
        free(edited);
        send_error(r, "400 Bad Request", "The configuration did not arrive whole, or is too large for this page. Nothing was saved.");
        return;
    }
    const char* status;
    pthread_mutex_lock(&config_lock);
    const char* err = save_settings(edited, version, tid, msg, sizeof(msg), &status);
    config_version(version, sizeof(version));
    pthread_mutex_unlock(&config_lock);
    free(edited);
    if (err) {
        send_error(r, status, err);
        return;
    }
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"version\":\"%s\"}",
                 version);
}

/* What the Control API says about every path, as JSON to free, or NULL when it
 * does not answer (turned off, encrypted, or not started yet). One request for
 * all: MediaMTX logs an error for each path it is asked for and does not have. */
static char* fetch_paths(int port) {
    static const char req[] = "GET /v3/paths/list?itemsPerPage=1000 HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n";
    const size_t      max   = 1024 * 1024;
    char*             buf   = malloc(max);
    int               fd    = buf && port > 0 ? playback_connect(port) : -1;
    size_t            len   = 0;
    if (fd >= 0) {
        ssize_t n;
        if (write_all(fd, req, sizeof(req) - 1) == 0)
            while (len < max - 1 && (n = read(fd, buf + len, max - 1 - len)) > 0)
                len += (size_t)n;
        close(fd);
    }
    if (len > 0)
        buf[len] = '\0';
    if (len == 0 || !strstr(buf, "\"items\":")) {
        free(buf);
        return NULL;
    }
    return buf;
}

/* 1 when the path has video now. "ready" follows "name" in each item. */
static int path_ready(const char* paths, const char* name) {
    char key[512];
    snprintf(key, sizeof(key), "\"name\":\"%s\"", name);
    const char* item = strstr(paths, key);
    const char* next = item ? strstr(item + 1, "\"name\":\"") : NULL;
    const char* yes  = item ? strstr(item, "\"ready\":true") : NULL;
    return yes && (!next || yes < next);
}

/* Port of the Control API when it can be asked over plain HTTP, else -1. */
static int api_port(void) {
    char v[256];
    conf_scalar("api", v, sizeof(v));
    if (!truthy(v))
        return -1;
    conf_scalar("apiEncryption", v, sizeof(v));
    if (truthy(v))
        return -1;
    conf_scalar("apiAddress", v, sizeof(v));
    const char* c    = strrchr(v, ':');
    long        port = c ? atol(c + 1) : 9997;
    return port > 0 && port <= 65535 ? (int)port : -1;
}

/* 1 when the file was changed after MediaMTX last started. */
static int newer_than_start(const char* path) {
    struct stat file, pid;
    if (stat(path, &file) != 0)
        return 0;
    if (stat(PID_FILE, &pid) != 0)
        return 1;
    return file.st_mtim.tv_sec != pid.st_mtim.tv_sec ? file.st_mtim.tv_sec > pid.st_mtim.tv_sec
                                                     : file.st_mtim.tv_nsec > pid.st_mtim.tv_nsec;
}

static int cameras_pending(void) {
    return newer_than_start(CAMERAS_FILE) || newer_than_start(STORAGE_FILE);
}

static const char* storage_state(const char* base, char* folder, size_t foldersz);

static int viewers_allowed(void) {
    return access(VIEWERS_FILE, F_OK) == 0;
}

/* The mounted disks, and what was chosen. */
static void put_storage(FCGX_Request* r) {
    char      yaml[PATH_MAX];
    storage_t storage;
    int       saved = storage_load(STORAGE_FILE, &storage);
    get_yaml_record_base(yaml, sizeof(yaml));
    FCGX_FPrintF(r->out,
                 "\"storage\":{\"saved\":%s,\"area\":\"%s\",\"days\":%d,\"yamlPath\":\"",
                 saved ? "true" : "false",
                 storage.area,
                 storage.days);
    json_puts_escaped(r->out, yaml);
    FCGX_FPrintF(r->out, "\",\"areas\":[");
    DIR* d     = opendir(STORAGE_AREAS_DIR);
    int  first = 1;
    for (struct dirent* e; d && (e = readdir(d));) {
        struct statvfs vfs;
        storage_t      valid;
        if (e->d_name[0] == '.' || storage_from_form(e->d_name, "0", &valid) || !disk_mounted(e->d_name, &vfs))
            continue;
        FCGX_FPrintF(r->out,
                     "%s{\"name\":\"%s\",\"total\":%llu,\"free\":%llu}",
                     first ? "" : ",",
                     e->d_name,
                     (unsigned long long)vfs.f_blocks * vfs.f_frsize,
                     (unsigned long long)vfs.f_bavail * vfs.f_frsize);
        first = 0;
    }
    if (d)
        closedir(d);
    FCGX_FPrintF(r->out, "]}");
}

struct yaml_ready {
    FCGX_Request* r;
    const char*   paths;
    int           first;
};

static void put_yaml_ready(const char* name, void* arg) {
    struct yaml_ready* y = arg;
    FCGX_PutStr(y->first ? "\"" : ",\"", y->first ? 1 : 2, y->r->out);
    json_puts_escaped(y->r->out, name);
    FCGX_FPrintF(y->r->out, "\":%s", !y->paths ? "null" : path_ready(y->paths, name) ? "true" : "false");
    y->first = 0;
}

/* The list without passwords: only whether one is set. Of the paths in
 * mediamtx.yml only whether they have video: the page reads the rest there. */
static void send_cameras(FCGX_Request* r) {
    camera_t* cams = calloc(CAMERAS_MAX, sizeof(*cams));
    int       n    = -1;
    if (cams) {
        pthread_mutex_lock(&cameras_lock);
        n = cameras_load(CAMERAS_FILE, cams, CAMERAS_MAX);
        pthread_mutex_unlock(&cameras_lock);
    }
    if (n < 0) {
        free(cams);
        send_json(r, "500 Internal Server Error", "{\"ok\":false,\"error\":\"cannot read the camera list\"}");
        return;
    }
    char* paths = fetch_paths(api_port());
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"max\":%d,\"pending\":%s,\"viewers\":%s,",
                 CAMERAS_MAX,
                 cameras_pending() ? "true" : "false",
                 viewers_allowed() ? "true" : "false");
    put_storage(r);
    FCGX_FPrintF(r->out, ",\"cameras\":[");
    for (int i = 0; i < n; i++) {
        const camera_t* c = &cams[i];
        char            user[sizeof(c->user)];
        camera_decode(c->user, user, sizeof(user));
        FCGX_FPrintF(r->out, "%s{\"name\":\"%s\",\"host\":\"%s\",\"user\":\"", i ? "," : "", c->name, c->host);
        json_puts_escaped(r->out, user);
        FCGX_FPrintF(r->out,
                     "\",\"hasPassword\":%s,\"codec\":\"%s\",\"fps\":%d,\"audio\":%s,\"record\":%s,\"inYaml\":%s,\"ready\":%s}",
                     *c->pass ? "true" : "false",
                     c->codec,
                     c->fps,
                     c->audio ? "true" : "false",
                     c->record ? "true" : "false",
                     yaml_has_path(CONF_FILE, c->name) ? "true" : "false",
                     !paths ? "null" : path_ready(paths, c->name) ? "true" : "false");
    }
    struct yaml_ready y = {r, paths, 1};
    FCGX_FPrintF(r->out, "],\"yaml\":{");
    yaml_paths(CONF_FILE, put_yaml_ready, &y);
    FCGX_FPrintF(r->out, "}}");
    free(paths);
    free(cams);
}

static void send_error(FCGX_Request* r, const char* status, const char* msg) {
    FCGX_FPrintF(r->out,
                 "Status: %s\r\n"
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":false,\"error\":\"",
                 status);
    json_puts_escaped(r->out, msg);
    FCGX_FPrintF(r->out, "\"}");
}

/* A form field of the body, "" when absent. A value that does not fit is cut to
 * outsz - 1, which is above every limit camera_from_form checks. */
static const char* form_field(const char* body, const char* key, char* out, size_t outsz) {
    if (!query_param(body, key, out, outsz))
        out[0] = '\0';
    return out;
}

/* 0 only when the folder of a camera is there to look at and has no recording. */
static int may_have_recordings(const char* base, const char* name) {
    char folder[256], dir[PATH_MAX + CAMERA_NAME_MAX + 2];
    int  found = 0;
    if (!base[0] || strcmp(storage_state(base, folder, sizeof(folder)), "missing") == 0)
        return 1;
    snprintf(dir, sizeof(dir), "%s/%s", base, name);
    DIR* d = opendir(dir);
    if (!d)
        return errno != ENOENT;
    for (struct dirent* e; !found && (e = readdir(d));)
        found = is_recording_name(e->d_name);
    closedir(d);
    return found;
}

/* Adds a name to the removed cameras, or takes it away. Names whose recordings
 * are gone are dropped only when the list is full: they may be on a disk that is
 * not the chosen one now. Returns NULL, or what is wrong. */
static const char* change_removed(const char* name, int add) {
    char (*names)[CAMERA_NAME_MAX + 1] = calloc(REMOVED_MAX + 1, sizeof(*names));
    char        base[PATH_MAX];
    const char* err = NULL;
    int         n   = names ? names_load(REMOVED_FILE, names, REMOVED_MAX) : -1;
    int         kept = 0;
    get_camera_base(base, sizeof(base));
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], name) != 0 && (!add || n < REMOVED_MAX || may_have_recordings(base, names[i])))
            memmove(names[kept++], names[i], sizeof(*names));
    if (n >= 0 && add)
        snprintf(names[kept++], sizeof(*names), "%s", name);
    if (kept > REMOVED_MAX)
        err = "Too many removed cameras still have recordings. Delete some of them on the Recordings page first.";
    else if (n < 0 || names_save(REMOVED_FILE, names, kept) != 0)
        err = "Cannot save the list of removed cameras.";
    free(names);
    return err;
}

/* Changes the list under the lock. Returns NULL, or what is wrong. */
static const char* change_camera(const char* body, int del) {
    char name[64], host[512], user[1024], pass[1024], codec[16], fps[16], audio[8], record[8];
    const camera_form_t form = {
        .name   = form_field(body, "name", name, sizeof(name)),
        .host   = form_field(body, "host", host, sizeof(host)),
        .user   = form_field(body, "user", user, sizeof(user)),
        .pass   = form_field(body, "password", pass, sizeof(pass)),
        .codec  = form_field(body, "codec", codec, sizeof(codec)),
        .fps    = form_field(body, "fps", fps, sizeof(fps)),
        .audio  = form_field(body, "audio", audio, sizeof(audio)),
        .record = form_field(body, "record", record, sizeof(record)),
    };
    char mode[8];
    int  adding = strcmp(form_field(body, "mode", mode, sizeof(mode)), "add") == 0;

    camera_t* cams = calloc(CAMERAS_MAX + 1, sizeof(*cams));
    if (!cams)
        return "Out of memory.";
    char        base[PATH_MAX];
    const char* err = NULL;
    int         n   = cameras_load(CAMERAS_FILE, cams, CAMERAS_MAX);
    int         at  = n > 0 ? cameras_find(cams, n, name) : -1;
    int         recorded = 0;
    camera_t    cam;
    if (n < 0)
        err = "Cannot read the camera list.";
    else if (at < 0 && (del || !adding))
        err = "There is no camera with this name.";
    else if (at >= 0 && adding)
        err = "There is already a camera with this name.";
    else if (del) {
        recorded = cams[at].record;
        memmove(&cams[at], &cams[at + 1], (size_t)(n - at) * sizeof(*cams));
        n--;
    } else if ((err = camera_from_form(&form, at >= 0 ? &cams[at] : NULL, &cam)) == NULL) {
        if (adding && yaml_has_path(CONF_FILE, name))
            err = "The configuration already has a path with this name.";
        else if (adding && n == CAMERAS_MAX)
            err = "The list is full.";
        else if (cam.record && (get_camera_base(base, sizeof(base)), !base[0]))
            err = "Choose where to record first, under Recording storage.";
        else
            cams[adding ? n++ : at] = cam;
    }
    if (!err && del) { /* before the camera goes, so its recordings are never without a path */
        get_camera_base(base, sizeof(base));
        if (recorded || may_have_recordings(base, name))
            err = change_removed(name, 1);
    }
    if (!err && cameras_save(CAMERAS_FILE, cams, n) != 0) {
        syslog(LOG_ERR, "cannot save %s: %s", CAMERAS_FILE, strerror(errno));
        err = "Cannot save the camera list.";
    }
    if (!err && adding && change_removed(name, 0))
        syslog(LOG_WARNING, "cannot update %s", REMOVED_FILE); /* the camera goes first anyway */
    free(cams);
    return err;
}

static const char* change_storage(const char* body) {
    char           area[128], days[16], base[PATH_MAX];
    storage_t      storage;
    struct statvfs vfs;
    const char*    err = storage_from_form(form_field(body, "area", area, sizeof(area)),
                                        form_field(body, "days", days, sizeof(days)),
                                        &storage);
    if (err)
        return err;
    get_yaml_record_base(base, sizeof(base));
    if (!*storage.area && !base[0])
        return "Choose a disk from the list.";
    if (*storage.area && !disk_mounted(storage.area, &vfs))
        return "This disk is not mounted.";
    if (storage_save(STORAGE_FILE, &storage) != 0) {
        syslog(LOG_ERR, "cannot save %s: %s", STORAGE_FILE, strerror(errno));
        return "Cannot save the storage settings.";
    }
    return NULL;
}

enum change { CAMERA_SAVE, CAMERA_DELETE, STORAGE_SAVE };

static void handle_camera_change(FCGX_Request* r, enum change change) {
    char* body = read_body(r, 8191);
    if (!body) {
        send_error(r, "400 Bad Request", "The form did not arrive whole, or is too long. Nothing was saved.");
        return;
    }
    pthread_mutex_lock(&cameras_lock);
    const char* err = change == STORAGE_SAVE ? change_storage(body) : change_camera(body, change == CAMERA_DELETE);
    pthread_mutex_unlock(&cameras_lock);
    free(body);
    if (err)
        send_error(r, "400 Bad Request", err);
    else
        send_json(r, "200 OK", "{\"ok\":true}");
}

/* POST action=viewers, on=1 or 0: whether viewer accounts may use view.cgi. */
static void handle_viewers(FCGX_Request* r) {
    char* body = read_body(r, 64);
    char  on[4];
    int   ok = body && query_param(body, "on", on, sizeof(on)) && (!strcmp(on, "1") || !strcmp(on, "0"));
    free(body);
    if (!ok) {
        send_error(r, "400 Bad Request", "on must be 1 or 0.");
        return;
    }
    if (on[0] == '1') {
        FILE* f = fopen(VIEWERS_FILE, "w");
        ok      = f && fclose(f) == 0;
    } else {
        ok = unlink(VIEWERS_FILE) == 0 || errno == ENOENT;
    }
    if (ok)
        send_json(r, "200 OK", "{\"ok\":true}");
    else
        send_error(r, "500 Internal Server Error", "Cannot save this.");
}

/* 1 when the folder is on one of the disks in NOREC_FILE. */
static int must_not_record(const char* folder) {
    char  area[STORAGE_AREA_NAME_MAX + 1], line[STORAGE_AREA_NAME_MAX + 2];
    int   found = 0;
    FILE* f     = disk_of_path(folder, area, sizeof(area)) ? fopen(NOREC_FILE, "r") : NULL;
    if (!f)
        return 0;
    while (!found && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = '\0';
        found = strcmp(line, area) == 0;
    }
    fclose(f);
    return found;
}

/* Where a path of mediamtx.yml is recorded: its own recordPath, or that of all. */
static void path_folder(const char* name, const char* all, char* out, size_t outsz) {
    if (!yaml_setting(CONF_FILE, name, "recordPath", out, outsz) || !out[0])
        snprintf(out, outsz, "%s", all);
    record_folder(out);
}

struct record_env {
    FILE*       out;
    const char* all;          /* the folder of pathDefaults */
    int         defaults_off; /* recording was on there, and is turned off */
};

/* A variable can only name a path of lowercase letters and digits. */
static void put_path_record(const char* name, void* arg) {
    const struct record_env* e = arg;
    char                     folder[PATH_MAX], own[16];
    const char*              record = NULL;
    if (!*name || name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789")])
        return;
    path_folder(name, e->all, folder, sizeof(folder));
    if (must_not_record(folder))
        record = "no";
    else if (e->defaults_off && (!yaml_setting(CONF_FILE, name, "record", own, sizeof(own)) || !own[0]))
        record = "yes"; /* it follows pathDefaults, but is on another disk */
    if (!record)
        return;
    fprintf(e->out, "MTX_PATHS_");
    for (; *name; name++)
        fputc(toupper((unsigned char)*name), e->out);
    fprintf(e->out, "_RECORD=%s\n", record);
}

/* The variables of the cameras, one per line. -1 when the list cannot be read. */
static int put_camera_env(FILE* out) {
    camera_t* cams = calloc(CAMERAS_MAX, sizeof(*cams));
    int       n    = cams ? cameras_load(CAMERAS_FILE, cams, CAMERAS_MAX) : -1;
    char      base[PATH_MAX];
    storage_t storage;
    int       saved = storage_load(STORAGE_FILE, &storage);
    get_yaml_record_base(base, sizeof(base));
    if (access(NOREC_FILE, F_OK) == 0) {
        char all[PATH_MAX], folder[PATH_MAX], on[16] = "";
        get_camera_base(all, sizeof(all));
        for (int i = 0; i < n; i++) {
            path_folder(cams[i].name, all, folder, sizeof(folder));
            if (must_not_record(folder))
                cams[i].record = 0;
        }
        struct record_env e = {out, base, 0};
        if (must_not_record(base)) {
            yaml_setting(CONF_FILE, "", "record", on, sizeof(on));
            e.defaults_off = !strcasecmp(on, "yes") || !strcasecmp(on, "true") || !strcasecmp(on, "on");
            fprintf(out, "MTX_PATHDEFAULTS_RECORD=no\n");
        }
        yaml_paths(CONF_FILE, put_path_record, &e);
    }
    if (n > 0)
        cameras_print_env(out, cams, n, saved ? &storage : NULL, base[0] != '\0');
    char (*names)[CAMERA_NAME_MAX + 1] = calloc(REMOVED_MAX, sizeof(*names));
    int gone = names && n >= 0 ? names_load(REMOVED_FILE, names, REMOVED_MAX) : 0;
    for (int i = 0; i < gone; i++)
        if (cameras_find(cams, n, names[i]) < 0 && !yaml_has_path(CONF_FILE, names[i]))
            cameras_print_removed(out, &names[i], 1, saved ? &storage : NULL, base[0] != '\0');
    free(names);
    free(cams);
    return n < 0 ? -1 : 0;
}

/* The same as text, to free. */
static char* camera_env(void) {
    char*  text = NULL;
    size_t len  = 0;
    FILE*  f    = open_memstream(&text, &len);
    if (!f)
        return NULL;
    pthread_mutex_lock(&cameras_lock);
    put_camera_env(f);
    pthread_mutex_unlock(&cameras_lock);
    return fclose(f) == 0 ? text : (free(text), NULL);
}

/* --- Which days have recordings ------------------------------------------------- */

#define RANGE_UNIT 900 /* seconds; every time zone's midnight falls on one */

struct ranges {
    long long (*items)[2];
    size_t count, room;
};

/* When a segment starts, by its file name (2026-06-30_14-30-00-000000, with or
 * without the time zone behind it), in the device's time. -1 without a date. */
static long long segment_start(const char* name) {
    struct tm t = {0};
    int       used = 0;
    for (; *name; name++)
        if (sscanf(name, "%4d-%2d-%2d%*1[_T]%2d-%2d-%2d%n", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec, &used) == 6 &&
            t.tm_year >= 1970)
            break;
    if (!*name)
        return -1;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst       = -1;
    const char* zone = name + used;
    if ((*zone == '-' || *zone == '_') && strspn(zone + 1, "0123456789") == 6) /* microseconds */
        zone += 7;
    zone += *zone == '_';
    char sign[2];
    int  hours, minutes;
    if (*zone == 'Z')
        return timegm(&t);
    if (sscanf(zone, "%1[+-]%2d%2d", sign, &hours, &minutes) == 3)
        return timegm(&t) - (*sign == '-' ? -1 : 1) * (hours * 3600LL + minutes * 60LL);
    return mktime(&t);
}

static int compare_ranges(const void* a, const void* b) {
    long long x = **(const long long(*)[2])a, y = **(const long long(*)[2])b;
    return (x > y) - (x < y);
}

/* The quarter hours a file covers, from its name to its last change. */
static void add_range(struct ranges* list, const char* name, long long mtime) {
    long long start = segment_start(name);
    if (start < 0 || start > mtime || mtime - start > 2 * 86400)
        start = mtime;
    if (list->count == list->room) {
        size_t room  = list->room ? list->room * 2 : 256;
        void*  items = realloc(list->items, room * sizeof(*list->items));
        if (!items)
            return;
        list->items = items;
        list->room  = room;
    }
    list->items[list->count][0]   = start / RANGE_UNIT;
    list->items[list->count++][1] = mtime / RANGE_UNIT + 1;
}

/* Sorts, and joins what touches. */
static void join_ranges(struct ranges* list) {
    size_t n = 0;
    if (list->count)
        qsort(list->items, list->count, sizeof(*list->items), compare_ranges);
    for (size_t i = 0; i < list->count; i++) {
        if (n && list->items[i][0] <= list->items[n - 1][1]) {
            if (list->items[i][1] > list->items[n - 1][1])
                list->items[n - 1][1] = list->items[i][1];
        } else {
            memmove(list->items[n++], list->items[i], sizeof(*list->items));
        }
    }
    list->count = n;
}

/* The state of the disk in one word, and the name of the folder in it that cannot
 * be written. No full path: viewers see it. */
static const char* storage_state(const char* base, char* folder, size_t foldersz) {
    struct statvfs vfs;
    size_t         n = strlen(STORAGE_AREAS_DIR "/");
    folder[0]        = '\0';
    if (!base[0])
        return "none";
    if (strncmp(base, STORAGE_AREAS_DIR "/", n) == 0) {
        char area[128];
        snprintf(area, sizeof(area), "%.*s", (int)strcspn(base + n, "/"), base + n);
        if (disk_away(base) || !disk_mounted(area, &vfs))
            return "missing";
    } else {
        char dir[PATH_MAX];
        nearest_folder(base, dir, sizeof(dir));
        if (statvfs(dir, &vfs) != 0)
            return "missing";
    }
    unsigned long long free_bytes = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
    if (free_bytes < 100ULL * 1024 * 1024 || vfs.f_bavail < vfs.f_blocks / 200)
        return "full";
    char unwritable[PATH_MAX];
    find_unwritable(base, unwritable, sizeof(unwritable));
    if (!unwritable[0])
        return "ok";
    if (strncmp(unwritable, base, strlen(base)) == 0 && unwritable[strlen(base)] == '/')
        snprintf(folder, foldersz, "%s", unwritable + strlen(base) + 1);
    return "unwritable";
}

/* GET action=days[&path=<name>]: when there is something recorded, in steps of a
 * quarter of an hour, from the files' names and times alone, so it is quick with
 * any number of them. The timeline of a day is exact; this is for the calendar. */
static void send_days(FCGX_Request* r, const char* query) {
    char          base[PATH_MAX], path[512] = "", dir[PATH_MAX + 520];
    struct ranges list = {0};
    get_record_base(base, sizeof(base));
    query_param(query, "path", path, sizeof(path));
    if (path[0] == '/' || strstr(path, "..")) {
        send_json(r, "400 Bad Request", "{\"ok\":false,\"error\":\"bad path\"}");
        return;
    }
    char        folder[256];
    const char* state = storage_state(base, folder, sizeof(folder));
    snprintf(dir, sizeof(dir), "%s/%s", base, path);
    DIR* d = base[0] && path[0] && !disk_away(base) ? opendir(dir) : NULL;
    for (struct dirent* e; d && (e = readdir(d));) {
        struct stat st;
        if (is_recording_name(e->d_name) && fstatat(dirfd(d), e->d_name, &st, 0) == 0 && S_ISREG(st.st_mode) && st.st_size > 0)
            add_range(&list, e->d_name, st.st_mtime);
    }
    if (d)
        closedir(d);
    join_ranges(&list);
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"storage\":\"%s\",\"folder\":\"",
                 state);
    json_puts_escaped(r->out, folder);
    FCGX_FPrintF(r->out, "\",\"unit\":%d,\"ranges\":[", RANGE_UNIT);
    for (size_t i = 0; i < list.count; i++)
        FCGX_FPrintF(r->out, "%s[%lld,%lld]", i ? "," : "", list.items[i][0], list.items[i][1]);
    FCGX_FPrintF(r->out, "]}");
    free(list.items);
}

/* --- view.cgi: what a viewer account may see ----------------------------------- */

/* 1 when the request is for exactly this endpoint. The web server checks the
 * account before it passes a request on, by the path: anything that is not
 * exactly the path, such as view.cgi/config.cgi, gets no endpoint at all. */
static int is_endpoint(FCGX_Request* r, const char* cgi) {
    const char* script = FCGX_GetParam("SCRIPT_NAME", r->envp);
    const char* uri    = FCGX_GetParam("REQUEST_URI", r->envp);
    const char* info   = FCGX_GetParam("PATH_INFO", r->envp);
    size_t      n      = strlen(cgi);
    return script && strcmp(script, cgi) == 0 && uri && strncmp(uri, cgi, n) == 0 &&
           (uri[n] == '\0' || uri[n] == '?') && (!info || !*info);
}

struct live {
    FCGX_Request*   r;
    const camera_t* cams;
    int             ncams;
    int             first;
};

static void put_live_path(const char* name, void* arg) {
    struct live* l = arg;
    FCGX_PutStr(l->first ? "\"" : ",\"", l->first ? 1 : 2, l->r->out);
    json_puts_escaped(l->r->out, name);
    FCGX_PutStr("\"", 1, l->r->out);
    l->first = 0;
}

static void put_live_yaml_path(const char* name, void* arg) {
    struct live* l = arg;
    if (cameras_find(l->cams, l->ncams, name) < 0)
        put_live_path(name, arg);
}

/* The names of the streams and where the players are; no source URL, since
 * those hold logins. */
static void send_live(FCGX_Request* r) {
    static const char* const keys[] = {"rtsp", "rtspAddress", "hls", "hlsAddress", "hlsEncryption",
                                       "webrtc", "webrtcAddress", "webrtcEncryption"};
    camera_t* cams = calloc(CAMERAS_MAX, sizeof(*cams));
    int       n    = 0;
    if (cams) {
        pthread_mutex_lock(&cameras_lock);
        n = cameras_load(CAMERAS_FILE, cams, CAMERAS_MAX);
        pthread_mutex_unlock(&cameras_lock);
    }
    struct live l = {r, cams, n < 0 ? 0 : n, 1};
    FCGX_FPrintF(r->out,
                 "Content-Type: application/json\r\n"
                 "Cache-Control: no-store\r\n\r\n"
                 "{\"ok\":true,\"settings\":{");
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        char v[256];
        conf_scalar(keys[i], v, sizeof(v));
        FCGX_FPrintF(r->out, "%s\"%s\":\"", i ? "," : "", keys[i]);
        json_puts_escaped(r->out, v);
        FCGX_FPrintF(r->out, "\"");
    }
    FCGX_FPrintF(r->out, "},\"paths\":[");
    for (int i = 0; i < l.ncams; i++)
        put_live_path(cams[i].name, &l);
    yaml_paths(CONF_FILE, put_live_yaml_path, &l);
    FCGX_FPrintF(r->out, "]}");
    free(cams);
}

static void send_streams(FCGX_Request* r) {
    send_list(r, streams_walk);
}

/* Watching only (whep starts live video), and only these. Everything else is config.cgi's. */
static void handle_view(FCGX_Request* r) {
    const char* method = FCGX_GetParam("REQUEST_METHOD", r->envp);
    const char* query  = FCGX_GetParam("QUERY_STRING", r->envp);
    const char* user   = FCGX_GetParam("REMOTE_USER", r->envp);
    char        action[16];
    if (!user || !*user) /* a device that lets anyone watch without an account */
        send_json(r, "403 Forbidden", "{\"ok\":false,\"error\":\"Log in with an account of this device.\"}");
    else if (!viewers_allowed())
        send_json(r, "403 Forbidden",
                  "{\"ok\":false,\"error\":\"View-only access is off. An administrator can turn it on, on the Cameras page.\"}");
    else if (method && strcmp(method, "POST") == 0 && query && query_param(query, "action", action, sizeof(action)) && strcmp(action, "whep") == 0) {
        if (same_origin(r))
            handle_whep(r, query);
        else
            send_json(r, "403 Forbidden", "{\"ok\":false,\"error\":\"cross-origin request rejected\"}");
    } else if (!method || strcmp(method, "GET") != 0)
        send_json(r, "405 Method Not Allowed", "{\"ok\":false,\"error\":\"method not allowed\"}");
    else if (!query || !query_param(query, "action", action, sizeof(action)))
        send_json(r, "400 Bad Request", "{\"ok\":false,\"error\":\"no action\"}");
    else if (strcmp(action, "live") == 0)
        send_live(r);
    else if (strcmp(action, "streams") == 0)
        send_streams(r);
    else if (strcmp(action, "days") == 0)
        send_days(r, query);
    else if (strcmp(action, "timeline") == 0)
        handle_timeline(r, query);
    else if (strcmp(action, "clip") == 0)
        handle_clip(r, query);
    else
        send_json(r, "403 Forbidden", "{\"ok\":false,\"error\":\"not for viewers\"}");
}

static void handle_request(FCGX_Request* r, int tid) {
    const char* method = FCGX_GetParam("REQUEST_METHOD", r->envp);
    const char* query  = FCGX_GetParam("QUERY_STRING", r->envp);
    if (!method)
        method = "";
    if (!query)
        query = "";

    if (strcmp(method, "GET") == 0) {
        if (strstr(query, "action=defaults")) {
            send_text_file(r, DEFAULT_FILE);
        } else if (strstr(query, "action=backup")) {
            send_text_file(r, BAK_FILE);
        } else if (strstr(query, "action=status")) {
            send_status(r);
        } else if (strstr(query, "action=cameras")) {
            send_cameras(r);
        } else if (strstr(query, "action=settings")) {
            send_settings(r);
        } else if (strstr(query, "action=storage")) {
            char base[PATH_MAX];
            get_record_base(base, sizeof(base));
            send_storage(r, base);
        } else if (strstr(query, "action=recordings")) {
            send_list(r, list_recordings);
        } else if (strstr(query, "action=streams")) {
            send_streams(r);
        } else if (strstr(query, "action=live")) {
            send_live(r);
        } else if (strstr(query, "action=days")) {
            send_days(r, query);
        } else if (strstr(query, "action=timeline")) {
            handle_timeline(r, query);
        } else if (strstr(query, "action=clip")) {
            handle_clip(r, query);
        } else if (strstr(query, "action=fragidx")) {
            char base[PATH_MAX], file[PATH_MAX];
            get_record_base(base, sizeof(base));
            if (query_param(query, "file", file, sizeof(file)))
                send_fragidx(r, base, file);
            else
                send_json(r, "400 Bad Request",
                          "{\"ok\":false,\"error\":\"missing file\"}");
        } else if (strstr(query, "action=recording")) {
            char base[PATH_MAX], file[PATH_MAX];
            get_record_base(base, sizeof(base));
            if (query_param(query, "file", file, sizeof(file)))
                send_recording(r, base, file);
            else
                send_json(r, "400 Bad Request",
                          "{\"ok\":false,\"error\":\"missing file\"}");
        } else {
            send_text_file(r, CONF_FILE);
        }
    } else if (strcmp(method, "POST") == 0) {
        if (!same_origin(r)) {
            send_json(r, "403 Forbidden",
                      "{\"ok\":false,\"error\":\"cross-origin request rejected\"}");
        } else if (strstr(query, "action=restart")) {
            if (restart_mediamtx() == 0)
                send_json(r, "200 OK", "{\"ok\":true,\"action\":\"restart\"}");
            else
                send_json(r,
                          "500 Internal Server Error",
                          "{\"ok\":false,\"error\":\"restart failed\"}");
        } else if (strstr(query, "action=whep")) {
            handle_whep(r, query);
        } else if (strstr(query, "action=camera-save")) {
            handle_camera_change(r, CAMERA_SAVE);
        } else if (strstr(query, "action=camera-delete")) {
            handle_camera_change(r, CAMERA_DELETE);
        } else if (strstr(query, "action=viewers")) {
            handle_viewers(r);
        } else if (strstr(query, "action=storage-save")) {
            handle_camera_change(r, STORAGE_SAVE);
        } else if (strstr(query, "action=settings-save")) {
            handle_settings_save(r, query, tid);
        } else if (strstr(query, "action=delete")) {
            char base[PATH_MAX], file[PATH_MAX];
            get_record_base(base, sizeof(base));
            if (query_param(query, "file", file, sizeof(file)))
                delete_recording(r, base, file);
            else
                send_json(r, "400 Bad Request",
                          "{\"ok\":false,\"error\":\"missing file\"}");
        } else {
            char msg[CHECK_MSG_MAX];
            int  saved = save_config(r, tid, msg, sizeof(msg));
            if (saved == 0)
                send_json(r, "200 OK", "{\"ok\":true,\"action\":\"save\"}");
            else if (saved == -2)
                send_json(r, "400 Bad Request",
                          "{\"ok\":false,\"error\":\"not a MediaMTX configuration (YAML with top-level settings)\"}");
            else if (saved == -3) {
                FCGX_FPrintF(r->out,
                             "Status: 400 Bad Request\r\n"
                             "Content-Type: application/json\r\n"
                             "Cache-Control: no-store\r\n\r\n"
                             "{\"ok\":false,\"invalid\":true,\"error\":\"");
                json_puts_escaped(r->out, msg);
                FCGX_FPrintF(r->out, "\"}");
            } else
                send_json(r,
                          "500 Internal Server Error",
                          "{\"ok\":false,\"error\":\"save failed\"}");
        }
    } else {
        send_json(r,
                  "405 Method Not Allowed",
                  "{\"ok\":false,\"error\":\"method not allowed\"}");
    }
}

static void restart_for_disks(void) {
    restart_mediamtx();
}

static int g_sock = -1;

/* One accept loop per worker thread; FCGX_Accept_r is thread-safe over a
 * shared listening socket. */
static void* request_loop(void* arg) {
    int          tid = (int)(intptr_t)arg;
    FCGX_Request request;
    if (FCGX_InitRequest(&request, g_sock, 0) != 0) {
        syslog(LOG_ERR, "FCGX_InitRequest failed (worker %d)", tid);
        return NULL;
    }
    while (FCGX_Accept_r(&request) == 0) {
        if (is_endpoint(&request, ADMIN_CGI))
            handle_request(&request, tid);
        else if (is_endpoint(&request, VIEW_CGI))
            handle_view(&request);
        else
            send_json(&request, "404 Not Found", "{\"ok\":false,\"error\":\"no such endpoint\"}");
        FCGX_Finish_r(&request);
    }
    return NULL;
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "camera-env") == 0)
        return put_camera_env(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc > 1 && strcmp(argv[1], "record-base") == 0) { /* for the start script too */
        char base[PATH_MAX];
        get_record_base(base, sizeof(base));
        return puts(disk_away(base) ? "" : base) == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
    }

    /* AXIS OS's storage library finds the app by the name its program was started
     * with: /usr/local/packages/<name>/package.conf. */
    if (argc == 1 && strcmp(argv[0], APPDIR "/MediaMTX") != 0)
        execv(APPDIR "/config.cgi", (char* const[]){APPDIR "/MediaMTX", NULL});

    openlog("mediamtx_config", LOG_PID, LOG_USER);

    /* The MSE player aborts range fetches on every seek; that must not SIGPIPE a worker. */
    signal(SIGPIPE, SIG_IGN);

    const char* socket_path = getenv("FCGI_SOCKET_NAME");
    if (!socket_path) {
        syslog(LOG_ERR, "FCGI_SOCKET_NAME not set");
        return EXIT_FAILURE;
    }
    syslog(LOG_INFO, "config.cgi starting on socket %s", socket_path);

    if (FCGX_Init() != 0) {
        syslog(LOG_ERR, "FCGX_Init failed");
        return EXIT_FAILURE;
    }

    g_sock = FCGX_OpenSocket(socket_path, 16);
    if (g_sock < 0) {
        syslog(LOG_ERR, "FCGX_OpenSocket failed");
        return EXIT_FAILURE;
    }
    /* The device web server runs as a different user and needs write access
     * to connect; execute bits are meaningless on a socket, so drop them. */
    chmod(socket_path,
          S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH);

    static const char* const watch[] = {CONF_FILE, PID_FILE, NULL};
    disks_start(&(struct disks_hooks){.api_port = api_port, .restart = restart_for_disks, .mediamtx = mediamtx_pid,
                                      .record_base = get_record_base,
                                      .stop_answers = stop_answers, .watch = watch, .record_off_file = NOREC_FILE,
                                      .paused_file = PAUSED_FILE});

    for (long tid = 1; tid < NUM_WORKERS; tid++) {
        pthread_t t;
        if (pthread_create(&t, NULL, request_loop, (void*)(intptr_t)tid) != 0) {
            syslog(LOG_ERR, "pthread_create failed: %s", strerror(errno));
            return EXIT_FAILURE;
        }
        pthread_detach(t);
    }
    request_loop((void*)(intptr_t)0);

    return EXIT_SUCCESS;
}
