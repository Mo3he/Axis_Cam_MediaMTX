#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* memrchr */
#endif
#include "secrets.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define KEPT      "__kept_"
#define KEPT_LEN  (sizeof(KEPT) - 1)
#define KEPT_MAX  32 /* __kept_<int><style>__ */

struct found {
    secret_t* items;
    int       count, room;
    int       failed;
};

static int ends_with(const char* s, size_t len, const char* end) {
    size_t n = strlen(end);
    return len >= n && strncasecmp(s + len - n, end, n) == 0;
}

int is_secret_key(const char* name, size_t len) {
    static const char* const ends[] = {"pass", "password", "passphrase", "secret", "token"};
    for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++)
        if (ends_with(name, len, ends[i]))
            return 1;
    return 0;
}

static int is_word(int c) {
    return isalnum(c) || c == '_';
}

static void add(struct found* f, const char* text, const char* from, const char* to, char style) {
    if (to <= from || f->failed)
        return;
    if (f->count == f->room) {
        int       room  = f->room ? f->room * 2 : 32;
        secret_t* items = realloc(f->items, (size_t)room * sizeof(*items));
        if (!items) {
            f->failed = 1;
            return;
        }
        f->items = items;
        f->room  = room;
    }
    if (style == 'p') {
        const char* p = from;
        while (p < to && (isalnum((unsigned char)*p) || strchr("._~%$()+;=-", *p)))
            p++;
        if (p == to && isalpha((unsigned char)*from))
            style = 'a';
    }
    f->items[f->count++] = (secret_t){(size_t)(from - text), (size_t)(to - text), style};
}

/* The indent of the next line that holds something, -1 at the end. */
static int next_indent(const char* p) {
    while (*p) {
        size_t n = strspn(p, " ");
        if (!strchr("#\r\n", p[n]) || p[n] == '\0')
            return p[n] ? (int)n : -1;
        p = strchr(p, '\n');
        if (!p)
            return -1;
        p++;
    }
    return -1;
}

/* 1 when the next line that holds something is "name:" or "name: value": then the
 * line above it is the name of a group, such as a path called "topsecret". */
static int next_is_setting(const char* p) {
    int indent = next_indent(p);
    if (indent < 0)
        return 0;
    for (; *p; p++) { /* to that line, over empty ones and comments */
        size_t n = strspn(p, " ");
        if (p[n] && !strchr("#\r\n", p[n])) {
            p += n;
            break;
        }
        p = strchr(p, '\n');
        if (!p)
            return 0;
    }
    size_t n = 0;
    while (is_word((unsigned char)p[n]))
        n++;
    return n && p[n] == ':' && (!p[n + 1] || isspace((unsigned char)p[n + 1]));
}

/* A value that begins at p and ends before end. Returns where it ends, or NULL
 * when it is not written in one piece on this line. */
static const char* secret_value(struct found* f, const char* text, const char* p, const char* end, int flow, int comment) {
    if (*p == '"' || *p == '\'') {
        const char* q = p + 1;
        while (q < end && !(*q == *p && !(*p == '\'' && q + 1 < end && q[1] == '\'')))
            q += (*p == '"' && *q == '\\') || (*p == '\'' && *q == '\'') ? 2 : 1;
        if (q >= end) {
            if (!comment)
                return NULL;
            add(f, text, p + 1, end, 'p');
            return end;
        }
        add(f, text, p + 1, q, *p == '"' ? 'd' : 's');
        return q + 1;
    }
    if (!comment && strchr("|>&*!{[", *p))
        return NULL;
    const char* q = p;
    while (q < end && !(*q == '#' && isspace((unsigned char)q[-1])) && !(flow && strchr(",]}", *q)))
        q++;
    while (q > p && isspace((unsigned char)q[-1]))
        q--;
    if (!(q - p == 1 && *p == '~') && !(q - p == 4 && strncasecmp(p, "null", 4) == 0))
        add(f, text, p, q, 'p');
    return q;
}

/* The secrets of a URL whose "://" is at p. Returns where the URL ends. */
static const char* url_secrets(struct found* f, const char* text, const char* line, const char* p, const char* end) {
    const char* scheme = p;
    while (scheme > line && (isalnum((unsigned char)scheme[-1]) || strchr("+.-", scheme[-1])))
        scheme--;
    char        quote = scheme > line && strchr("\"'", scheme[-1]) ? scheme[-1] : '\0';
    char        style = quote == '"' ? 'd' : quote ? 's' : 'p';
    int         rtmp  = strncasecmp(scheme, "rtmp", 4) == 0;
    const char* from  = p + 3;
    const char* stop  = from;
    while (stop < end && !isspace((unsigned char)*stop) && *stop != quote)
        stop++;

    /* user:password@ is before the first / ? or #. A password can hold those
     * unencoded: MediaMTX refuses it, the file can still have it. */
    const char* host = from + strcspn(from, "/?#");
    if (host > stop)
        host = stop;
    const char* at    = memrchr(from, '@', (size_t)(host - from));
    const char* colon = memchr(from, ':', (size_t)(stop - from));
    if (!at && colon && colon < host && strspn(colon + 1, "0123456789") != (size_t)(host - colon - 1))
        at = memrchr(from, '@', (size_t)(stop - from));
    if (at && colon && colon < at)
        add(f, text, colon + 1, at, style);
    if (at)
        from = at + 1;

    for (const char* q = from; q < stop; q++) {
        if (rtmp && *q == '#') { /* the stream key */
            add(f, text, q + 1, stop, style);
            break;
        }
        if (*q != '?' && *q != '&')
            continue;
        const char* eq = q + 1;
        while (eq < stop && is_word((unsigned char)*eq))
            eq++;
        size_t n = (size_t)(eq - q - 1);
        if (eq == stop || *eq != '=' || !(is_secret_key(q + 1, n) || (n == 8 && strncasecmp(q + 1, "streamid", 8) == 0)))
            continue;
        const char* to = eq + 1;
        while (to < stop && *to != '&' && *to != '#')
            to++;
        add(f, text, eq + 1, to, style);
        q = to - 1;
    }
    return stop;
}

/* turn:user:password:host:port, the old form of an ICE server. */
static const char* turn_secret(struct found* f, const char* text, const char* p, const char* end) {
    const char* user = strchr(p, ':') + 1;
    const char* stop = user;
    int         colons = 0;
    const char* at[4];
    while (stop < end && !isspace((unsigned char)*stop) && !strchr("\"'],", *stop)) {
        if (*stop == ':' && colons < 4)
            at[colons++] = stop;
        stop++;
    }
    if (colons >= 3)
        add(f, text, at[0] + 1, at[1], 'p');
    return stop;
}

/* One line. Returns 0 when a secret cannot be followed. */
static int line_secrets(struct found* f, const char* text, const char* line, const char* end) {
    const char* first = line + strspn(line, " \t");
    int         comment = *first == '#';
    const char* content = first + strspn(first, comment ? "# \t-" : "- ");
    int         flow    = 0;
    for (const char* p = first; p < end;) {
        if (*p == '{' || *p == '[')
            flow = 1;
        int start = p == line || !is_word((unsigned char)p[-1]);
        if (start && is_word((unsigned char)*p)) {
            const char* w = p;
            while (w < end && is_word((unsigned char)*w))
                w++;
            const char* colon = w < end && strchr("\"'", *w) ? w + 1 : w;
            while (colon < end && *colon == ' ')
                colon++;
            const char* v = colon + 1;
            if (colon < end && *colon == ':' && (v == end || isspace((unsigned char)*v)) &&
                is_secret_key(p, (size_t)(w - p))) {
                while (v < end && isspace((unsigned char)*v))
                    v++;
                const char* next = *end ? end + strspn(end, "\r") : end;
                int         more = !comment && next_indent(*next ? next + 1 : next) > (int)(content - line);
                if (v == end || *v == '#') {
                    if (more && !next_is_setting(*next ? next + 1 : next))
                        return 0;
                    p = v; /* a comment can hold a secret too */
                    continue;
                }
                v = secret_value(f, text, v, end, flow || p > content + 1, comment);
                if (!v || (more && !flow))
                    return 0;
                p = v;
                continue;
            }
            if ((w - p == 4 && strncmp(p, "turn", 4) == 0) || (w - p == 5 && strncmp(p, "turns", 5) == 0)) {
                if (w < end && *w == ':' && w[1] != '/') {
                    p = turn_secret(f, text, p, end);
                    continue;
                }
            }
            p = w;
            continue;
        }
        if (end - p > 3 && strncmp(p, "://", 3) == 0) {
            p = url_secrets(f, text, line, p, end);
            continue;
        }
        p++;
    }
    return 1;
}

int secrets_find(const char* text, secret_t** out, int* line) {
    struct found f = {0};
    int          n = 0;
    *line          = 0;
    for (const char* p = text; *p;) {
        const char* end = p + strcspn(p, "\n");
        const char* cut = end > p && end[-1] == '\r' ? end - 1 : end;
        n++;
        if (!line_secrets(&f, text, p, cut)) {
            *line    = n;
            f.failed = 1;
        }
        if (f.failed) {
            free(f.items);
            *out = NULL;
            return -1;
        }
        p = *end ? end + 1 : end;
    }
    *out = f.items;
    return f.count;
}

char* secrets_hide(const char* text, int* line) {
    secret_t* items;
    int       n = secrets_find(text, &items, line);
    if (n < 0)
        return NULL;
    const char* taken = strstr(text, KEPT);
    char*       out   = taken ? NULL : malloc(strlen(text) + (size_t)n * KEPT_MAX + 1);
    if (taken) /* a word of ours in the file itself could not be told apart */
        for (const char* p = text; p <= taken; p++)
            *line += *p == '\n' || p == text;
    if (out) {
        size_t at = 0, o = 0;
        for (int i = 0; i < n; i++) {
            memcpy(out + o, text + at, items[i].from - at);
            o += items[i].from - at;
            o += (size_t)sprintf(out + o, KEPT "%d%c__", i, items[i].style);
            at = items[i].to;
        }
        strcpy(out + o, text + at);
    }
    free(items);
    return out;
}

char* secrets_restore(const char* edited, const char* current) {
    secret_t* items;
    int       line;
    int       n = secrets_find(current, &items, &line);
    if (n < 0)
        return NULL;
    char*  out = NULL;
    size_t len = 0;
    FILE*  f   = open_memstream(&out, &len);
    int    ok  = f != NULL;
    while (ok && *edited) {
        const char* word = strstr(edited, KEPT);
        if (!word) {
            fputs(edited, f);
            break;
        }
        fwrite(edited, 1, (size_t)(word - edited), f);
        char*       rest;
        const char* number = word + KEPT_LEN;
        long        i      = isdigit((unsigned char)*number) ? strtol(number, &rest, 10) : -1;
        ok                 = i >= 0 && i < n && rest[0] == items[i].style && rest[1] == '_' && rest[2] == '_';
        if (ok) {
            fwrite(current + items[i].from, 1, items[i].to - items[i].from, f);
            edited = rest + 3;
        }
    }
    if (f && fclose(f) != 0)
        ok = 0;
    free(items);
    if (!ok) {
        free(out);
        return NULL;
    }
    return out;
}

void secrets_blank(char* msg, const char* config) {
    secret_t* items;
    int       line;
    int       n = secrets_find(config, &items, &line);
    for (int i = 0; i < n; i++) {
        size_t len = items[i].to - items[i].from;
        if (len < 4) /* would blank ordinary words */
            continue;
        for (char* p = msg; *p; p++)
            if (strncmp(p, config + items[i].from, len) == 0)
                memset(p, '*', len);
    }
    if (n >= 0)
        free(items);
}
