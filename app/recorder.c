#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* asprintf */
#endif
#include "recorder.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <syslog.h>
#include <unistd.h>

#define ANSWER_MAX (4u * 1024 * 1024)
#define NAME_MAX_  512

/* The names of the paths that were turned off here. */
static char** off;
static int    off_count;

static int off_find(const char* name) {
    for (int i = 0; i < off_count; i++)
        if (strcmp(off[i], name) == 0)
            return i;
    return -1;
}

static int off_add(const char* name) {
    char** more = realloc(off, (size_t)(off_count + 1) * sizeof(*off));
    if (!more)
        return -1;
    off            = more;
    off[off_count] = strdup(name);
    if (!off[off_count])
        return -1;
    off_count++;
    return 0;
}

static void off_remove(int i) {
    free(off[i]);
    off[i] = off[--off_count];
}

void recorder_forget(void) {
    while (off_count > 0)
        off_remove(off_count - 1);
}

/* One request to the Control API. Returns the answer with its header, to free, or NULL. */
static char* ask(int port, const char* method, const char* path, const char* body) {
    int fd = port > 0 ? socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
    if (fd < 0)
        return NULL;
    struct timeval tv = {3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    sa.sin_addr.s_addr    = htonl(INADDR_LOOPBACK);
    char*  req = NULL;
    char*  buf = NULL;
    size_t len = 0, cap = 0;
    int    n   = asprintf(&req,
                     "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
                     method, path, strlen(body), body);
    if (n < 0) {
        close(fd);
        return NULL;
    }
    int ok = connect(fd, (struct sockaddr*)&sa, sizeof(sa)) == 0;
    for (size_t sent = 0; ok && sent < (size_t)n;) {
        ssize_t w = send(fd, req + sent, (size_t)n - sent, MSG_NOSIGNAL);
        ok        = w > 0;
        sent += ok ? (size_t)w : 0;
    }
    while (ok) {
        if (len + 1 >= cap) {
            cap        = cap ? cap * 2 : 64 * 1024;
            char* more = cap <= ANSWER_MAX ? realloc(buf, cap) : NULL;
            if (!more) {
                ok = 0;
                break;
            }
            buf = more;
        }
        ssize_t got = recv(fd, buf + len, cap - len - 1, 0);
        if (got < 0)
            ok = 0;
        if (got <= 0)
            break;
        len += (size_t)got;
    }
    close(fd);
    free(req);
    if (!ok || len == 0 || strncmp(buf, "HTTP/1.", 7) != 0) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}

static int answered_ok(const char* answer) {
    return answer && strncmp(answer + 8, " 200", 4) == 0;
}

/* A JSON string from just after its opening quote. NULL when it is too long or
 * has an escape that names of paths and folders cannot have. */
static const char* json_text(const char* p, char* out, size_t outsz) {
    size_t n = 0;
    for (; *p && *p != '"'; p++) {
        char c = *p;
        if (c == '\\') {
            unsigned code;
            c = *++p;
            if (c == 'u' && sscanf(p + 1, "%4x", &code) == 1 && code > 0 && code < 0x80) {
                c = (char)code; /* Go writes <, > and & like this */
                p += 4;
            } else if (c != '\\' && c != '"' && c != '/')
                return NULL;
        }
        if (n + 1 >= outsz)
            return NULL;
        out[n++] = c;
    }
    out[n] = '\0';
    return *p ? p + 1 : NULL;
}

/* The value of a key between p and end, as it stands in the text after the colon. */
static const char* json_value(const char* p, const char* end, const char* key) {
    char mark[64];
    snprintf(mark, sizeof(mark), "\"%s\":", key);
    const char* at = strstr(p, mark);
    return at && (!end || at < end) ? at + strlen(mark) : NULL;
}

static int set_record(int port, const char* name, int on) {
    char  path[64 + NAME_MAX_ * 3] = "/v3/config/paths/patch/";
    char* o                        = path + strlen(path);
    for (const unsigned char* s = (const unsigned char*)name; *s; s++)
        o += isalnum(*s) || strchr("-_./", *s) ? sprintf(o, "%c", *s) : sprintf(o, "%%%02X", *s);
    char* answer = ask(port, "PATCH", path, on ? "{\"record\":true}" : "{\"record\":false}");
    int   ok     = answered_ok(answer);
    free(answer);
    if (!ok)
        syslog(LOG_WARNING, "could not turn recording of %s %s", name, on ? "on" : "off");
    return ok ? 0 : -1;
}

int recorder_update(int port, recorder_must_stop must_stop, void* arg) {
    char* answer = ask(port, "GET", "/v3/config/paths/list?itemsPerPage=1000", "");
    if (!answered_ok(answer)) {
        free(answer);
        return -1;
    }
    static const char item[] = "{\"name\":\"";
    int               failed = 0, stopped = 0;
    const char*       p      = strstr(answer, "\"items\":");
    p                        = p ? strstr(p, item) : NULL;
    while (p) {
        char        name[NAME_MAX_], folder[4096];
        const char* body   = json_text(p + strlen(item), name, sizeof(name));
        const char* next   = strstr(p + strlen(item), item);
        const char* record = body ? json_value(body, next, "record") : NULL;
        const char* where  = body ? json_value(body, next, "recordPath") : NULL;
        if (record && where && *where == '"' && json_text(where + 1, folder, sizeof(folder))) {
            int known = off_find(name);
            int stop  = must_stop(folder, arg);
            if (strncmp(record, "true", 4) == 0 && stop) {
                /* Noted first: MediaMTX may do it and answer too late. */
                if (known < 0 && off_add(name) != 0)
                    syslog(LOG_ERR, "out of memory: recording of %s stays off until MediaMTX restarts", name);
                if (set_record(port, name, 0) != 0)
                    failed = 1;
                else
                    stopped++;
            } else if (known >= 0 && !stop) {
                if (strncmp(record, "false", 5) == 0 && set_record(port, name, 1) != 0)
                    failed = 1;
                else
                    off_remove(known);
            }
        }
        p = next;
    }
    free(answer);
    if (stopped)
        syslog(LOG_INFO, "recording stopped for %d stream(s)", stopped);
    return failed ? -1 : off_count;
}

int recorder_holders(dev_t disk, pid_t* pids, int max) {
    int  found = 0;
    DIR* procs = opendir("/proc");
    for (struct dirent* e; procs && (e = readdir(procs));) {
        long        pid = strtol(e->d_name, NULL, 10);
        struct stat st;
        char        dir[64];
        if (pid <= 0 || snprintf(dir, sizeof(dir), "/proc/%ld/fd", pid) < 0 || stat(dir, &st) != 0 || st.st_uid != geteuid())
            continue;
        DIR* fds = opendir(dir);
        for (struct dirent* f; fds && (f = readdir(fds));)
            if (isdigit((unsigned char)f->d_name[0]) && fstatat(dirfd(fds), f->d_name, &st, 0) == 0 && st.st_dev == disk) {
                if (found < max)
                    pids[found] = (pid_t)pid;
                found++;
                break;
            }
        if (fds)
            closedir(fds);
    }
    if (procs)
        closedir(procs);
    return found;
}
