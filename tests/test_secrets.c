/* Tests of app/secrets.c: no secret may reach the All settings page, and the file
 * must come back from it as it was. */
#include "../app/secrets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_run = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        tests_run++;                                                        \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                       \
        }                                                                   \
    } while (0)

/* Every secret below has "SEC" in it. */
static const char* CONF =
    "logLevel: info\n"
    "authInternalUsers:\n"
    "  - user: any\n"
    "    pass:\n"
    "  - user: a\n"
    "    pass: SECplain # note\n"
    "  - {user: b, pass: 'SEC, it''s'}\n"
    "  - user: c\n"
    "    pass: \"SEC \\\" quoted\"\n"
    "paths:\n"
    "  cam: # rtsp://u:SECcomment@h/x\n"
    "    source: rtsp://root:SEC%21@10.0.0.1/x?a=1\n"
    "    srtReadPassphrase: SECsrt\n"
    "    #srtPublishPassphrase: SECold\n"
    "  two:\n"
    "    source: 'srt://h:1?streamid=x&passphrase=SECparam&mode=caller'\n";

static int test_round_trip(void) {
    int   line   = 0;
    char* hidden = secrets_hide(CONF, &line);
    CHECK(hidden != NULL);
    CHECK(!strstr(hidden, "SEC"));
    CHECK(strstr(hidden, "user: any\n    pass:\n")); /* none set stays visible as none */
    CHECK(strstr(hidden, "rtsp://root:__kept_") && strstr(hidden, "@10.0.0.1/x?a=1"));
    char* back = secrets_restore(hidden, CONF);
    CHECK(back && strcmp(back, CONF) == 0);
    free(back);
    free(hidden);
    return 0;
}

static int test_restore(void) {
    /* A word that stands for nothing is refused, not written to the file. */
    CHECK(!secrets_restore("a: __kept_99p__\n", CONF));
    CHECK(!secrets_restore("a: __kept_0p__\n", "logLevel: info\n"));
    char* s = secrets_restore("logLevel: info\n", CONF);
    CHECK(s && strcmp(s, "logLevel: info\n") == 0);
    free(s);
    return 0;
}

static int test_refused(void) {
    /* A secret over several lines cannot be followed: nothing is shown. */
    int   line   = 0;
    char* hidden = secrets_hide("a: 1\nsrtReadPassphrase: |\n  SECblock\n", &line);
    CHECK(!hidden && line == 2);
    CHECK(!secrets_hide("a: 1\npass:\n  SECnext\n", &line) && line == 2);
    CHECK(!secrets_hide("a: 1\npass: # x\n\n  # y\n  'SECnext'\n", &line) && line == 2);
    CHECK(!secrets_hide("a: 1\npass:\n  - SECnext\n", &line) && line == 2);
    return 0;
}

static int test_path_names(void) {
    /* A path can be called anything; the settings below it are looked at. */
    int   line   = 0;
    char* hidden = secrets_hide("paths:\n  topsecret: # rtsp://u:SECc@h/\n\n    # note\n    source: rtsp://u:SEC1@h/\n"
                                "  token:\n    srtReadPassphrase: 'SEC2'\n  pass:\n  other:\n    record: yes\n",
                                &line);
    CHECK(hidden && !strstr(hidden, "SEC") && strstr(hidden, "topsecret: #"));
    free(hidden);
    return 0;
}

static int test_keys(void) {
    CHECK(is_secret_key("pass", 4) && is_secret_key("srtReadPassphrase", 17) && is_secret_key("rtspDemuxPassword", 17));
    CHECK(!is_secret_key("passive", 7) && !is_secret_key("user", 4) && !is_secret_key("rtspServerKey", 13));
    return 0;
}

static int test_blank(void) {
    char msg[] = "ERR: invalid source: 'rtsp://root:SEC%21@10.0.0.1/x?a=1', SECplain";
    secrets_blank(msg, CONF);
    CHECK(!strstr(msg, "SEC") && strstr(msg, "ERR: invalid source"));
    return 0;
}

int main(void) {
    if (test_round_trip() || test_restore() || test_refused() || test_path_names() || test_keys() || test_blank())
        return 1;
    printf("secrets: %d checks passed\n", tests_run);
    return 0;
}
