/*
 * Keeps the secrets of mediamtx.yml out of the All settings page. The page gets
 * the file with __kept_<n><style>__ in place of each password, key and token,
 * sends it back with the same words, and the server puts the secrets back.
 */
#ifndef SECRETS_H
#define SECRETS_H

#include <stddef.h>

typedef struct {
    size_t from, to; /* offsets in the text */
    char   style;    /* a: letters and digits, fits anywhere; p: plain; s, d: in ' or " quotes */
} secret_t;

/* 1 for a setting whose value is a secret. ci/settings-schema.py has the same rule. */
int is_secret_key(const char* name, size_t len);

/* Finds the secrets: values of secret settings, passwords and secret parameters
 * in URLs; in comments too. Returns how many, with *out to free, or -1 when one
 * is written in a way this cannot follow (then *line is where) or memory is out
 * (*line is 0). Nothing may be sent to the page after -1. */
int secrets_find(const char* text, secret_t** out, int* line);

/* The text with the words in place of the secrets, to free; NULL as above. */
char* secrets_hide(const char* text, int* line);

/* Puts the secrets of current back into edited. NULL when edited has a word that
 * stands for no secret, or memory is out. */
char* secrets_restore(const char* edited, const char* current);

/* Overwrites every secret of config that is found in msg. */
void secrets_blank(char* msg, const char* config);

#endif
