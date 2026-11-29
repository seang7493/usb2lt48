/*
 * lt48_extract - take the LabTool-48 application's files out of its old
 * InstallShield self-extracting installer without running the installer.
 *
 * Usage:
 *   lt48_extract --probe INSTALLER
 *       Describe the file: executable layout, version resource, data
 *       appended after the executable image, and where known archive
 *       signatures occur. Reads only; prints no file contents beyond short
 *       header dumps. Run this first and keep its output with any report.
 *   lt48_extract --list INSTALLER
 *       List the InstallShield 3 archives found in the file and the files
 *       in each (size, packed size, date, path).
 *   lt48_extract --extract INSTALLER OUTDIR [--group NAME | --all] [--force]
 *       Unpack the application's files straight into OUTDIR: those in the
 *       archive directory Group1 (the file group the installer copies to
 *       the program folder), or in directory NAME with --group. With
 *       --all, every file of every archive into
 *       OUTDIR\archive-N\<directory>\. Existing files are not overwritten
 *       unless --force is given.
 *   lt48_extract --self-test
 *       Check the decompressor's tables and a known stream.
 *
 * The installer is an InstallShield 3 self-extractor: a small executable
 * followed by InstallShield 3 archives (the format of _SETUP.LIB and
 * .Z files). Archives are found by their signature and checked field by
 * field; each file in them is one PKWARE DCL "implode" stream. Both
 * formats are implemented here from public, behaviour-level descriptions
 * (see README.md). Anything that does not fit is reported with the
 * offending header bytes, so the format can be corrected from the report.
 *
 * Build (32-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\lt48_extract\lt48_extract.c tools\common\is3_archive.c version.lib
 */
#include "is3_archive.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Limits and constants                                                */
/* ------------------------------------------------------------------ */

#define MAX_HITS_SHOWN      8      /* offsets printed per signature       */
#define HEADER_DUMP_BYTES   64     /* bytes dumped at the overlay / hits  */
#define DOS_HEADER_SIZE     0x40
#define DOS_LFANEW_OFFSET   0x3C
#define PE_SECTION_SIZE     40

static Is3Report console;          /* listings and reports: stdout */
static Is3Report console_errors;   /* problems: stderr */

/* ------------------------------------------------------------------ */
/* Executable layout                                                   */
/* ------------------------------------------------------------------ */

/*
 * probe_executable - print the MZ/NE/PE layout.
 * In:  file. Out: returns the end of the executable image in the file
 * (where appended data starts), or 0 if it is no executable or the
 * end cannot be found (NE: not worked out).
 */
static DWORD probe_executable(const Is3Input *file)
{
    DWORD lfanew, pe, sections_at, image_end = 0;
    WORD section_count, optional_size, i;

    if (file->size < DOS_HEADER_SIZE || file->data[0] != 'M' || file->data[1] != 'Z') {
        printf("Executable: no (no MZ header)\n");
        return 0;
    }
    lfanew = is3_get32(file->data + DOS_LFANEW_OFFSET);
    if (lfanew + 4 > file->size) {
        printf("Executable: DOS only (e_lfanew %08lX beyond the file)\n", lfanew);
        return 0;
    }
    if (file->data[lfanew] == 'N' && file->data[lfanew + 1] == 'E') {
        printf("Executable: 16-bit NE (header at %08lX)\n", lfanew);
        return 0;
    }
    if (memcmp(file->data + lfanew, "PE\0\0", 4) != 0) {
        printf("Executable: DOS only (no PE/NE header at %08lX)\n", lfanew);
        return 0;
    }
    pe = lfanew + 4;
    if (pe + 20 > file->size) return 0;
    section_count = is3_get16(file->data + pe + 2);
    optional_size = is3_get16(file->data + pe + 16);
    printf("Executable: 32-bit PE, machine %04X, %u sections, timestamp %08lX\n",
           is3_get16(file->data + pe), section_count, is3_get32(file->data + pe + 4));
    sections_at = pe + 20 + optional_size;
    for (i = 0; i < section_count; i++) {
        const BYTE *s = file->data + sections_at + (DWORD)i * PE_SECTION_SIZE;
        DWORD raw_size, raw_at;
        char name[9];
        if (sections_at + (DWORD)(i + 1) * PE_SECTION_SIZE > file->size) break;
        memcpy(name, s, 8);
        name[8] = 0;
        raw_size = is3_get32(s + 16);
        raw_at = is3_get32(s + 20);
        printf("  section %-8s file %08lX..%08lX\n", name, raw_at, raw_at + raw_size);
        if (raw_size && raw_at + raw_size > image_end) image_end = raw_at + raw_size;
    }
    return image_end;
}

/*
 * probe_version_resource - print the version resource strings that tell
 * which InstallShield (or other) self-extractor this is.
 */
static void probe_version_resource(const char *path)
{
    static const char *const keys[] = {
        "CompanyName", "FileDescription", "FileVersion", "ProductName",
        "ProductVersion", "InternalName", "OriginalFilename", "LegalCopyright"
    };
    DWORD dummy, size, i;
    BYTE *info;
    struct { WORD language, codepage; } *translation;
    UINT translation_size;

    size = GetFileVersionInfoSizeA(path, &dummy);
    if (!size) {
        printf("Version resource: none\n");
        return;
    }
    info = (BYTE *)malloc(size);
    if (!info || !GetFileVersionInfoA(path, 0, size, info)) {
        printf("Version resource: unreadable\n");
        free(info);
        return;
    }
    printf("Version resource:\n");
    if (!VerQueryValueA(info, "\\VarFileInfo\\Translation", (void **)&translation,
                        &translation_size) || translation_size < 4) {
        printf("  (no translation table)\n");
        free(info);
        return;
    }
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        char query[96];
        char *value;
        UINT value_size;
        sprintf(query, "\\StringFileInfo\\%04x%04x\\%s",
                translation->language, translation->codepage, keys[i]);
        if (VerQueryValueA(info, query, (void **)&value, &value_size) && value_size)
            printf("  %-16s %s\n", keys[i], value);
    }
    free(info);
}

/* ------------------------------------------------------------------ */
/* Signature scan                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    const char *bytes;
    DWORD length;
    int dump;          /* dump the bytes at the first hits */
    int ignore_case;   /* text names: match any case */
} Signature;

static const Signature signatures[] = {
    { "InstallShield 3 archive (.Z, _SETUP.LIB)", "\x13\x5D\x65\x8C", 4, 1, 0 },
    { "InstallShield 5+ cabinet (ISc()",           "ISc(",             4, 1, 0 },
    { "Microsoft cabinet (MSCF)",                  "MSCF\0\0\0\0",     8, 1, 0 },
    { "ZIP local header",                          "PK\x03\x04",       4, 1, 0 },
    { "OLE compound file (.msi)",                  "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8, 1, 0 },
    { "RAR archive",                               "Rar!",             4, 1, 0 },
    { "text InstallShield",                        "InstallShield",   13, 0, 1 },
    { "text _SETUP.LIB",                           "_SETUP.LIB",      10, 0, 1 },
    { "text DATA.Z",                               "DATA.Z",           6, 0, 1 },
    { "text DATA1.CAB",                            "DATA1.CAB",        9, 0, 1 },
    { "text DATA1.HDR",                            "DATA1.HDR",        9, 0, 1 },
    { "text SETUP.INS",                            "SETUP.INS",        9, 0, 1 },
    { "text SETUP.INX",                            "SETUP.INX",        9, 0, 1 },
    { "text _INST32I.EX_",                         "_INST32I.EX_",    12, 0, 1 },
    { "text PackageForTheWeb",                     "PackageForTheWeb", 16, 0, 1 },
};

/*
 * matches_at - 1 if the signature occurs at offset.
 */
static int matches_at(const Is3Input *file, DWORD offset, const Signature *sig)
{
    DWORD i;
    if (offset + sig->length > file->size) return 0;
    for (i = 0; i < sig->length; i++) {
        BYTE a = file->data[offset + i], b = (BYTE)sig->bytes[i];
        if (sig->ignore_case && a >= 'a' && a <= 'z') a = (BYTE)(a - 'a' + 'A');
        if (sig->ignore_case && b >= 'a' && b <= 'z') b = (BYTE)(b - 'a' + 'A');
        if (a != b) return 0;
    }
    return 1;
}

/*
 * scan_signatures - print, for every signature, how often it occurs and
 * the first offsets; dump the header bytes at the first two hits.
 */
static void scan_signatures(const Is3Input *file)
{
    DWORD s, offset;
    printf("Signatures:\n");
    for (s = 0; s < sizeof signatures / sizeof signatures[0]; s++) {
        const Signature *sig = &signatures[s];
        DWORD hits = 0, dumped = 0;
        for (offset = 0; offset + sig->length <= file->size; offset++) {
            if (!matches_at(file, offset, sig)) continue;
            if (hits == 0) printf("  %s:\n", sig->name);
            if (hits < MAX_HITS_SHOWN) {
                printf("    at %08lX\n", offset);
                if (sig->dump && dumped < 2) {
                    is3_dump_bytes(&console, file, offset, HEADER_DUMP_BYTES);
                    dumped++;
                }
            }
            hits++;
        }
        if (hits > MAX_HITS_SHOWN) printf("    ... %lu in all\n", hits);
    }
}

/*
 * probe - the --probe command: everything we can say about the file.
 * Returns the process exit code.
 */
static int probe(const char *path)
{
    Is3Input file;
    DWORD image_end;

    if (!is3_read_file(path, &file, &console_errors)) return 1;
    printf("File: %s, %lu bytes\n", path, file.size);
    image_end = probe_executable(&file);
    probe_version_resource(path);
    if (image_end && image_end < file.size) {
        printf("Appended data: %08lX..%08lX (%lu bytes); first bytes:\n",
               image_end, file.size, file.size - image_end);
        is3_dump_bytes(&console, &file, image_end, HEADER_DUMP_BYTES);
    } else if (image_end) {
        printf("Appended data: none (image ends at %08lX)\n", image_end);
    }
    scan_signatures(&file);
    is3_free_file(&file);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Listing and extraction                                              */
/* ------------------------------------------------------------------ */

/* print_dos_time - "YYYY-MM-DD hh:mm:ss" from a DOS date and time. */
static void print_dos_time(WORD date, WORD time)
{
    printf("%04u-%02u-%02u %02u:%02u:%02u",
           1980 + (date >> 9), (date >> 5) & 0x0F, date & 0x1F,
           time >> 11, (time >> 5) & 0x3F, (time & 0x1F) * 2);
}

/*
 * load_archives - read the installer and find its archives.
 * Out: *file, archives[]. Returns the archive count, 0 after a message.
 */
static int load_archives(const char *path, Is3Input *file, Is3Archive *archives)
{
    int count;
    if (!is3_read_file(path, file, &console_errors)) return 0;
    count = is3_find_archives(file, archives, &console);
    if (!count)
        printf("No InstallShield 3 archive found in %s (run --probe and report its output)\n",
               path);
    return count;
}

/*
 * list - the --list command. Returns the process exit code.
 */
static int list(const char *path)
{
    Is3Input file;
    Is3Archive archives[IS3_MAX_ARCHIVES];
    int count, i;
    WORD f;

    count = load_archives(path, &file, archives);
    if (!count) return 1;
    for (i = 0; i < count; i++) {
        DWORD total = 0;
        printf("Archive %d at %08lX: %u files in %u directories, %lu bytes\n",
               i + 1, archives[i].at, archives[i].file_count, archives[i].dir_count,
               archives[i].size);
        printf("  %10s %10s  %-19s  %s\n", "Size", "Packed", "Date", "Path");
        for (f = 0; f < archives[i].file_count; f++) {
            const Is3File *e = &archives[i].files[f];
            printf("  %10lu %10lu  ", e->size, e->packed_size);
            print_dos_time(e->dos_date, e->dos_time);
            printf("  %s\n", e->path);
            total += e->size;
        }
        printf("  %10lu bytes in all\n", total);
    }
    is3_free_archives(archives, count);
    is3_free_file(&file);
    return 0;
}

/*
 * extract_archive - unpack files of one archive below folder: all of
 * them with their directory (group NULL), or only those in directory
 * group, without the directory.
 * Out: *files_tried counts the files selected. Returns how many failed.
 */
static int extract_archive(const Is3Input *file, const Is3Archive *archive,
                           const char *folder, const char *group, int force,
                           int *files_tried)
{
    int failures = 0;
    WORD f;
    for (f = 0; f < archive->file_count; f++) {
        const Is3File *e = &archive->files[f];
        const char *relative = group ? e->path + e->name_at : e->path;
        char out_path[IS3_MAX_PATH * 2];
        BYTE *data;

        if (group && !is3_in_group(e, group)) continue;
        (*files_tried)++;
        if (!is3_safe_relative_path(relative)
            || strlen(folder) + strlen(relative) + 2 > sizeof out_path) {
            fprintf(stderr, "  %s: unsafe or too long path, skipped\n", e->path);
            failures++;
            continue;
        }
        sprintf(out_path, "%s\\%s", folder, relative);
        data = is3_unpack(file, archive, e, &console_errors);
        if (!data) {
            failures++;
        } else if (is3_write_file(out_path, data, e->size, e->dos_date, e->dos_time,
                                  force, &console_errors)) {
            printf("  %s (%lu bytes)\n", out_path, e->size);
        } else {
            fprintf(stderr, "  (--force overwrites existing files)\n");
            failures++;
        }
        free(data);
    }
    return failures;
}

/*
 * extract - the --extract command. group NULL: every archive into
 * folder\archive-N; else only the files in that archive directory,
 * straight into folder. Returns the process exit code.
 */
static int extract(const char *path, const char *folder, const char *group, int force)
{
    Is3Input file;
    Is3Archive archives[IS3_MAX_ARCHIVES];
    int count, i, failures = 0, files = 0;

    count = load_archives(path, &file, archives);
    if (!count) return 1;
    if (strlen(folder) + 16 > IS3_MAX_PATH) {
        fprintf(stderr, "Output folder name too long\n");
        return 1;
    }
    for (i = 0; i < count; i++) {
        char sub[IS3_MAX_PATH];
        if (group) strcpy(sub, folder);
        else sprintf(sub, "%s\\archive-%d", folder, i + 1);
        printf("Archive %d at %08lX -> %s\n", i + 1, archives[i].at, sub);
        failures += extract_archive(&file, &archives[i], sub, group, force, &files);
    }
    is3_free_archives(archives, count);
    is3_free_file(&file);
    if (!files) {
        printf("No directory %s in the archives (see --list; --group picks another)\n",
               group ? group : "");
        return 1;
    }
    if (failures) {
        printf("%d of %d files failed\n", failures, files);
        return 1;
    }
    printf("%d files extracted\n", files);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: lt48_extract --probe INSTALLER\n"
        "       lt48_extract --list INSTALLER\n"
        "       lt48_extract --extract INSTALLER OUTDIR [--group NAME | --all] [--force]\n"
        "       lt48_extract --self-test\n"
        "  --probe     describe the installer's layout\n"
        "  --list      list the InstallShield 3 archives and their files\n"
        "  --extract   unpack the application (directory " IS3_DEFAULT_GROUP ") into OUTDIR;\n"
        "              --group NAME: that directory instead; --all: every file,\n"
        "              into OUTDIR\\archive-N\\<directory>\\\n"
        "  --force     overwrite existing files\n");
}

int main(int argc, char **argv)
{
    console.stream = stdout;
    console_errors.stream = stderr;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0) {
        int good = is3_self_test();
        printf(good ? "Self-test passed\n" : "FAIL: decompressor tables or known stream\n");
        return good ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "--probe") == 0) return probe(argv[2]);
    if (argc == 3 && strcmp(argv[1], "--list") == 0) return list(argv[2]);
    if (argc >= 4 && strcmp(argv[1], "--extract") == 0) {
        int i, force = 0;
        const char *group = IS3_DEFAULT_GROUP;
        for (i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--force") == 0) force = 1;
            else if (strcmp(argv[i], "--all") == 0) group = NULL;
            else if (strcmp(argv[i], "--group") == 0 && i + 1 < argc) group = argv[++i];
            else { usage(); return 2; }
        }
        return extract(argv[2], argv[3], group, force);
    }
    usage();
    return 2;
}
