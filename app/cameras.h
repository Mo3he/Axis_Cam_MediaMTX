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
#define STORAGE_AREA_MAX 63
#define STORAGE_DAYS_MAX 3650
#define STORAGE_AREAS_DIR "/var/spool/storage/areas"

typedef struct {
    char name[CAMERA_NAME_MAX + 1]; /* a-z and 0-9: MediaMTX splits variable names at _ */
    char host[262];                 /* host, host:port, [ipv6] or [ipv6]:port */
    char user[385];                 /* percent-encoded, may be empty */
    char pass[769];                 /* percent-encoded, may be empty */
    char codec[8];                  /* "", h264 or h265; "" is the camera's default */
    int  fps;                       /* 0: the camera's default */
    int  audio;
    int  record;
} camera_t;

/* Where cameras with record set are kept, and for how long. */
typedef struct {
    char area[STORAGE_AREA_MAX + 1]; /* a disk under STORAGE_AREAS_DIR; empty: none chosen */
    int  days;                       /* 0: never deleted */
} storage_t;

/* As the form sends it: user and password not yet encoded. */
typedef struct {
    const char* name;
    const char* host;
    const char* user;
    const char* pass; /* empty: keep the saved one */
    const char* codec;
    const char* fps;
    const char* audio;
    const char* record;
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

/* Reads the file. 1, or 0 when nothing (valid) is saved: then storage is empty. */
int storage_load(const char* path, storage_t* storage);

/* Replaces the file atomically. 0 or -1. */
int storage_save(const char* path, const storage_t* storage);

/* Checks what the form sent. Whether the disk is there is for the caller.
 * Returns NULL, or what is wrong, for the user. */
const char* storage_from_form(const char* area, const char* days, storage_t* storage);

/* The folder for recordings on the chosen disk; empty when none is chosen. */
void storage_base(const storage_t* storage, char* out, size_t outsz);

/* One KEY=VALUE line per variable for the start script. storage is NULL when none
 * was saved. yaml_path: mediamtx.yml sets recordPath, which is then used. A
 * camera without either is not recorded: MediaMTX's own default is no disk. */
void cameras_print_env(FILE* out, const camera_t* cams, int count, const storage_t* storage, int yaml_path);

/* The same for cameras that were removed: MediaMTX gets a path for each, so that
 * their recordings can be played and all_others does not delete them. */
void cameras_print_removed(FILE* out, char (*names)[CAMERA_NAME_MAX + 1], int count, const storage_t* storage, int yaml_path);

/* A list of names, one on each line. As cameras_load() and cameras_save(). */
int names_load(const char* path, char (*names)[CAMERA_NAME_MAX + 1], int max);
int names_save(const char* path, char (*names)[CAMERA_NAME_MAX + 1], int count);

/* One value of the file: of the server (path is NULL), of pathDefaults (path is
 * "") or of a path. Returns 0, and an empty out, when it is not set there. */
int yaml_setting(const char* yaml_file, const char* path, const char* key, char* out, size_t outsz);

/* Calls each() with the name of every path under "paths:", never with a setting
 * of one. Returns how many, or -1 when the file cannot be read. */
int yaml_paths(const char* yaml_file, void (*each)(const char* name, void* arg), void* arg);

/* 1 when the file has a path of this name under "paths:". */
int yaml_has_path(const char* yaml_file, const char* name);

#endif
