/*
 * is3_archive - read InstallShield 3 archives (the format of _SETUP.LIB
 * and .Z files, also appended to InstallShield 3 self-extractors) and
 * unpack their files (PKWARE DCL "implode" streams).
 *
 * Written from public, behaviour-level format descriptions; see
 * tools/lt48_extract/README.md. Used by lt48_extract and usb2lt48_setup.
 * Windows XP and later.
 */
#ifndef IS3_ARCHIVE_H
#define IS3_ARCHIVE_H

#include <windows.h>
#include <stdio.h>

#define IS3_MAX_ARCHIVES    16
#define IS3_MAX_PATH        260
#define IS3_DEFAULT_GROUP   "Group1"   /* the file group for the program folder */
#define IS3_DUMP_BYTES      64         /* header bytes shown in a report */

/* Where messages go: a stream, a text buffer, both or neither.
   A NULL Is3Report pointer means silent. */
typedef struct {
    FILE *stream;          /* may be NULL */
    char *text;            /* may be NULL; kept zero-terminated */
    size_t text_size;
    size_t text_used;
} Is3Report;

/* A whole file in memory. */
typedef struct {
    const char *path;
    BYTE *data;
    DWORD size;
} Is3Input;

typedef struct {
    char path[IS3_MAX_PATH];   /* directory\name as stored */
    size_t name_at;            /* where the name starts in path */
    DWORD size, packed_size, data_offset;
    WORD dos_date, dos_time;
} Is3File;

typedef struct {
    DWORD at;                  /* file offset of the archive */
    DWORD size;
    WORD file_count, dir_count;
    Is3File *files;
} Is3Archive;

void is3_report(Is3Report *report, const char *format, ...);
void is3_dump_bytes(Is3Report *report, const Is3Input *input, DWORD offset, DWORD count);

int is3_read_file(const char *path, Is3Input *input, Is3Report *report);
void is3_free_file(Is3Input *input);
WORD is3_get16(const BYTE *p);
DWORD is3_get32(const BYTE *p);

int is3_find_archives(const Is3Input *input, Is3Archive *archives, Is3Report *report);
void is3_free_archives(Is3Archive *archives, int count);
int is3_in_group(const Is3File *file, const char *group);
int is3_safe_relative_path(const char *path);

BYTE *is3_unpack(const Is3Input *input, const Is3Archive *archive, const Is3File *file,
                 Is3Report *report);
int is3_write_file(const char *path, const BYTE *data, DWORD size, WORD dos_date,
                   WORD dos_time, int overwrite, Is3Report *report);
int is3_make_parent_folders(const char *path, Is3Report *report);

int is3_self_test(void);

#endif
