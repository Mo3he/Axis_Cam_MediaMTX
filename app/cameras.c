#include "cameras.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int copy(char* out, size_t outsz, const char* in) {
    size_t n = strlen(in);
    if (n >= outsz)
        return -1;
    memcpy(out, in, n + 1);
    return 0;
}

static int valid_name(const char* s) {
    size_t n = strlen(s);
    if (strcmp(s, "all") == 0) /* MediaMTX's old name of all_others */
        return 0;
    return n > 0 && n <= CAMERA_NAME_MAX && strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789") == n;
}

static int valid_port(const char* s) {
    size_t n = strlen(s);
    if (n == 0 || n > 5 || strspn(s, "0123456789") != n)
        return 0;
    int port = atoi(s);
    return port > 0 && port <= 65535;
}

static int valid_host(const char* s) {
    size_t n;
    if (*s == '[') {
        n = strspn(s + 1, "0123456789abcdefABCDEF:.");
        if (n < 2 || s[n + 1] != ']')
            return 0;
        s += n + 2;
    } else {
        n = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-");
        if (n == 0 || n > 253 || *s == '-' || *s == '.')
            return 0;
        s += n;
    }
    return *s == '\0' || (*s == ':' && valid_port(s + 1));
}

static int valid_codec(const char* s) {
    return !*s || strcmp(s, "h264") == 0 || strcmp(s, "h265") == 0;
}

static int parse_fps(const char* s) {
    size_t n = strlen(s);
    if (n == 0)
        return 0;
    if (n > 3 || strspn(s, "0123456789") != n || atoi(s) > CAMERA_FPS_MAX)
        return -1;
    return atoi(s);
}

static int unreserved(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("-._~", c));
}

/* Only what encode() writes: anything else in the file is damage. */
static int valid_encoded(const char* s) {
    for (; *s; s++) {
        if (*s == '%') {
            if (!isxdigit((unsigned char)s[1]) || !isxdigit((unsigned char)s[2]))
                return 0;
            s += 2;
        } else if (!unreserved((unsigned char)*s)) {
            return 0;
        }
    }
    return 1;
}

static int encode(const char* in, char* out, size_t outsz) {
    size_t o = 0;
    for (; *in; in++) {
        unsigned char c    = (unsigned char)*in;
        size_t        need = unreserved(c) ? 1 : 3;
        if (o + need >= outsz)
            return -1;
        if (need == 1)
            out[o] = (char)c;
        else
            snprintf(out + o, outsz - o, "%%%02X", c);
        o += need;
    }
    out[o] = '\0';
    return 0;
}

void camera_decode(const char* in, char* out, size_t outsz) {
    size_t o = 0;
    while (*in && o + 1 < outsz) {
        if (in[0] == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            const char hex[3] = {in[1], in[2], '\0'};
            out[o++]          = (char)strtol(hex, NULL, 16);
            in += 3;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = '\0';
}

static int has_control(const char* s) {
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7f)
            return 1;
    return 0;
}

static int parse_line(char* line, camera_t* cam) {
    char* field[8];
    int   n = 0;
    line[strcspn(line, "\r\n")] = '\0';
    for (char* p = line; p && n < 8; n++) {
        field[n] = p;
        p        = strchr(p, '\t');
        if (p)
            *p++ = '\0';
        else if (n < 7)
            return 0;
    }
    memset(cam, 0, sizeof(*cam));
    cam->fps    = parse_fps(field[5]);
    cam->audio  = strcmp(field[6], "1") == 0;
    cam->record = strcmp(field[7], "1") == 0;
    return valid_name(field[0]) && valid_host(field[1]) && valid_encoded(field[2]) && valid_encoded(field[3]) &&
           valid_codec(field[4]) && cam->fps >= 0 && copy(cam->name, sizeof(cam->name), field[0]) == 0 &&
           copy(cam->host, sizeof(cam->host), field[1]) == 0 && copy(cam->user, sizeof(cam->user), field[2]) == 0 &&
           copy(cam->pass, sizeof(cam->pass), field[3]) == 0 && copy(cam->codec, sizeof(cam->codec), field[4]) == 0;
}

int cameras_load(const char* path, camera_t* cams, int max) {
    FILE* f = fopen(path, "r");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    char line[2048];
    int  count = 0;
    while (count < max && fgets(line, sizeof(line), f))
        if (line[0] != '#' && parse_line(line, &cams[count]) && cameras_find(cams, count, cams[count].name) < 0)
            count++;
    int failed = ferror(f);
    fclose(f);
    return failed ? -1 : count;
}

/* A new file next to path, readable by its owner only; replace_file() puts it in place. */
static FILE* open_new(const char* path, char* tmp, size_t tmpsz) {
    if (snprintf(tmp, tmpsz, "%s.tmp", path) >= (int)tmpsz)
        return NULL;
    unlink(tmp); /* so the mode below is the one it gets */
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        return NULL;
    FILE* f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        unlink(tmp);
    }
    return f;
}

static int replace_file(FILE* f, const char* tmp, const char* path) {
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok     = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int cameras_save(const char* path, const camera_t* cams, int count) {
    char  tmp[512];
    FILE* f = open_new(path, tmp, sizeof(tmp));
    if (!f)
        return -1;
    fputs("# Cameras from the Cameras page: name, address, user, password, codec, fps, audio, record\n", f);
    for (int i = 0; i < count; i++) {
        const camera_t* c = &cams[i];
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%d\t%d\t%d\n", c->name, c->host, c->user, c->pass, c->codec, c->fps, c->audio, c->record);
    }
    return replace_file(f, tmp, path);
}

/* The name of a folder, never a way out of STORAGE_AREAS_DIR. */
static int valid_area(const char* s) {
    size_t n = strlen(s);
    return n > 0 && n <= STORAGE_AREA_MAX &&
           strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == n;
}

const char* storage_from_form(const char* area, const char* days, storage_t* storage) {
    size_t n = strlen(days);
    memset(storage, 0, sizeof(*storage));
    if (*area && (!valid_area(area) || copy(storage->area, sizeof(storage->area), area) != 0))
        return "Choose a disk from the list.";
    if (n == 0 || n > 4 || strspn(days, "0123456789") != n || atoi(days) > STORAGE_DAYS_MAX)
        return "The number of days must be 0 to 3650.";
    storage->days = atoi(days);
    return NULL;
}

int storage_load(const char* path, storage_t* storage) {
    char  line[128] = "";
    FILE* f         = fopen(path, "r");
    memset(storage, 0, sizeof(*storage));
    if (!f)
        return 0;
    char* got = fgets(line, sizeof(line), f);
    fclose(f);
    char* tab = got ? strchr(line, '\t') : NULL;
    if (!tab)
        return 0;
    *tab++                    = '\0';
    tab[strcspn(tab, "\r\n")] = '\0';
    if (storage_from_form(line, tab, storage) == NULL)
        return 1;
    memset(storage, 0, sizeof(*storage));
    return 0;
}

int storage_save(const char* path, const storage_t* storage) {
    char  tmp[512];
    FILE* f = open_new(path, tmp, sizeof(tmp));
    if (!f)
        return -1;
    fprintf(f, "%s\t%d\n", storage->area, storage->days);
    return replace_file(f, tmp, path);
}

void storage_base(const storage_t* storage, char* out, size_t outsz) {
    /* Only root is the disk; what is above it is memory. */
    int n = *storage->area ? snprintf(out, outsz, STORAGE_AREAS_DIR "/%s/root/MediaMTX/recordings", storage->area) : 0;
    if (n <= 0 || (size_t)n >= outsz)
        out[0] = '\0';
}

int cameras_find(const camera_t* cams, int count, const char* name) {
    for (int i = 0; i < count; i++)
        if (strcmp(cams[i].name, name) == 0)
            return i;
    return -1;
}

const char* camera_from_form(const camera_form_t* form, const camera_t* saved, camera_t* cam) {
    memset(cam, 0, sizeof(*cam));
    if (!valid_name(form->name) || copy(cam->name, sizeof(cam->name), form->name) != 0)
        return "The name can have only lowercase letters and digits, 32 at most, and cannot be \"all\".";
    if (!valid_host(form->host) || copy(cam->host, sizeof(cam->host), form->host) != 0)
        return "The address must be an IP address or a host name, with :port if it is not 554.";
    if (has_control(form->user) || has_control(form->pass))
        return "The user name and password cannot have line breaks or tabs.";
    if (encode(form->user, cam->user, sizeof(cam->user)) != 0)
        return "The user name is too long.";
    if (encode(form->pass, cam->pass, sizeof(cam->pass)) != 0)
        return "The password is too long.";
    if (!*form->pass && saved && *saved->pass) {
        /* The saved password goes only where it went before: otherwise a new
         * address would be a way to have it sent somewhere and read there. */
        if (strcmp(cam->host, saved->host) != 0 || strcmp(cam->user, saved->user) != 0)
            return "Type the password again when you change the address or the user name.";
        memcpy(cam->pass, saved->pass, sizeof(cam->pass));
    }
    if (!*cam->user != !*cam->pass)
        return "Fill in both the user name and the password.";
    if (!valid_codec(form->codec) || copy(cam->codec, sizeof(cam->codec), form->codec) != 0)
        return "The codec must be H.264 or H.265.";
    cam->fps = parse_fps(form->fps);
    if (cam->fps < 0)
        return "The frame rate must be a number up to 240, or empty.";
    cam->audio  = strcmp(form->audio, "1") == 0;
    cam->record = strcmp(form->record, "1") == 0;
    return NULL;
}

int camera_url(const camera_t* cam, char* out, size_t outsz) {
    char fps[24] = "";
    if (cam->fps > 0)
        snprintf(fps, sizeof(fps), "&fps=%d", cam->fps);
    int n = snprintf(out,
                     outsz,
                     "rtsp://%s%s%s%s%s/axis-media/media.amp?audio=%d%s%s%s",
                     cam->user,
                     *cam->user ? ":" : "",
                     cam->pass,
                     *cam->user ? "@" : "",
                     cam->host,
                     cam->audio,
                     *cam->codec ? "&videocodec=" : "",
                     cam->codec,
                     fps);
    return n > 0 && (size_t)n < outsz ? 0 : -1;
}

static void upper_name(const char* name, char* out) {
    for (; *name; name++)
        *out++ = (char)toupper((unsigned char)*name);
    *out = '\0';
}

/* base: empty when mediamtx.yml has recordPath. days: -1 for what mediamtx.yml says. */
static void print_record_env(FILE* out, const char* upper, const char* base, int record, int days) {
    if (*base)
        fprintf(out, "MTX_PATHS_%s_RECORDPATH=%s/%%path/%%Y-%%m-%%d_%%H-%%M-%%S-%%f_%%z\n", upper, base);
    fprintf(out, "MTX_PATHS_%s_RECORD=%s\n", upper, record ? "yes" : "no");
    if (!record)
        fprintf(out, "MTX_PATHS_%s_RECORDDELETEAFTER=0s\n", upper);
    else if (days >= 0)
        fprintf(out, "MTX_PATHS_%s_RECORDDELETEAFTER=%dh\n", upper, days * 24);
}

void cameras_print_env(FILE* out, const camera_t* cams, int count, const storage_t* storage, int yaml_path) {
    char base[256] = "";
    if (storage)
        storage_base(storage, base, sizeof(base));
    for (int i = 0; i < count; i++) {
        char url[2048], upper[CAMERA_NAME_MAX + 1];
        if (camera_url(&cams[i], url, sizeof(url)) != 0)
            continue;
        upper_name(cams[i].name, upper);
        /* UDP loses packets from the device's own sensor (see README). */
        fprintf(out, "MTX_PATHS_%s_SOURCE=%s\nMTX_PATHS_%s_RTSPTRANSPORT=tcp\n", upper, url, upper);
        /* Without Record the folder is still given, and nothing is deleted: what
         * was recorded before stays, and can be played. Both are always written,
         * or pathDefaults would record, or delete it after a day. */
        int recorded = cams[i].record && (yaml_path || *base);
        print_record_env(out, upper, yaml_path ? "" : base, recorded, storage ? storage->days : -1);
    }
}

void cameras_print_removed(FILE* out, char (*names)[CAMERA_NAME_MAX + 1], int count, const storage_t* storage, int yaml_path) {
    char base[256] = "";
    if (storage && !yaml_path)
        storage_base(storage, base, sizeof(base));
    for (int i = 0; i < count; i++) {
        char upper[CAMERA_NAME_MAX + 1];
        upper_name(names[i], upper);
        fprintf(out, "MTX_PATHS_%s_SOURCE=publisher\n", upper);
        print_record_env(out, upper, base, 0, 0);
    }
}

int names_load(const char* path, char (*names)[CAMERA_NAME_MAX + 1], int max) {
    char  line[256];
    int   count = 0;
    FILE* f     = fopen(path, "r");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    while (count < max && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (valid_name(line))
            strcpy(names[count++], line);
    }
    int bad = ferror(f);
    fclose(f);
    return bad ? -1 : count;
}

int names_save(const char* path, char (*names)[CAMERA_NAME_MAX + 1], int count) {
    char  tmp[512];
    FILE* f = open_new(path, tmp, sizeof(tmp));
    if (!f)
        return -1;
    for (int i = 0; i < count; i++)
        fprintf(f, "%s\n", names[i]);
    return replace_file(f, tmp, path);
}

/* The value behind "key:", without its comment and quotes. 0 when p is another key. */
static int value_of(const char* p, const char* key, char* out, size_t outsz) {
    size_t n = strlen(key);
    if (strncmp(p, key, n) != 0 || p[n] != ':' || !(p[n + 1] == '\0' || isspace((unsigned char)p[n + 1])))
        return 0;
    p += n + 1;
    p += strspn(p, " \t");
    char        quote = *p == '"' || *p == '\'' ? *p++ : '\0';
    const char* end   = p;
    while (*end && *end != '\r' && *end != '\n' && *end != quote &&
           !(!quote && *end == '#' && isspace((unsigned char)end[-1])))
        end++;
    while (!quote && end > p && isspace((unsigned char)end[-1]))
        end--;
    n = (size_t)(end - p) < outsz ? (size_t)(end - p) : outsz - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 1;
}

int yaml_setting(const char* yaml_file, const char* path, const char* key, char* out, size_t outsz) {
    FILE* f = fopen(yaml_file, "r");
    out[0]  = '\0';
    if (!f)
        return 0;
    char   line[1024];
    int    found = 0, in_section = 0, in_path = 0;
    size_t names = 0, inner = 0;
    while (!found && fgets(line, sizeof(line), f)) {
        size_t n = strspn(line, " ");
        char*  p = line + n;
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == '\0')
            continue;
        if (n == 0) {
            in_section = path && strncmp(p, *path ? "paths:" : "pathDefaults:", *path ? 6 : 13) == 0;
            in_path    = in_section && !*path;
            names = inner = 0;
            if (!path)
                found = value_of(p, key, out, outsz);
            continue;
        }
        if (!in_section)
            continue;
        if (*path) {
            if (!names)
                names = n;
            if (n <= names) {
                char  quote = *p == '"' || *p == '\'' ? *p++ : '\0';
                char* end   = strchr(p, quote ? quote : ':');
                in_path     = end && (size_t)(end - p) == strlen(path) && strncmp(p, path, strlen(path)) == 0;
                inner       = 0;
                continue;
            }
        }
        if (!in_path)
            continue;
        if (!inner)
            inner = n;
        if (n == inner)
            found = value_of(p, key, out, outsz);
    }
    fclose(f);
    return found;
}

int yaml_paths(const char* yaml_file, void (*each)(const char* name, void* arg), void* arg) {
    FILE* f = fopen(yaml_file, "r");
    if (!f)
        return -1;
    char   line[1024];
    int    in_paths = 0, count = 0;
    size_t indent = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t n = strspn(line, " ");
        char*  p = line + n;
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == '\0')
            continue;
        if (n == 0) {
            in_paths = strncmp(p, "paths:", 6) == 0;
            indent   = 0;
            continue;
        }
        if (!in_paths)
            continue;
        if (indent == 0)
            indent = n;
        if (n != indent)
            continue;
        char  quote = *p == '"' || *p == '\'' ? *p++ : '\0';
        char* end   = strchr(p, quote ? quote : ':');
        if (!end || end == p || (quote && end[1] != ':'))
            continue;
        *end = '\0';
        each(p, arg);
        count++;
    }
    fclose(f);
    return count;
}

struct search {
    const char* name;
    int         found;
};

static void compare_name(const char* name, void* arg) {
    struct search* s = arg;
    s->found |= strcmp(name, s->name) == 0;
}

int yaml_has_path(const char* yaml_file, const char* name) {
    struct search s = {name, 0};
    yaml_paths(yaml_file, compare_name, &s);
    return s.found;
}
