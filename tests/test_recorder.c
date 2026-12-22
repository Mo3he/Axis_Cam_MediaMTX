/* Turning recording off and on, against a stand-in for MediaMTX's Control API,
 * and finding who has a file open on a disk. */
#include "../app/recorder.h"

#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static struct {
    const char *name, *url, *path;
    int         record;
} paths[] = {
    {"cam1", "cam1", "/var/spool/storage/areas/SD_DISK/root/recordings/%path/%Y", 1},
    {"live", "live", "/var/spool/storage/areas/SD_DISK/root/recordings/%path/%Y", 0},
    {"~^dyn\\\\d+$", "%7E%5Edyn%5Cd%2B%24", "/mnt/other/%path/%Y", 1},
};
static int patches, refuse, late, listener;

static void* serve(void* arg) {
    (void)arg;
    for (int fd; (fd = accept(listener, NULL, NULL)) >= 0; close(fd)) {
        char   req[4096], out[8192];
        size_t len = 0;
        for (ssize_t n; !strstr(req, "\r\n\r\n") && (n = recv(fd, req + len, sizeof(req) - 1 - len, 0)) > 0; req[len] = '\0')
            len += (size_t)n;
        int n = 0, ok = !refuse;
        if (strncmp(req, "GET /v3/config/paths/list", 25) == 0) {
            n = sprintf(out, "{\"itemCount\":3,\"pageCount\":1,\"items\":[");
            for (int i = 0; i < 3; i++)
                n += sprintf(out + n, "%s{\"name\":\"%s\",\"source\":\"publisher\",\"forward\":[{\"dest\":\"x\"}],\"record\":%s,\"recordPath\":\"%s\"}",
                             i ? "," : "", paths[i].name, paths[i].record ? "true" : "false", paths[i].path);
            n += sprintf(out + n, "]}");
        } else if (strncmp(req, "PATCH /v3/config/paths/patch/", 29) == 0) {
            for (int i = 0; i < 3; i++)
                if (strncmp(req + 29, paths[i].url, strlen(paths[i].url)) == 0 && req[29 + strlen(paths[i].url)] == ' ' && ok) {
                    paths[i].record = strstr(req, "{\"record\":true}") != NULL;
                    assert(paths[i].record || strstr(req, "{\"record\":false}"));
                    patches++;
                }
            n = sprintf(out, "{\"status\":\"ok\"}");
        }
        if (late && strncmp(req, "PATCH", 5) == 0) {
            memset(req, 0, sizeof(req));
            continue; /* done, but the answer does not come */
        }
        dprintf(fd, "HTTP/1.0 %s\r\nContent-Length: %d\r\n\r\n%.*s", ok ? "200 OK" : "401 Unauthorized", n, n, out);
        memset(req, 0, sizeof(req));
    }
    return NULL;
}

static int away;

static int stop_on_card(const char* path, void* arg) {
    assert(arg == &away);
    return away && strstr(path, "/SD_DISK/") != NULL;
}

int main(void) {
    struct sockaddr_in sa  = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t          len = sizeof(sa);
    listener               = socket(AF_INET, SOCK_STREAM, 0);
    assert(bind(listener, (struct sockaddr*)&sa, sizeof(sa)) == 0 && listen(listener, 4) == 0 &&
           getsockname(listener, (struct sockaddr*)&sa, &len) == 0);
    int       port = ntohs(sa.sin_port);
    pthread_t thread;
    pthread_create(&thread, NULL, serve, NULL);

    /* Nothing to do while the disk is there. */
    assert(recorder_update(port, stop_on_card, &away) == 0 && patches == 0);
    /* Only what records to the disk that is away. */
    away = 1;
    assert(recorder_update(port, stop_on_card, &away) == 1 && patches == 1);
    assert(!paths[0].record && !paths[1].record && paths[2].record);
    assert(recorder_update(port, stop_on_card, &away) == 1 && patches == 1);
    /* On again, but not what the user has off. */
    away = 0;
    assert(recorder_update(port, stop_on_card, &away) == 0 && patches == 2);
    assert(paths[0].record && !paths[1].record && paths[2].record);
    /* MediaMTX read its settings again, with Record off now: it stays off. */
    away = 1;
    assert(recorder_update(port, stop_on_card, &away) == 1);
    recorder_forget();
    away = 0;
    assert(recorder_update(port, stop_on_card, &away) == 0 && !paths[0].record);
    /* The other way round: read again with Record on while the disk is away. */
    away = 1, paths[0].record = 1;
    assert(recorder_update(port, stop_on_card, &away) == 1 && !paths[0].record);
    /* No answer, and an answer that says no. */
    refuse = 1;
    assert(recorder_update(port, stop_on_card, &away) == -1);
    refuse = 0;
    assert(recorder_update(-1, stop_on_card, &away) == -1);
    away = 0;
    assert(recorder_update(port, stop_on_card, &away) == 0 && paths[0].record);

    /* MediaMTX does it, but the answer is lost: recording goes on again all the same. */
    away = 1, late = 1;
    assert(recorder_update(port, stop_on_card, &away) == -1 && !paths[0].record);
    away = 0, late = 0;
    assert(recorder_update(port, stop_on_card, &away) == 0 && paths[0].record);

    /* A name with characters that have to be encoded. */
    paths[2].path = paths[0].path, away = 1;
    assert(recorder_update(port, stop_on_card, &away) == 2 && !paths[2].record);
    away = 0;
    assert(recorder_update(port, stop_on_card, &away) == 0 && paths[2].record);

    char        name[] = "/dev/shm/test_recorder.XXXXXX";
    int         fd     = mkstemp(name);
    struct stat st;
    pid_t       pids[64];
    assert(fd >= 0 && fstat(fd, &st) == 0);
    int  n    = recorder_holders(st.st_dev, pids, 64);
    int  mine = 0;
    for (int i = 0; i < n && i < 64; i++)
        mine = mine || pids[i] == getpid();
    assert(mine);
    close(fd);
    unlink(name);
    n = recorder_holders(st.st_dev, pids, 64);
    for (int i = 0; i < n && i < 64; i++)
        assert(pids[i] != getpid());
    puts("recorder: ok");
    return 0;
}
