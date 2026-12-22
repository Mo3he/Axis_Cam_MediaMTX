/* Unit tests for app/cameras.c. Run by tests/run.sh. With an argument, prints
 * the variables of a list with difficult logins, to try on a real mediamtx. */
#include "../app/cameras.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int tests_run = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        tests_run++;                                                        \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                       \
        }                                                                   \
    } while (0)

static const char* form(camera_t* cam, const camera_t* saved, const char* name, const char* host, const char* user,
                        const char* pass, const char* codec, const char* fps, const char* audio) {
    const camera_form_t f = {name, host, user, pass, codec, fps, audio, "0"};
    return camera_from_form(&f, saved, cam);
}

static int test_form(void) {
    camera_t c, d;
    char     url[2048];
    CHECK(!form(&c, NULL, "front1", "10.0.0.5", "root", "p?a#s s%/@:\xc3\xa9", "h264", "15", "1"));
    CHECK(camera_url(&c, url, sizeof(url)) == 0);
    CHECK(!strcmp(url, "rtsp://root:p%3Fa%23s%20s%25%2F%40%3A%C3%A9@10.0.0.5/axis-media/media.amp"
                       "?audio=1&videocodec=h264&fps=15"));
    CHECK(camera_url(&c, url, 40) == -1);
    CHECK(!form(&c, NULL, "a", "cam.example:8554", "", "", "", "", "0"));
    CHECK(camera_url(&c, url, sizeof(url)) == 0);
    CHECK(!strcmp(url, "rtsp://cam.example:8554/axis-media/media.amp?audio=0"));

    const char* names[] = {"", "all", "Front", "front_door", "a-b", "a b", "a\nb", "\xc3\xa9", "abcdefghijklmnopqrstuvwxyz0123456"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        CHECK(form(&c, NULL, names[i], "10.0.0.5", "u", "p", "", "", ""));
    const char* bad[] = {"", "a/b", "a b", "u@h", "h:0", "h:99999", "h:", "h:1x", "-h", "[::1", "[]", "::1", "h\n", "h?x"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        CHECK(form(&c, NULL, "a", bad[i], "u", "p", "", "", ""));
    const char* good[] = {"127.0.0.1", "cam-1.lan", "h:554", "[fe80::1]", "[::1]:8554"};
    for (size_t i = 0; i < sizeof(good) / sizeof(*good); i++)
        CHECK(!form(&c, NULL, "a", good[i], "u", "p", "", "", ""));
    CHECK(form(&c, NULL, "a", "h", "u", "", "", "", ""));
    CHECK(form(&c, NULL, "a", "h", "", "p", "", "", ""));
    CHECK(form(&c, NULL, "a", "h", "u", "p\n", "", "", ""));
    CHECK(form(&c, NULL, "a", "h", "u", "p", "mjpeg", "", ""));
    CHECK(form(&c, NULL, "a", "h", "u", "p", "", "241", ""));
    CHECK(form(&c, NULL, "a", "h", "u", "p", "", "-1", ""));

    /* The saved password is kept only for the same address and user. */
    CHECK(!form(&c, NULL, "a", "h", "u?", "secret", "", "", ""));
    CHECK(!form(&d, &c, "a", "h", "u?", "", "h265", "5", "1"));
    CHECK(!strcmp(d.pass, "secret") && !strcmp(d.codec, "h265") && d.fps == 5 && d.audio);
    CHECK(form(&d, &c, "a", "evil", "u?", "", "", "", ""));
    CHECK(form(&d, &c, "a", "h:8554", "u?", "", "", "", ""));
    CHECK(form(&d, &c, "a", "h", "other", "", "", "", ""));
    CHECK(!form(&d, &c, "a", "h2", "u?", "new", "", "", "") && !strcmp(d.pass, "new"));
    return 0;
}

static int test_file(void) {
    char dir[] = "/tmp/test_cams_XXXXXX", path[64], tmp[80];
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof(path), "%s/c.tsv", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    static camera_t a[CAMERAS_MAX], b[CAMERAS_MAX];
    CHECK(cameras_load(path, b, CAMERAS_MAX) == 0);
    for (int i = 0; i < CAMERAS_MAX; i++) {
        char name[16];
        snprintf(name, sizeof(name), "c%d", i);
        CHECK(!form(&a[i], NULL, name, "10.0.0.5", i ? "u" : "", i ? "p\\\" $x" : "", i % 2 ? "h264" : "", "", "1"));
    }
    umask(0);
    CHECK(cameras_save(path, a, CAMERAS_MAX) == 0);
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(access(tmp, F_OK) != 0);
    CHECK(cameras_load(path, b, CAMERAS_MAX) == CAMERAS_MAX && memcmp(a, b, sizeof(a)) == 0);
    CHECK(cameras_load(path, b, 3) == 3);
    CHECK(cameras_find(b, 3, "c2") == 2 && cameras_find(b, 3, "c3") == -1);

    /* Damaged lines are left out, and a line never makes a second variable. */
    FILE* f = fopen(path, "w");
    CHECK(f != NULL);
    fputs("a\th\tu\tp\t\t0\t1\t1\nb\th\tu\tp;x\t\t0\t1\t0\nc\th\tu\na\th2\tu\tp\t\t0\t1\t0\n\nd\th\tu\t%zz\t\t0\t1\t0\ne\th\t\t\t\t0\t0\t0\n", f);
    fclose(f);
    CHECK(cameras_load(path, b, CAMERAS_MAX) == 2);
    CHECK(!strcmp(b[0].host, "h") && !strcmp(b[1].name, "e"));
    CHECK(b[0].record && !b[1].record);
    char   env[512] = "";
    FILE*  m        = fmemopen(env, sizeof(env), "w");
    cameras_print_env(m, b, 2, NULL, 0);
    fclose(m);
    CHECK(!strcmp(env, "MTX_PATHS_A_SOURCE=rtsp://u:p@h/axis-media/media.amp?audio=1\nMTX_PATHS_A_RTSPTRANSPORT=tcp\n"
                       "MTX_PATHS_A_RECORD=no\nMTX_PATHS_A_RECORDDELETEAFTER=0s\n"
                       "MTX_PATHS_E_SOURCE=rtsp://h/axis-media/media.amp?audio=0\nMTX_PATHS_E_RTSPTRANSPORT=tcp\n"
                       "MTX_PATHS_E_RECORD=no\nMTX_PATHS_E_RECORDDELETEAFTER=0s\n"));

    f = fopen(path, "w");
    CHECK(f != NULL);
    fputs("pathDefaults:\n  x: 1\npaths:\n  # c:\n  cam1:\n    source: x\n    inner: 1\n  'quoted':\n\n  b2: {}\nother:\n  y: 1\n", f);
    fclose(f);
    CHECK(yaml_has_path(path, "cam1") && yaml_has_path(path, "quoted") && yaml_has_path(path, "b2"));
    CHECK(!yaml_has_path(path, "cam") && !yaml_has_path(path, "x") && !yaml_has_path(path, "y"));
    CHECK(!yaml_has_path(path, "source") && !yaml_has_path(path, "inner") && !yaml_has_path(path, "c"));
    unlink(path);
    rmdir(dir);
    return 0;
}

static const char* env_of(const camera_t* cam, const storage_t* storage, int yaml_path) {
    static char env[1024];
    memset(env, 0, sizeof(env));
    FILE* m = fmemopen(env, sizeof(env), "w");
    cameras_print_env(m, cam, 1, storage, yaml_path);
    fclose(m);
    return env;
}

static int test_storage(void) {
    storage_t s, t;
    char      base[256], dir[] = "/tmp/test_stor_XXXXXX", path[64];
    CHECK(!storage_from_form("SD_DISK", "7", &s) && !strcmp(s.area, "SD_DISK") && s.days == 7);
    storage_base(&s, base, sizeof(base));
    CHECK(!strcmp(base, "/var/spool/storage/areas/SD_DISK/root/MediaMTX/recordings"));
    const char* areas[] = {"..", "a/b", ".", "a b", "a%path", "a\n", "a\t"};
    for (size_t i = 0; i < sizeof(areas) / sizeof(*areas); i++)
        CHECK(storage_from_form(areas[i], "7", &t));
    const char* days[] = {"", "-1", "3651", "1x", "99999", "1.5"};
    for (size_t i = 0; i < sizeof(days) / sizeof(*days); i++)
        CHECK(storage_from_form("SD_DISK", days[i], &t));

    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof(path), "%s/s.tsv", dir);
    CHECK(!storage_load(path, &t) && !*t.area);
    CHECK(storage_save(path, &s) == 0 && storage_load(path, &t) && !strcmp(t.area, "SD_DISK") && t.days == 7);
    FILE* f = fopen(path, "w");
    CHECK(f != NULL);
    fputs("../x\t7\n", f);
    fclose(f);
    CHECK(!storage_load(path, &t) && !*t.area && !t.days);
    unlink(path);
    rmdir(dir);

    camera_t c;
    CHECK(!form(&c, NULL, "a", "h", "", "", "", "", ""));
    /* Record off: its older footage can still be found, and is not deleted. */
    CHECK(strstr(env_of(&c, &s, 0), "RECORDPATH=/var/spool/storage/areas/SD_DISK/root/MediaMTX/recordings/%path/"));
    for (int yaml = 0; yaml < 2; yaml++) /* whatever pathDefaults says, with or without a disk chosen */
        for (int disk = 0; disk < 2; disk++)
            CHECK(strstr(env_of(&c, disk ? &s : NULL, yaml), "MTX_PATHS_A_RECORD=no\nMTX_PATHS_A_RECORDDELETEAFTER=0s\n"));
    CHECK(!strstr(env_of(&c, &s, 1), "RECORDPATH") && !strstr(env_of(&c, NULL, 0), "RECORDPATH"));
    c.record = 1;
    CHECK(strstr(env_of(&c, &s, 0), "MTX_PATHS_A_RECORDPATH=/var/spool/storage/areas/SD_DISK/root/"
                                    "MediaMTX/recordings/%path/%Y-%m-%d_%H-%M-%S-%f_%z\nMTX_PATHS_A_RECORD=yes\nMTX_PATHS_A_RECORDDELETEAFTER=168h\n"));
    CHECK(strstr(env_of(&c, NULL, 0), "RECORD=no")); /* no disk: not recorded */
    CHECK(strstr(env_of(&c, NULL, 1), "RECORD=yes") && !strstr(env_of(&c, NULL, 1), "RECORDPATH"));
    CHECK(!strstr(env_of(&c, NULL, 1), "DELETEAFTER"));
    CHECK(strstr(env_of(&c, &s, 1), "DELETEAFTER=168h") && !strstr(env_of(&c, &s, 1), "RECORDPATH"));

    char  names[2][CAMERA_NAME_MAX + 1] = {"front", "barn2"}, *text = NULL;
    size_t len = 0;
    FILE*  m   = open_memstream(&text, &len);
    cameras_print_removed(m, names, 2, &s, 0);
    fclose(m);
    CHECK(strstr(text, "MTX_PATHS_FRONT_SOURCE=publisher\nMTX_PATHS_FRONT_RECORDPATH=/var/spool/storage/areas/SD_DISK/root/"));
    CHECK(strstr(text, "MTX_PATHS_BARN2_RECORD=no\nMTX_PATHS_BARN2_RECORDDELETEAFTER=0s\n"));
    free(text);
    return 0;
}

static int test_names(void) {
    char dir[] = "/tmp/mtx-names-XXXXXX", path[64], names[3][CAMERA_NAME_MAX + 1] = {"front", "barn2"};
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof(path), "%s/n.tsv", dir);
    CHECK(names_load(path, names, 3) == 0);
    CHECK(names_save(path, names, 2) == 0 && names_load(path, names, 3) == 2 && !strcmp(names[1], "barn2"));
    FILE* f = fopen(path, "w");
    fputs("ok1\n../x\nALL\nMTX=1\n", f);
    fclose(f);
    CHECK(names_load(path, names, 3) == 1 && !strcmp(names[0], "ok1"));
    unlink(path);
    rmdir(dir);
    return 0;
}

static int test_yaml_setting(void) {
    char dir[] = "/tmp/mtx-yaml-XXXXXX", path[64], v[64];
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof(path), "%s/m.yml", dir);
    FILE* f = fopen(path, "w");
    fputs("logLevel: info # x\n#recordPath: /no\npathDefaults:\n  # recordPath: /no\n  record: 'yes'\n  recordPath: \"/d/%path/#1\" # c\n"
          "  sub:\n    source: no\npaths:\n  front:\n    recordPath: /own/%path\n    source: rtsp://h/#x\n"
          "  \"~^a:b$\":\n    record: no\n  back:\n",
          f);
    fclose(f);
    CHECK(yaml_setting(path, NULL, "logLevel", v, sizeof(v)) && !strcmp(v, "info"));
    CHECK(!yaml_setting(path, NULL, "recordPath", v, sizeof(v)) && !*v);
    CHECK(yaml_setting(path, "", "recordPath", v, sizeof(v)) && !strcmp(v, "/d/%path/#1"));
    CHECK(yaml_setting(path, "", "record", v, sizeof(v)) && !strcmp(v, "yes"));
    CHECK(!yaml_setting(path, "", "source", v, sizeof(v)));
    CHECK(yaml_setting(path, "front", "recordPath", v, sizeof(v)) && !strcmp(v, "/own/%path"));
    CHECK(yaml_setting(path, "front", "source", v, sizeof(v)) && !strcmp(v, "rtsp://h/#x"));
    CHECK(yaml_setting(path, "~^a:b$", "record", v, sizeof(v)) && !strcmp(v, "no"));
    CHECK(!yaml_setting(path, "back", "recordPath", v, sizeof(v)) && !yaml_setting(path, "fro", "recordPath", v, sizeof(v)));
    unlink(path);
    rmdir(dir);
    return 0;
}

static int test_decode(void) {
    char out[16];
    camera_decode("a%3Fb%C3%A9", out, sizeof(out));
    CHECK(!strcmp(out, "a?b\xc3\xa9"));
    camera_decode("abcdef", out, 4);
    CHECK(!strcmp(out, "abc"));
    return 0;
}

int main(int argc, char** argv) {
    (void)argv;
    if (argc > 1) {
        camera_t c[3];
        if (form(&c[0], NULL, "cam1", "127.0.0.1:18555", "u", "a?b#c/d%41 @:\"'\\$(id)`x`\xc3\xa9", "h264", "10", "1") ||
            form(&c[1], NULL, "2nd", "[::1]:18555", "u", "p", "", "", "0") ||
            form(&c[2], NULL, "open", "cam.lan", "", "", "h265", "", "0"))
            return 1;
        cameras_print_env(stdout, c, 3, NULL, 0);
        return 0;
    }
    if (test_form() || test_file() || test_storage() || test_decode() || test_names() || test_yaml_setting())
        return 1;
    printf("cameras.c: all %d checks passed\n", tests_run);
    return 0;
}
