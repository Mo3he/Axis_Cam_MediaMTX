/*
 * Host-side unit tests for the parsing helpers in app/config.c, which is
 * included directly (main() renamed) so its static functions are testable.
 *
 *   cc -Wall -Wextra -Werror -Itests/fcgi_stub tests/test_mp4.c app/cameras.c app/secrets.c -o tests/test_mp4
 *   ./tests/test_mp4
 */

#define APPDIR "/tmp/mtx-test-app" /* made and removed by test_folders() */
#define main mediamtx_config_main
#include "../app/config.c"

/* disks.c needs AXIS OS: here every disk is there, unless a test says no. */
static int test_disk_away;
int disks_start(const struct disks_hooks* hooks) { (void)hooks; return 0; }
int disk_away(const char* path) { return test_disk_away && strncmp(path, STORAGE_AREAS_DIR "/", strlen(STORAGE_AREAS_DIR "/")) == 0; }
int disk_of_path(const char* path, char* area, size_t areasz) {
    size_t n = strlen(STORAGE_AREAS_DIR "/");
    if (strncmp(path, STORAGE_AREAS_DIR "/", n) != 0)
        return 0;
    snprintf(area, areasz, "%.*s", (int)strcspn(path + n, "/"), path + n);
    return 1;
}
int disk_mounted(const char* area, struct statvfs* vfs) {
    char root[PATH_MAX];
    snprintf(root, sizeof(root), STORAGE_AREAS_DIR "/%s/root", area);
    return !test_disk_away && statvfs(root, vfs) == 0;
}
#undef main

#include <assert.h>

static int tests_run = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        tests_run++;                                                           \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* ---- helpers to build MP4 box structures in memory ---------------------- */

typedef struct {
    unsigned char b[4096];
    size_t        len;
} buf_t;

static void put8(buf_t* x, unsigned v) {
    x->b[x->len++] = (unsigned char)v;
}

static void put32(buf_t* x, uint32_t v) {
    put8(x, v >> 24);
    put8(x, (v >> 16) & 0xff);
    put8(x, (v >> 8) & 0xff);
    put8(x, v & 0xff);
}

static void put64(buf_t* x, uint64_t v) {
    put32(x, (uint32_t)(v >> 32));
    put32(x, (uint32_t)v);
}

static void puttag(buf_t* x, const char* t) {
    memcpy(x->b + x->len, t, 4);
    x->len += 4;
}

/* Open a box; returns the offset of its size field for box_end(). */
static size_t box_begin(buf_t* x, const char* type) {
    size_t at = x->len;
    put32(x, 0);
    puttag(x, type);
    return at;
}

static void box_end(buf_t* x, size_t at) {
    uint32_t size = (uint32_t)(x->len - at);
    x->b[at]      = size >> 24;
    x->b[at + 1]  = (size >> 16) & 0xff;
    x->b[at + 2]  = (size >> 8) & 0xff;
    x->b[at + 3]  = size & 0xff;
}

/* ---- individual test groups --------------------------------------------- */

static int test_url_helpers(void) {
    char out[128];

    url_decode("a%20b+c%2Fd", out, sizeof(out));
    CHECK(strcmp(out, "a b c/d") == 0);

    url_decode("plain", out, sizeof(out));
    CHECK(strcmp(out, "plain") == 0);

    /* malformed escapes pass through untouched */
    url_decode("bad%zz%2", out, sizeof(out));
    CHECK(strcmp(out, "bad%zz%2") == 0);

    CHECK(query_param("action=recording&file=stream%2Ffile.mp4", "file", out,
                      sizeof(out)) == 1);
    CHECK(strcmp(out, "stream/file.mp4") == 0);

    CHECK(query_param("action=recording", "file", out, sizeof(out)) == 0);

    /* key must match exactly, not as a prefix of another key */
    CHECK(query_param("filename=x&file=y", "file", out, sizeof(out)) == 1);
    CHECK(strcmp(out, "y") == 0);

    return 0;
}

static int test_same_origin(void) {
    FCGX_Request rq;
    memset(&rq, 0, sizeof(rq));

    char* ok_env[] = {(char*)"HTTP_HOST=cam.local",
                      (char*)"HTTP_ORIGIN=https://cam.local", NULL};
    rq.envp        = ok_env;
    CHECK(same_origin(&rq) == 1);

    char* page_env[] = {(char*)"HTTP_HOST=127.0.0.1:8080", (char*)"HTTP_ORIGIN=https://cam.local",
                        (char*)"HTTP_X_APP_PAGE=1", NULL};
    rq.envp          = page_env;
    CHECK(same_origin(&rq) == 1);

    char* evil_env[] = {(char*)"HTTP_HOST=cam.local",
                        (char*)"HTTP_ORIGIN=https://evil.example", NULL};
    rq.envp          = evil_env;
    CHECK(same_origin(&rq) == 0);

    /* prefix tricks must not pass */
    char* prefix_env[] = {(char*)"HTTP_HOST=cam.local",
                          (char*)"HTTP_ORIGIN=https://cam.local.evil.example",
                          NULL};
    rq.envp            = prefix_env;
    CHECK(same_origin(&rq) == 0);

    /* Referer is the fallback when Origin is missing */
    char* ref_env[] = {(char*)"HTTP_HOST=cam.local",
                       (char*)"HTTP_REFERER=https://cam.local/index.html",
                       NULL};
    rq.envp         = ref_env;
    CHECK(same_origin(&rq) == 1);

    char* ref_evil[] = {(char*)"HTTP_HOST=cam.local",
                        (char*)"HTTP_REFERER=https://evil.example/cam.local",
                        NULL};
    rq.envp          = ref_evil;
    CHECK(same_origin(&rq) == 0);

    /* non-browser clients send neither header */
    char* bare_env[] = {(char*)"HTTP_HOST=cam.local", NULL};
    rq.envp          = bare_env;
    CHECK(same_origin(&rq) == 1);

    /* explicit ports must match exactly */
    char* port_env[] = {(char*)"HTTP_HOST=cam.local:8443",
                        (char*)"HTTP_ORIGIN=https://cam.local:8443", NULL};
    rq.envp          = port_env;
    CHECK(same_origin(&rq) == 1);

    return 0;
}

static int test_mp4_next(void) {
    buf_t x = {{0}, 0};
    size_t at = box_begin(&x, "ftyp");
    put32(&x, 0x69736f6d); /* isom */
    box_end(&x, at);

    uint32_t             type;
    const unsigned char* body;
    uint64_t             bodylen;
    const unsigned char* p =
        mp4_next(x.b, x.b + x.len, &type, &body, &bodylen);
    CHECK(p == x.b + x.len);
    CHECK(type == MP4_BOX('f', 't', 'y', 'p'));
    CHECK(bodylen == 4);
    CHECK(mp4_be32(body) == 0x69736f6d);

    /* 64-bit size (size field == 1) */
    buf_t y = {{0}, 0};
    put32(&y, 1);
    puttag(&y, "mdat");
    put64(&y, 16 + 4); /* full box size including the 16-byte header */
    put32(&y, 0xdeadbeef);
    p = mp4_next(y.b, y.b + y.len, &type, &body, &bodylen);
    CHECK(p == y.b + y.len);
    CHECK(type == MP4_BOX('m', 'd', 'a', 't'));
    CHECK(bodylen == 4);

    /* truncated header */
    CHECK(mp4_next(x.b, x.b + 4, &type, &body, &bodylen) == NULL);

    /* declared size larger than the buffer */
    buf_t z = {{0}, 0};
    put32(&z, 100);
    puttag(&z, "free");
    CHECK(mp4_next(z.b, z.b + z.len, &type, &body, &bodylen) == NULL);

    return 0;
}

/* Build a moov *body* (the payload send_fragidx hands to mp4_parse_moov)
 * containing mvhd + one video trak + mvex/trex. */
static void build_moov_body(buf_t* x) {
    size_t at = box_begin(x, "mvhd");
    put32(x, 0);     /* version 0, flags */
    put32(x, 0);     /* creation_time */
    put32(x, 0);     /* modification_time */
    put32(x, 1000);  /* timescale */
    put32(x, 5000);  /* duration */
    box_end(x, at);

    size_t trak = box_begin(x, "trak");
    at          = box_begin(x, "tkhd");
    put32(x, 0);    /* version 0, flags */
    put32(x, 0);    /* creation_time */
    put32(x, 0);    /* modification_time */
    put32(x, 1);    /* track_ID */
    put32(x, 0);    /* reserved */
    put32(x, 5000); /* duration */
    box_end(x, at);

    size_t mdia = box_begin(x, "mdia");
    at          = box_begin(x, "mdhd");
    put32(x, 0);     /* version 0, flags */
    put32(x, 0);     /* creation_time */
    put32(x, 0);     /* modification_time */
    put32(x, 90000); /* timescale */
    put32(x, 0);     /* duration (MediaMTX leaves this zero) */
    box_end(x, at);

    at = box_begin(x, "hdlr");
    put32(x, 0); /* version, flags */
    put32(x, 0); /* pre_defined */
    puttag(x, "vide");
    box_end(x, at);
    box_end(x, mdia);
    box_end(x, trak);

    size_t mvex = box_begin(x, "mvex");
    at          = box_begin(x, "trex");
    put32(x, 0);    /* version, flags */
    put32(x, 1);    /* track_ID */
    put32(x, 1);    /* default_sample_description_index */
    put32(x, 3000); /* default_sample_duration */
    put32(x, 0);    /* default_sample_size */
    put32(x, 0);    /* default_sample_flags */
    box_end(x, at);
    box_end(x, mvex);
}

static int test_parse_moov(void) {
    buf_t x = {{0}, 0};
    build_moov_body(&x);

    mp4_track tracks[MP4_MAX_TRACKS];
    int       ntracks      = 0;
    uint32_t  movie_ts     = 0;
    uint64_t  movie_dur    = 0;
    size_t    mvhd_dur_rel = 0;
    int       mvhd_dur_len = 0;
    mp4_parse_moov(x.b, x.b, x.len, &movie_ts, &movie_dur, &mvhd_dur_rel,
                   &mvhd_dur_len, tracks, &ntracks);

    CHECK(movie_ts == 1000);
    CHECK(movie_dur == 5000);
    CHECK(mvhd_dur_len == 4);
    /* duration lives 16 bytes into the mvhd body, after the 8-byte header */
    CHECK(mvhd_dur_rel == 8 + 16);
    CHECK(mp4_be32(x.b + mvhd_dur_rel) == 5000);

    CHECK(ntracks == 1);
    CHECK(tracks[0].id == 1);
    CHECK(tracks[0].timescale == 90000);
    CHECK(tracks[0].is_video == 1);
    CHECK(tracks[0].default_dur == 3000);
    CHECK(tracks[0].tkhd_dur_len == 4);
    CHECK(tracks[0].mdhd_dur_len == 4);

    return 0;
}

/* Build a moof *body* with one traf. first_flags selects keyframe-ness:
 * bit 0x00010000 set means sample_is_non_sync_sample (not a keyframe). */
static void build_moof_body(buf_t* x, uint32_t first_flags, int per_sample_dur) {
    size_t traf = box_begin(x, "traf");

    size_t at = box_begin(x, "tfhd");
    put32(x, 0x000008); /* version 0, flags: default-sample-duration */
    put32(x, 1);        /* track_ID */
    put32(x, 3000);     /* default_sample_duration */
    box_end(x, at);

    at = box_begin(x, "tfdt");
    put32(x, 0x01000000); /* version 1 */
    put64(x, 90000);      /* baseMediaDecodeTime */
    box_end(x, at);

    at = box_begin(x, "trun");
    if (per_sample_dur) {
        put32(x, 0x000105); /* data-offset | first-sample-flags | sample-duration */
        put32(x, 2);        /* sample_count */
        put32(x, 0);        /* data_offset */
        put32(x, first_flags);
        put32(x, 3000);     /* sample 1 duration */
        put32(x, 3300);     /* sample 2 duration */
    } else {
        put32(x, 0x000005); /* data-offset | first-sample-flags */
        put32(x, 2);        /* sample_count */
        put32(x, 0);        /* data_offset */
        put32(x, first_flags);
    }
    box_end(x, at);

    box_end(x, traf);
}

static int test_moof_video(void) {
    uint64_t tfdt = 0, fragdur = 0;

    /* keyframe fragment, duration from tfhd default * sample count */
    buf_t a = {{0}, 0};
    build_moof_body(&a, 0x00000000, 0);
    CHECK(mp4_moof_video(a.b, a.len, 1, 0, &tfdt, &fragdur) == 1);
    CHECK(tfdt == 90000);
    CHECK(fragdur == 2 * 3000);

    /* non-keyframe fragment, duration summed from per-sample entries */
    buf_t b = {{0}, 0};
    build_moof_body(&b, 0x00010000, 1);
    CHECK(mp4_moof_video(b.b, b.len, 1, 0, &tfdt, &fragdur) == 0);
    CHECK(fragdur == 3000 + 3300);

    /* wrong track id: no matching traf */
    CHECK(mp4_moof_video(a.b, a.len, 7, 0, &tfdt, &fragdur) == -1);

    return 0;
}

/* A clip as the playback server sends it when it starts between two key pictures. */
static void build_clip(buf_t* x, int wide, uint64_t start, size_t* tfdt, size_t* first) {
    size_t a = box_begin(x, "ftyp");
    puttag(x, "iso5");
    box_end(x, a);
    a = box_begin(x, "moov");
    put64(x, 0);
    box_end(x, a);
    a        = box_begin(x, "moof");
    size_t t = box_begin(x, "traf"), b = box_begin(x, "tfdt");
    put32(x, wide ? 0x01000000 : 0);
    *tfdt = x->len;
    if (wide)
        put64(x, start);
    else
        put32(x, (uint32_t)start);
    box_end(x, b);
    b = box_begin(x, "trun");
    put32(x, 0x701); /* data offset; length, size and flags of each */
    put32(x, 4);
    put32(x, 100);
    *first = x->len;
    for (int i = 0; i < 4; i++) {
        put32(x, i < 2 ? 0 : 3600);
        put32(x, 1000);
        put32(x, i ? 0x10000 : 0);
    }
    box_end(x, b);
    box_end(x, t);
    box_end(x, a);
}

static int test_no_empty_pictures(void) {
    for (int wide = 0; wide < 2; wide++) {
        buf_t  x = {{0}, 0};
        size_t tfdt, first;
        build_clip(&x, wide, 2231, &tfdt, &first);
        size_t whole = x.len;
        put32(&x, 5000); /* the pictures themselves */
        puttag(&x, "mdat");
        buf_t was = x;
        for (size_t n = 0; n < whole; n++) /* nothing is changed before all of it is there */
            CHECK(mp4_no_empty_pictures(x.b, n) == 0);
        CHECK(memcmp(x.b, was.b, x.len) == 0);
        CHECK(mp4_no_empty_pictures(x.b, x.len) == 1);
        CHECK((wide ? mp4_be64(x.b + tfdt) : mp4_be32(x.b + tfdt)) == 2229);
        CHECK(mp4_be32(x.b + first) == 1 && mp4_be32(x.b + first + 12) == 1);
        CHECK(mp4_be32(x.b + first + 24) == 3600 && mp4_be32(x.b + first + 4) == 1000);
        buf_t done = x;
        CHECK(mp4_no_empty_pictures(x.b, x.len) == 1); /* nothing left to do */
        CHECK(memcmp(x.b, done.b, x.len) == 0);
    }
    buf_t  y = {{0}, 0};
    size_t tfdt, first;
    build_clip(&y, 1, 1, &tfdt, &first); /* never before 0 */
    CHECK(mp4_no_empty_pictures(y.b, y.len) == 1 && mp4_be64(y.b + tfdt) == 0);
    build_clip(&y, 1, 1, &tfdt, &first);
    memset(y.b + first - 8, 0xff, 4); /* more pictures than there are */
    CHECK(mp4_no_empty_pictures(y.b, y.len) == 1);
    unsigned char text[] = "{\"ok\":false,\"error\":\"no\"}";
    CHECK(mp4_no_empty_pictures(text, sizeof(text) - 1) == -1);
    return 0;
}

static int test_detect_codecs(void) {
    char codecs[64];

    unsigned char avc[32] = {0};
    memcpy(avc + 4, "avcC", 4);
    avc[9]  = 0x64; /* profile */
    avc[10] = 0x00; /* compat */
    avc[11] = 0x32; /* level */
    mp4_detect_codecs(avc, sizeof(avc), codecs, sizeof(codecs));
    CHECK(strcmp(codecs, "avc1.640032") == 0);

    unsigned char both[48] = {0};
    memcpy(both + 4, "avcC", 4);
    both[9]  = 0x4d;
    both[10] = 0x40;
    both[11] = 0x1f;
    memcpy(both + 20, "mp4a", 4);
    mp4_detect_codecs(both, sizeof(both), codecs, sizeof(codecs));
    CHECK(strcmp(codecs, "avc1.4d401f,mp4a.40.2") == 0);

    unsigned char none[16] = {0};
    mp4_detect_codecs(none, sizeof(none), codecs, sizeof(codecs));
    CHECK(codecs[0] == '\0');

    return 0;
}

static int test_raw_params(void) {
    char out[128];

    /* raw extraction keeps percent-encoding intact */
    CHECK(query_param_raw("action=clip&start=2026-07-02T12%3A00%3A00Z", "start",
                          out, sizeof(out)) == 1);
    CHECK(strcmp(out, "2026-07-02T12%3A00%3A00Z") == 0);

    CHECK(query_param_raw("a=1&b=2", "c", out, sizeof(out)) == 0);

    CHECK(is_safe_rawparam("2026-07-02T12%3A00%3A00Z") == 1);
    CHECK(is_safe_rawparam("cam1/sub") == 1);
    CHECK(is_safe_rawparam("3599.5") == 1);
    CHECK(is_safe_rawparam("") == 0);
    /* characters that could corrupt the upstream request line */
    CHECK(is_safe_rawparam("a b") == 0);
    CHECK(is_safe_rawparam("a\r\nX-Evil: 1") == 0);
    CHECK(is_safe_rawparam("a&b=c") == 0);
    CHECK(is_safe_rawparam("a?b") == 0);

    return 0;
}

static int test_conf_scalar_line(void) {
    char out[128];

    CHECK(conf_scalar_line("playback: yes\n", "playback", out, sizeof(out)) == 1);
    CHECK(strcmp(out, "yes") == 0);

    CHECK(conf_scalar_line("playbackAddress: 127.0.0.1:9996\n", "playbackAddress",
                           out, sizeof(out)) == 1);
    CHECK(strcmp(out, "127.0.0.1:9996") == 0);

    /* trailing comments and whitespace are stripped */
    CHECK(conf_scalar_line("playback: no   # keep off\n", "playback", out,
                           sizeof(out)) == 1);
    CHECK(strcmp(out, "no") == 0);

    /* quoted values lose the quotes */
    CHECK(conf_scalar_line("logFile: \"med.log\"\n", "logFile", out,
                           sizeof(out)) == 1);
    CHECK(strcmp(out, "med.log") == 0);

    /* key must match exactly: "playback" must not match "playbackAddress" */
    CHECK(conf_scalar_line("playbackAddress: :9996\n", "playback", out,
                           sizeof(out)) == 0);
    /* indented (non-top-level) and commented lines do not match */
    CHECK(conf_scalar_line("  playback: yes\n", "playback", out, sizeof(out)) == 0);
    CHECK(conf_scalar_line("#playback: yes\n", "playback", out, sizeof(out)) == 0);

    CHECK(truthy("yes") == 1);
    CHECK(truthy("true") == 1);
    CHECK(truthy("no") == 0);
    CHECK(truthy("false") == 0);
    CHECK(truthy("0") == 0);
    CHECK(truthy("") == 0);

    return 0;
}

static int test_clip_filename(void) {
    char out[128];

    clip_filename("cam1", "2026-07-02T12:00:00Z", out, sizeof(out));
    CHECK(strcmp(out, "cam1_2026-07-02T12-00-00Z.mp4") == 0);

    /* path separators and other unsafe characters become dashes */
    clip_filename("front/door", "2026-07-02T12:00:00Z", out, sizeof(out));
    CHECK(strchr(out, '/') == NULL);
    CHECK(strncmp(out, "front-door_", 11) == 0);

    return 0;
}

static int test_resolve_recording(void) {
    FCGX_Request rq;
    memset(&rq, 0, sizeof(rq));
    char real[PATH_MAX];

    /* traversal and absolute paths are rejected before touching the fs */
    CHECK(resolve_recording(&rq, "/tmp", "../etc/passwd", real) == -1);
    CHECK(resolve_recording(&rq, "/tmp", "a/../../etc/passwd", real) == -1);
    CHECK(resolve_recording(&rq, "/tmp", "/etc/passwd", real) == -1);
    CHECK(resolve_recording(&rq, "/tmp", "", real) == -1);

    /* an unset recordPath yields an empty base, which must not resolve */
    CHECK(resolve_recording(&rq, "", "clip.mp4", real) == -1);

    return 0;
}

static int test_is_recording_name(void) {
    /* recordFormat fmp4 */
    CHECK(is_recording_name("2026-07-02_12-00-00-000000.mp4") == 1);
    CHECK(is_recording_name("CLIP.MP4") == 1);
    /* recordFormat mpegts */
    CHECK(is_recording_name("2026-07-02_12-00-00-000000.ts") == 1);
    CHECK(is_recording_name("CLIP.TS") == 1);

    CHECK(is_recording_name("notes.txt") == 0);
    CHECK(is_recording_name("events.db") == 0);
    /* a bare extension is not a segment */
    CHECK(is_recording_name(".mp4") == 0);
    CHECK(is_recording_name(".ts") == 0);
    /* ".mts" must not be matched by the .ts suffix test */
    CHECK(is_recording_name("clip.mts") == 0);

    return 0;
}

static int test_days(void) {
    setenv("TZ", "Europe/Stockholm", 1);
    tzset();
    /* The zone in the name counts, else the clock of the device, summer or winter. */
    CHECK(segment_start("2026-12-20_12-00-00-000000.mp4") == 1797764400LL);
    CHECK(segment_start("2026-07-20_12-00-00-000000.mp4") == 1784541600LL);
    CHECK(segment_start("2026-12-20_12-00-00-000000_+0530.mp4") == 1797748200LL);
    CHECK(segment_start("2026-12-20_12-00-00-000000_-0500.mp4") == 1797786000LL);
    CHECK(segment_start("2026-12-20_12-00-00-000000_Z.mp4") == 1797768000LL);
    CHECK(segment_start("front-2026-12-20T12-00-00.mp4") == 1797764400LL);
    CHECK(segment_start("clip.mp4") == -1);

    struct ranges list = {0};
    add_range(&list, "2026-12-20_12-10-00-000000_Z.mp4", 1797768000LL + 1000);
    add_range(&list, "2026-12-20_12-00-00-000000_Z.mp4", 1797768000LL + 600);
    add_range(&list, "clip.mp4", 1797768000LL + 86400);                         /* only its own time is known */
    add_range(&list, "2020-01-01_00-00-00-000000_Z.mp4", 1797768000LL + 86400); /* copied later: not six years */
    join_ranges(&list);
    CHECK(list.count == 2);
    CHECK(list.items[0][0] == 1797768000LL / RANGE_UNIT && list.items[0][1] == list.items[0][0] + 2);
    CHECK(list.items[1][1] == list.items[1][0] + 1);
    free(list.items);
    char folder[64];
    CHECK(strcmp(storage_state("", folder, sizeof(folder)), "none") == 0);
    CHECK(strcmp(storage_state(STORAGE_AREAS_DIR "/NO_DISK/root/x", folder, sizeof(folder)), "missing") == 0);
    unsetenv("TZ");
    tzset();
    return 0;
}

static void put_file(const char* path, const char* text) {
    FILE* f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
}

/* Which folder counts, and what is said about it. */
static int test_folders(void) {
    char base[PATH_MAX], folder[64];
    CHECK(system("chmod -R u+w " APPDIR " 2>/dev/null; rm -rf " APPDIR) == 0); /* of a run that was stopped */
    CHECK(mkdir(APPDIR, 0700) == 0 && mkdir(LOCALDATA, 0700) == 0);

    /* The recordPath of one path is not that of the cameras. */
    put_file(CONF_FILE, "pathDefaults:\n  record: no\npaths:\n  own:\n    recordPath: " APPDIR "/own/%path/%Y\n");
    get_camera_base(base, sizeof(base));
    CHECK(!base[0]);
    get_record_base(base, sizeof(base));
    CHECK(strcmp(base, APPDIR "/own") == 0);
    put_file(CONF_FILE, "paths:\n  own:\n    recordPath: /other/%path\npathDefaults:\n  recordPath: '" APPDIR "/rec/%path/%Y'\n");
    get_camera_base(base, sizeof(base));
    CHECK(strcmp(base, APPDIR "/rec") == 0);
    put_file(CONF_FILE, "recordPath: /old/%path\npathDefaults:\n  recordPath: /new/%path\n");
    get_camera_base(base, sizeof(base));
    CHECK(strcmp(base, "/old") == 0);

    /* A folder that is not made yet is no missing card. */
    const char* rec = APPDIR "/rec";
    put_file(CONF_FILE, "pathDefaults:\n  recordPath: " APPDIR "/rec/%path/%Y\npaths:\n  front:\n");
    CHECK(strcmp(storage_state(APPDIR "/rec/deeper", folder, sizeof(folder)), "missing") != 0);
    if (geteuid() != 0 && strcmp(storage_state(rec, folder, sizeof(folder)), "ok") == 0) {
        CHECK(mkdir(rec, 0700) == 0 && mkdir(APPDIR "/rec/stale", 0500) == 0);
        CHECK(strcmp(storage_state(rec, folder, sizeof(folder)), "ok") == 0); /* nothing records there */
        CHECK(mkdir(APPDIR "/rec/front", 0500) == 0);
        CHECK(strcmp(storage_state(rec, folder, sizeof(folder)), "unwritable") == 0 && strcmp(folder, "front") == 0);
        rmdir(APPDIR "/rec/front");
        put_file(CONF_FILE, "pathDefaults:\n  record: yes\n  recordPath: " APPDIR "/rec/%path/%Y\n");
        CHECK(strcmp(storage_state(rec, folder, sizeof(folder)), "unwritable") == 0 && strcmp(folder, "stale") == 0);
    } else {
        mkdir(rec, 0700);
    }

    /* A removed camera is remembered as long as it has recordings. */
    char names[4][CAMERA_NAME_MAX + 1];
    CHECK(mkdir(APPDIR "/rec/gone", 0700) == 0 && mkdir(APPDIR "/rec/none", 0700) == 0);
    put_file(APPDIR "/rec/gone/2026-12-20_12-00-00-000000_Z.mp4", "x");
    CHECK(may_have_recordings(rec, "gone") && !may_have_recordings(rec, "none") && !may_have_recordings(rec, "never"));
    CHECK(may_have_recordings(STORAGE_AREAS_DIR "/NO_DISK/root/x", "never")); /* no card to look at */
    CHECK(!change_removed("gone", 1) && !change_removed("none", 1) && !change_removed("gone", 1));
    CHECK(names_load(REMOVED_FILE, names, 4) == 2 && strcmp(names[1], "gone") == 0);
    CHECK(!change_removed("none", 0) && names_load(REMOVED_FILE, names, 4) == 1);
    for (int i = 0; i < REMOVED_MAX + 5; i++) { /* a full list drops those without recordings */
        char many[16];
        snprintf(many, sizeof(many), "cam%d", i);
        CHECK(!change_removed(many, 1));
    }
    CHECK(names_load(REMOVED_FILE, names, 4) == 4 && strcmp(names[0], "gone") == 0);
    CHECK(system("chmod -R u+w " APPDIR "; rm -rf " APPDIR) == 0);
    return 0;
}

static int test_get_record_base_unset(void) {
    /* CONF_FILE does not exist on the host, so this exercises the no-config case. */
    char base[PATH_MAX];
    get_record_base(base, sizeof(base));
    CHECK(base[0] == '\0');

    return 0;
}

static int config_text_ok(const char* text) {
    char path[] = "/tmp/mtx-config-test-XXXXXX";
    int  fd     = mkstemp(path);
    if (fd < 0)
        return -1;
    if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
        close(fd);
        unlink(path);
        return -1;
    }
    close(fd);
    int ok = looks_like_config(path);
    unlink(path);
    return ok;
}

/* A save that MediaMTX could not load would stop it from starting. */
static int test_looks_like_config(void) {
    CHECK(looks_like_config("app/mediamtx.defaults.yml") == 1);
    CHECK(config_text_ok("logLevel: info\n") == 1);
    CHECK(config_text_ok("# comment\n\n---\nrtsp: yes\n") == 1);
    CHECK(config_text_ok("<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01//EN\">\n"
                         "<html><head>\n<title>503 Service Unavailable</title>\n") == 0);
    CHECK(config_text_ok("") == 0);
    CHECK(config_text_ok("# only a comment\n") == 0);
    CHECK(config_text_ok("just a string\n") == 0);
    CHECK(config_text_ok("  indented: 1\n") == 0);
    return 0;
}

/* Runs validate_config against a shell script standing in for mediamtx. */
static int check_with(const char* script, int timeout_ms, char* msg, size_t msgsz) {
    char path[] = "/tmp/test_mtx_XXXXXX";
    int  fd     = mkstemp(path);
    if (fd < 0)
        return -9;
    ssize_t n = write(fd, script, strlen(script));
    fchmod(fd, 0700);
    close(fd);
    int ok = n == (ssize_t)strlen(script) ? validate_config(path, "/tmp/x.yml", timeout_ms, msg, msgsz) : -9;
    unlink(path);
    return ok;
}

static int test_validate_config(void) {
    char msg[256];
    CHECK(check_with("#!/bin/sh\n[ \"$1\" = --validate-conf=/tmp/x.yml ]\n", 5000, msg, sizeof(msg)) == 1);
    CHECK(check_with("#!/bin/sh\necho configuration file: /tmp/x.yml\n"
                     "echo 'ERR: unknown field \"a\"' >&2\nexit 1\n", 5000, msg, sizeof(msg)) == 0);
    CHECK(strcmp(msg, "unknown field \"a\"") == 0);
    /* Output longer than the buffer is cut, not waited on. */
    CHECK(check_with("#!/bin/sh\necho 'ERR: long'\nhead -c 200000 /dev/zero | tr '\\0' x\nexit 1\n",
                     5000, msg, sizeof(msg)) == 0);
    CHECK(strncmp(msg, "long\nxxx", 8) == 0 && strlen(msg) < sizeof(msg));
    /* The check failing to run must not refuse the save. */
    CHECK(validate_config("/nonexistent/mediamtx", "/tmp/x.yml", 5000, msg, sizeof(msg)) == -1);
    CHECK(check_with("#!/bin/sh\nexit 127\n", 5000, msg, sizeof(msg)) == -1);
    CHECK(check_with("#!/bin/sh\nkill -9 $$\n", 5000, msg, sizeof(msg)) == -1);
    long long t0 = now_ms();
    CHECK(check_with("#!/bin/sh\nexec sleep 10\n", 300, msg, sizeof(msg)) == -1);
    /* Its output is closed, but it goes on. */
    CHECK(check_with("#!/bin/sh\nexec sleep 10 >&- 2>&-\n", 300, msg, sizeof(msg)) == -1);
    CHECK(now_ms() - t0 < 5000);
    return 0;
}

static int test_path_ready(void) {
    const char* list = "{\"items\":[{\"name\":\"cam10\",\"ready\":true},{\"name\":\"cam1\",\"ready\":false,\"tracks\":[]},"
                       "{\"name\":\"last\",\"ready\":true}]}";
    CHECK(path_ready(list, "cam10") && path_ready(list, "last"));
    CHECK(!path_ready(list, "cam1") && !path_ready(list, "cam") && !path_ready(list, "none"));
    return 0;
}

static int endpoint(const char* cgi, char* script, char* uri, char* info) {
    char*        envp[] = {script, uri, info, NULL};
    FCGX_Request r      = {0};
    r.envp              = envp;
    return is_endpoint(&r, cgi);
}

/* A viewer's request must never count as one for config.cgi. */
static int test_endpoints(void) {
    char admin[]  = "SCRIPT_NAME=/local/MediaMTX/config.cgi";
    char view[]   = "SCRIPT_NAME=/local/MediaMTX/view.cgi";
    char nested[] = "SCRIPT_NAME=/local/MediaMTX/view.cgi/config.cgi";
    char u1[] = "REQUEST_URI=/local/MediaMTX/config.cgi", u2[] = "REQUEST_URI=/local/MediaMTX/config.cgi?action=status";
    char u3[] = "REQUEST_URI=/local/MediaMTX/view.cgi?x=/local/MediaMTX/config.cgi";
    char u4[] = "REQUEST_URI=/local/MediaMTX/config.cgi/x", u5[] = "REQUEST_URI=/local/MediaMTX/config.cgix";
    char none[] = "PATH_INFO=", info[] = "PATH_INFO=/x";
    CHECK(endpoint(ADMIN_CGI, admin, u1, none) && endpoint(ADMIN_CGI, admin, u2, NULL));
    CHECK(endpoint(VIEW_CGI, view, u3, none));
    CHECK(!endpoint(ADMIN_CGI, view, u3, none) && !endpoint(ADMIN_CGI, view, u1, none));
    CHECK(!endpoint(ADMIN_CGI, admin, u3, none) && !endpoint(ADMIN_CGI, admin, u4, none));
    CHECK(!endpoint(ADMIN_CGI, admin, u5, none) && !endpoint(ADMIN_CGI, admin, u1, info));
    CHECK(!endpoint(ADMIN_CGI, nested, u1, none) && !endpoint(VIEW_CGI, nested, u3, none));
    CHECK(!endpoint(ADMIN_CGI, admin, none, NULL) && !endpoint(ADMIN_CGI, none, u1, NULL));
    return 0;
}

/* What MediaMTX is started with when it must not record and has no Control API. */
static int test_no_record(void) {
    static const char card[] = STORAGE_AREAS_DIR "/SD_DISK/root/r", share[] = STORAGE_AREAS_DIR "/NetworkShare/root/r";
    char   all[PATH_MAX];
    char*  text = NULL;
    size_t len  = 0;
    mkdir(APPDIR, 0755);
    mkdir(APPDIR "/localdata", 0755);
    FILE* f = fopen(CONF_FILE, "w");
    CHECK(f != NULL);
    fprintf(f, "pathDefaults:\n  record: yes\n  recordPath: %s/%%path/%%Y\npaths:\n  hall2:\n    record: yes\n  Hall:\n"
               "    record: yes\n  other:\n    recordPath: %s/%%path/%%Y\n  still:\n    record: no\n"
               "    recordPath: %s/%%path/%%Y\n", card, share, share);
    fclose(f);
    f = fopen(NOREC_FILE, "w");
    fprintf(f, "HDD_DISK\nSD_DISK\n");
    fclose(f);
    get_yaml_record_base(all, sizeof(all));
    CHECK(must_not_record(all) && !must_not_record(share) && !must_not_record("/tmp"));
    f = open_memstream(&text, &len);
    put_camera_env(f);
    fclose(f);
    /* The card is off; what is on the share goes on, and no variable can name Hall. */
    CHECK(strcmp(text, "MTX_PATHDEFAULTS_RECORD=no\nMTX_PATHS_HALL2_RECORD=no\nMTX_PATHS_OTHER_RECORD=yes\n") == 0);
    free(text);
    unlink(NOREC_FILE);
    f = open_memstream(&text, &len);
    put_camera_env(f);
    fclose(f);
    CHECK(text[0] == '\0');
    free(text);
    unlink(CONF_FILE);
    rmdir(APPDIR "/localdata");
    rmdir(APPDIR);
    return 0;
}

/* Without its disk, the folder for recordings is in memory: "missing", whatever is there. */
static int test_missing_disk(void) {
    char folder[256];
    test_disk_away = 1;
    CHECK(strcmp(storage_state(STORAGE_AREAS_DIR "/SD_DISK/root/MediaMTX/recordings", folder, sizeof(folder)), "missing") == 0);
    CHECK(strcmp(storage_state("/tmp", folder, sizeof(folder)), "missing") != 0);
    test_disk_away = 0;
    return 0;
}

/* A server that waits for a reader that has stopped reading is let go at once. */
static void* send_until_error(void* arg) {
    static const char part[65536];
    while (send(*(int*)arg, part, sizeof(part), MSG_NOSIGNAL) > 0)
        ;
    return arg;
}

static int test_stop_answers(void) {
    struct sockaddr_in sa  = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t          len = sizeof(sa);
    int                ls  = socket(AF_INET, SOCK_STREAM, 0);
    int                fd  = socket(AF_INET, SOCK_STREAM, 0);
    pthread_t          thread;
    CHECK(bind(ls, (struct sockaddr*)&sa, sizeof(sa)) == 0 && listen(ls, 1) == 0 &&
          getsockname(ls, (struct sockaddr*)&sa, &len) == 0 && connect(fd, (struct sockaddr*)&sa, sizeof(sa)) == 0);
    int peer = accept(ls, NULL, NULL);
    int slot = answer_begins(fd);
    CHECK(peer >= 0 && slot >= 0);
    CHECK(pthread_create(&thread, NULL, send_until_error, &peer) == 0);
    usleep(300 * 1000); /* until its send waits */
    stop_answers();
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 3;
    CHECK(pthread_timedjoin_np(thread, NULL, &until) == 0);
    stop_answers(); /* called again and again until the disk is free */
    close_answer(fd, slot);
    CHECK(answers[slot] == 0);
    close(peer);
    close(ls);
    return 0;
}

int main(void) {
    if (test_stop_answers())     return 1;
    if (test_no_record())        return 1;
    if (test_missing_disk())     return 1;
    if (test_endpoints())        return 1;
    if (test_url_helpers())      return 1;
    if (test_same_origin())      return 1;
    if (test_mp4_next())         return 1;
    if (test_parse_moov())       return 1;
    if (test_moof_video())       return 1;
    if (test_no_empty_pictures()) return 1;
    if (test_detect_codecs())    return 1;
    if (test_raw_params())       return 1;
    if (test_conf_scalar_line()) return 1;
    if (test_clip_filename())    return 1;
    if (test_resolve_recording()) return 1;
    if (test_is_recording_name()) return 1;
    if (test_get_record_base_unset()) return 1;
    if (test_days()) return 1;
    if (test_folders()) return 1;
    if (test_looks_like_config()) return 1;
    if (test_validate_config())  return 1;
    if (test_path_ready())       return 1;
    printf("all %d checks passed\n", tests_run);
    return 0;
}
