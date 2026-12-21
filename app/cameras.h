/*
 * Cameras added on the Cameras page. They are kept apart from mediamtx.yml, in a
 * file only the app's user can read, and handed to MediaMTX as environment
 * variables when it starts (MTX_PATHS_<NAME>_SOURCE), so the YAML is never
 * rewritten and no login ends up in it.
 */
#ifndef CAMERAS_H
#define CAMERAS_H

#include <stddef.h>
#include <stdio.h>

#define CAMERAS_MAX     32
#define CAMERA_NAME_MAX 32
#define CAMERA_FPS_MAX  240

typedef struct {
    char name[CAMERA_NAME_MAX + 1]; /* a-z and 0-9: MediaMTX splits variable names at _ */
    char host[262];                 /* host, host:port, [ipv6] or [ipv6]:port */
    char user[385];                 /* percent-encoded, may be empty */
    char pass[769];                 /* percent-encoded, may be empty */
    char codec[8];                  /* "", h264 or h265; "" is the camera's default */
    int  fps;                       /* 0: the camera's default */
    int  audio;
} camera_t;

/* As the form sends it: user and password not yet encoded. */
typedef struct {
    const char* name;
    const char* host;
    const char* user;
    const char* pass; /* empty: keep the saved one */
    const char* codec;
    const char* fps;
    const char* audio;
} camera_form_t;

/* Reads the file; a missing one is an empty list. Lines that are not a valid
 * camera are skipped. Returns the number of cameras, -1 on a read error. */
int cameras_load(const char* path, camera_t* cams, int max);

/* Replaces the file atomically, readable by its owner only. 0 or -1. */
int cameras_save(const char* path, const camera_t* cams, int count);

/* Index of the camera with this name, or -1. */
int cameras_find(const camera_t* cams, int count, const char* name);

/* Checks a form and fills cam from it. saved is the camera it replaces, or NULL
 * for a new one. Returns NULL, or what is wrong, for the user. */
const char* camera_from_form(const camera_form_t* form, const camera_t* saved, camera_t* cam);

/* The rtsp:// source URL, login included. 0, or -1 when it does not fit. */
int camera_url(const camera_t* cam, char* out, size_t outsz);

/* Undoes the percent-encoding of a stored user name. */
void camera_decode(const char* in, char* out, size_t outsz);

/* One KEY=VALUE line per variable for the start script. */
void cameras_print_env(FILE* out, const camera_t* cams, int count);

/* Calls each() with the name of every path under "paths:", never with a setting
 * of one. Returns how many, or -1 when the file cannot be read. */
int yaml_paths(const char* yaml_file, void (*each)(const char* name, void* arg), void* arg);

/* 1 when the file has a path of this name under "paths:". */
int yaml_has_path(const char* yaml_file, const char* name);

#endif
