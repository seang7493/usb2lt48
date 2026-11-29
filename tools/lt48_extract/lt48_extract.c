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
 *
 * Build (32-bit; Windows XP and later):
 *   cl /W4 /O2 tools\lt48_extract\lt48_extract.c version.lib
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Limits and constants                                                */
/* ------------------------------------------------------------------ */

#define MAX_INPUT_SIZE      (256u * 1024u * 1024u) /* refuse anything larger */
#define MAX_HITS_SHOWN      8      /* offsets printed per signature       */
#define HEADER_DUMP_BYTES   64     /* bytes dumped at the overlay / hits  */
#define DOS_HEADER_SIZE     0x40
#define DOS_LFANEW_OFFSET   0x3C
#define PE_SECTION_SIZE     40

/* ------------------------------------------------------------------ */
/* Whole-file buffer                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *path;
    BYTE *data;
    DWORD size;
} InputFile;

/*
 * read_whole_file - load a file into memory.
 * In:  path. Out: *file filled. Returns 0 (message printed) on failure.
 */
static int read_whole_file(const char *path, InputFile *file)
{
    HANDLE h;
    DWORD size_high, got;

    file->path = path;
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Cannot open \"%s\" (error %lu)\n", path, GetLastError());
        return 0;
    }
    file->size = GetFileSize(h, &size_high);
    if (size_high || file->size > MAX_INPUT_SIZE) {
        fprintf(stderr, "\"%s\" is larger than %u MB; not an installer of that era\n",
                path, MAX_INPUT_SIZE >> 20);
        CloseHandle(h);
        return 0;
    }
    file->data = (BYTE *)malloc(file->size ? file->size : 1);
    if (!file->data) {
        fprintf(stderr, "Out of memory\n");
        CloseHandle(h);
        return 0;
    }
    if (!ReadFile(h, file->data, file->size, &got, NULL) || got != file->size) {
        fprintf(stderr, "Cannot read \"%s\" (error %lu)\n", path, GetLastError());
        CloseHandle(h);
        return 0;
    }
    CloseHandle(h);
    return 1;
}

/* Little-endian readers; the caller checks the bounds. */
static WORD get16(const BYTE *p) { return (WORD)(p[0] | p[1] << 8); }
static DWORD get32(const BYTE *p)
{
    return (DWORD)p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16 | (DWORD)p[3] << 24;
}

/*
 * dump_bytes - print up to count bytes from offset as hex and ASCII,
 * 16 per line, prefixed with the file offset.
 */
static void dump_bytes(const InputFile *file, DWORD offset, DWORD count)
{
    DWORD line, i;
    if (offset >= file->size) return;
    if (count > file->size - offset) count = file->size - offset;
    for (line = 0; line < count; line += 16) {
        printf("      %08lX ", offset + line);
        for (i = 0; i < 16; i++) {
            if (line + i < count) printf(" %02X", file->data[offset + line + i]);
            else printf("   ");
        }
        printf("  ");
        for (i = 0; i < 16 && line + i < count; i++) {
            BYTE c = file->data[offset + line + i];
            putchar(c >= 0x20 && c < 0x7F ? c : '.');
        }
        putchar('\n');
    }
}

/* ------------------------------------------------------------------ */
/* Executable layout                                                   */
/* ------------------------------------------------------------------ */

/*
 * probe_executable - print the MZ/NE/PE layout.
 * In:  file. Out: returns the end of the executable image in the file
 * (where appended data starts), or 0 if it is no executable or the
 * end cannot be found (NE: not worked out).
 */
static DWORD probe_executable(const InputFile *file)
{
    DWORD lfanew, pe, sections_at, image_end = 0;
    WORD section_count, optional_size, i;

    if (file->size < DOS_HEADER_SIZE || file->data[0] != 'M' || file->data[1] != 'Z') {
        printf("Executable: no (no MZ header)\n");
        return 0;
    }
    lfanew = get32(file->data + DOS_LFANEW_OFFSET);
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
    section_count = get16(file->data + pe + 2);
    optional_size = get16(file->data + pe + 16);
    printf("Executable: 32-bit PE, machine %04X, %u sections, timestamp %08lX\n",
           get16(file->data + pe), section_count, get32(file->data + pe + 4));
    sections_at = pe + 20 + optional_size;
    for (i = 0; i < section_count; i++) {
        const BYTE *s = file->data + sections_at + (DWORD)i * PE_SECTION_SIZE;
        DWORD raw_size, raw_at;
        char name[9];
        if (sections_at + (DWORD)(i + 1) * PE_SECTION_SIZE > file->size) break;
        memcpy(name, s, 8);
        name[8] = 0;
        raw_size = get32(s + 16);
        raw_at = get32(s + 20);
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
static int matches_at(const InputFile *file, DWORD offset, const Signature *sig)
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
static void scan_signatures(const InputFile *file)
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
                    dump_bytes(file, offset, HEADER_DUMP_BYTES);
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
    InputFile file;
    DWORD image_end;

    if (!read_whole_file(path, &file)) return 1;
    printf("File: %s, %lu bytes\n", path, file.size);
    image_end = probe_executable(&file);
    probe_version_resource(path);
    if (image_end && image_end < file.size) {
        printf("Appended data: %08lX..%08lX (%lu bytes); first bytes:\n",
               image_end, file.size, file.size - image_end);
        dump_bytes(&file, image_end, HEADER_DUMP_BYTES);
    } else if (image_end) {
        printf("Appended data: none (image ends at %08lX)\n", image_end);
    }
    scan_signatures(&file);
    free(file.data);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: lt48_extract --probe INSTALLER\n"
        "  --probe   describe the installer's layout (run this first)\n");
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--probe") == 0) return probe(argv[2]);
    usage();
    return 2;
}
