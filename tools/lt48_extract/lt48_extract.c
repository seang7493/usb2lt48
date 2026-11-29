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

/* ------------------------------------------------------------------ */
/* PKWARE DCL "explode" decompressor                                   */
/* ------------------------------------------------------------------ */
/*
 * Stream format (public description of PKWARE's Data Compression
 * Library): byte 0 is the literal mode (0: literals are plain 8-bit
 * values, 1: literals are Huffman coded), byte 1 the dictionary size as
 * log2(size) - 6 (4, 5 or 6 for 1, 2 or 4 KB). Then a bit stream, least
 * significant bit first. Each item starts with one flag bit:
 *   0: a literal byte;
 *   1: a match: a length code (base + extra bits), then a distance code
 *      whose value is shifted up by 2 bits (length 2) or by the
 *      dictionary bits (longer), plus that many plain bits, plus one.
 * Length 519 ends the stream. The three Huffman codes are fixed; they
 * are canonical codes over the code lengths below, read most significant
 * bit first with every bit inverted.
 *
 * The code-length tables are given run-length coded: in each byte the
 * low nibble is a code length and the high nibble plus one is how many
 * consecutive symbols have it.
 */

#define DCL_MAX_CODE_BITS   13
#define DCL_LITERAL_SYMBOLS 256
#define DCL_LENGTH_SYMBOLS  16
#define DCL_DISTANCE_SYMBOLS 64
#define DCL_END_LENGTH      519
#define DCL_LITERALS_PLAIN  0
#define DCL_LITERALS_CODED  1
#define DCL_DICT_BITS_MIN   4
#define DCL_DICT_BITS_MAX   6

static const BYTE dcl_literal_lengths[] = {
    11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8,
    9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5,
    7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12,
    8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27,
    44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45,
    44, 173
};
static const BYTE dcl_length_lengths[] = { 2, 35, 36, 53, 38, 23 };
static const BYTE dcl_distance_lengths[] = { 2, 20, 53, 230, 247, 151, 248 };

/* Match length for each length symbol: base plus this many extra bits. */
static const WORD dcl_length_base[DCL_LENGTH_SYMBOLS] = {
    3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264
};
static const BYTE dcl_length_extra[DCL_LENGTH_SYMBOLS] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8
};

/* A canonical Huffman code: how many codes of each length, and the
   symbols ordered by code length, then by symbol value. */
typedef struct {
    WORD count[DCL_MAX_CODE_BITS + 1];
    WORD symbol[DCL_LITERAL_SYMBOLS];
} HuffmanCode;

static HuffmanCode dcl_literal_code, dcl_length_code, dcl_distance_code;

/*
 * build_code - expand a run-length coded length table and build the
 * canonical code from it.
 * In:  packed table, its size, the number of symbols it must give.
 * Out: *code. Returns 0 if the table does not give exactly that many
 * symbols or does not form a complete prefix code (a table typo).
 */
static int build_code(HuffmanCode *code, const BYTE *packed, int packed_size,
                      int symbols)
{
    BYTE lengths[DCL_LITERAL_SYMBOLS];
    WORD offset[DCL_MAX_CODE_BITS + 2];
    int i, n = 0, len;
    long left = 1;

    for (i = 0; i < packed_size; i++) {
        int repeat = (packed[i] >> 4) + 1;
        while (repeat--) {
            if (n >= symbols) return 0;
            lengths[n++] = (BYTE)(packed[i] & 0x0F);
        }
    }
    if (n != symbols) return 0;

    memset(code->count, 0, sizeof code->count);
    for (i = 0; i < symbols; i++) code->count[lengths[i]]++;
    for (len = 1; len <= DCL_MAX_CODE_BITS; len++) {
        left = left * 2 - code->count[len];
        if (left < 0) return 0;               /* over-subscribed */
    }
    if (left != 0) return 0;                  /* incomplete */

    offset[1] = 0;
    for (len = 1; len <= DCL_MAX_CODE_BITS; len++)
        offset[len + 1] = (WORD)(offset[len] + code->count[len]);
    for (i = 0; i < symbols; i++)
        if (lengths[i]) code->symbol[offset[lengths[i]]++] = (WORD)i;
    return 1;
}

/*
 * dcl_init - build the three fixed codes once. Returns 0 if a table is
 * wrong (then nothing can be decompressed).
 */
static int dcl_init(void)
{
    static int state;   /* 0 not built, 1 good, -1 bad */
    if (state == 0) {
        state = build_code(&dcl_literal_code, dcl_literal_lengths,
                           sizeof dcl_literal_lengths, DCL_LITERAL_SYMBOLS)
             && build_code(&dcl_length_code, dcl_length_lengths,
                           sizeof dcl_length_lengths, DCL_LENGTH_SYMBOLS)
             && build_code(&dcl_distance_code, dcl_distance_lengths,
                           sizeof dcl_distance_lengths, DCL_DISTANCE_SYMBOLS)
             ? 1 : -1;
    }
    return state == 1;
}

/* Decompressor state: input bit reader and output buffer. */
typedef struct {
    const BYTE *in;
    DWORD in_size, in_pos;
    DWORD bit_buffer;
    int bit_count;
    BYTE *out;
    DWORD out_size, out_pos;
} Exploder;

/*
 * get_bits - take the next n bits (n <= 16), least significant first.
 * Out: *value. Returns 0 at the end of the input.
 */
static int get_bits(Exploder *s, int n, DWORD *value)
{
    while (s->bit_count < n) {
        if (s->in_pos >= s->in_size) return 0;
        s->bit_buffer |= (DWORD)s->in[s->in_pos++] << s->bit_count;
        s->bit_count += 8;
    }
    *value = s->bit_buffer & ((1UL << n) - 1);
    s->bit_buffer >>= n;
    s->bit_count -= n;
    return 1;
}

/*
 * decode_symbol - read one Huffman-coded symbol (bits inverted, most
 * significant code bit first). Returns the symbol, or -1 at the end of
 * the input or on a code that is not in the table.
 */
static int decode_symbol(Exploder *s, const HuffmanCode *code)
{
    int len, code_value = 0, first = 0, index = 0;
    for (len = 1; len <= DCL_MAX_CODE_BITS; len++) {
        DWORD bit;
        int count;
        if (!get_bits(s, 1, &bit)) return -1;
        code_value |= (int)(bit ^ 1);
        count = code->count[len];
        if (code_value - first < count)
            return code->symbol[index + code_value - first];
        index += count;
        first = (first + count) << 1;
        code_value <<= 1;
    }
    return -1;
}

typedef enum {
    EXPLODE_OK = 0,
    EXPLODE_BAD_HEADER,       /* literal mode or dictionary size unknown */
    EXPLODE_TRUNCATED,        /* input ended before the end code */
    EXPLODE_BAD_CODE,         /* bit pattern not in a code table */
    EXPLODE_DISTANCE_TOO_FAR, /* match reaches before the output start */
    EXPLODE_OUTPUT_OVERFLOW,  /* more output than the expected size */
    EXPLODE_BAD_TABLES        /* the built-in tables are inconsistent */
} ExplodeResult;

static const char *explode_message(ExplodeResult r)
{
    switch (r) {
    case EXPLODE_OK:               return "ok";
    case EXPLODE_BAD_HEADER:       return "unknown stream header (not DCL implode data)";
    case EXPLODE_TRUNCATED:        return "packed data ended before the end code";
    case EXPLODE_BAD_CODE:         return "invalid code in the packed data";
    case EXPLODE_DISTANCE_TOO_FAR: return "match distance before the start of the file";
    case EXPLODE_OUTPUT_OVERFLOW:  return "more data than the listed size";
    case EXPLODE_BAD_TABLES:       return "built-in code tables are wrong (program error)";
    }
    return "?";
}

/*
 * explode - decompress one DCL implode stream.
 * In:  in/in_size packed bytes, out/out_size room for the result.
 * Out: *out_length bytes written, *in_used packed bytes consumed.
 * Returns EXPLODE_OK when the end code was reached.
 */
static ExplodeResult explode(const BYTE *in, DWORD in_size, BYTE *out,
                             DWORD out_size, DWORD *out_length, DWORD *in_used)
{
    Exploder s;
    DWORD literal_mode, dict_bits, value;
    ExplodeResult result = EXPLODE_OK;

    *out_length = 0;
    *in_used = 0;
    if (!dcl_init()) return EXPLODE_BAD_TABLES;
    memset(&s, 0, sizeof s);
    s.in = in;
    s.in_size = in_size;
    s.out = out;
    s.out_size = out_size;

    if (!get_bits(&s, 8, &literal_mode) || !get_bits(&s, 8, &dict_bits))
        return EXPLODE_TRUNCATED;
    if ((literal_mode != DCL_LITERALS_PLAIN && literal_mode != DCL_LITERALS_CODED)
        || dict_bits < DCL_DICT_BITS_MIN || dict_bits > DCL_DICT_BITS_MAX)
        return EXPLODE_BAD_HEADER;

    for (;;) {
        DWORD is_match;
        if (!get_bits(&s, 1, &is_match)) { result = EXPLODE_TRUNCATED; break; }
        if (is_match) {
            int symbol;
            DWORD length, distance, shift;
            symbol = decode_symbol(&s, &dcl_length_code);
            if (symbol < 0) { result = EXPLODE_BAD_CODE; break; }
            if (!get_bits(&s, dcl_length_extra[symbol], &value)) {
                result = EXPLODE_TRUNCATED;
                break;
            }
            length = dcl_length_base[symbol] + value;
            if (length == DCL_END_LENGTH) break;

            symbol = decode_symbol(&s, &dcl_distance_code);
            if (symbol < 0) { result = EXPLODE_BAD_CODE; break; }
            shift = length == 2 ? 2 : dict_bits;
            if (!get_bits(&s, (int)shift, &value)) { result = EXPLODE_TRUNCATED; break; }
            distance = ((DWORD)symbol << shift) + value + 1;
            if (distance > s.out_pos) { result = EXPLODE_DISTANCE_TOO_FAR; break; }
            if (length > s.out_size - s.out_pos) { result = EXPLODE_OUTPUT_OVERFLOW; break; }
            while (length--) {          /* byte by byte: copies may overlap */
                s.out[s.out_pos] = s.out[s.out_pos - distance];
                s.out_pos++;
            }
        } else {
            if (literal_mode == DCL_LITERALS_CODED) {
                int symbol = decode_symbol(&s, &dcl_literal_code);
                if (symbol < 0) { result = EXPLODE_BAD_CODE; break; }
                value = (DWORD)symbol;
            } else if (!get_bits(&s, 8, &value)) {
                result = EXPLODE_TRUNCATED;
                break;
            }
            if (s.out_pos >= s.out_size) { result = EXPLODE_OUTPUT_OVERFLOW; break; }
            s.out[s.out_pos++] = (BYTE)value;
        }
    }
    *out_length = s.out_pos;
    *in_used = s.in_pos;
    return result;
}

/* ------------------------------------------------------------------ */
/* InstallShield 3 archives                                            */
/* ------------------------------------------------------------------ */
/*
 * Layout as worked out from the public descriptions and checked against
 * the owner's installer (offsets from the start of the archive; all
 * values little-endian):
 *   header: 00 signature 8C655D13, 0C WORD file count, 12 DWORD archive
 *           size, 29 DWORD directory table offset, 2D DWORD its size,
 *           31 WORD directory count, 33 DWORD file table offset,
 *           37 DWORD its size
 *   directory entry: 00 WORD files in it, 02 WORD entry size,
 *           04 WORD name length, 06 name (no terminator)
 *   file entry: 03 DWORD size, 07 DWORD packed size, 0B DWORD offset of
 *           the packed data, 0F WORD DOS date, 11 WORD DOS time,
 *           17 WORD entry size, 1D BYTE name length, 1E name
 * Files belong to the directories in table order: the first directory's
 * count of files, then the next one's, and so on.
 */

#define IS3_SIGNATURE               0x8C655D13UL
#define IS3_HDR_FILE_COUNT          0x0C
#define IS3_HDR_ARCHIVE_SIZE        0x12
#define IS3_HDR_DIR_TABLE           0x29
#define IS3_HDR_DIR_TABLE_SIZE      0x2D
#define IS3_HDR_DIR_COUNT           0x31
#define IS3_HDR_FILE_TABLE          0x33
#define IS3_HDR_FILE_TABLE_SIZE     0x37
#define IS3_HDR_SIZE_MIN            0x3B

#define IS3_DIR_FILE_COUNT          0x00
#define IS3_DIR_ENTRY_SIZE          0x02
#define IS3_DIR_NAME_LENGTH         0x04
#define IS3_DIR_NAME                0x06

#define IS3_FILE_SIZE               0x03
#define IS3_FILE_PACKED_SIZE        0x07
#define IS3_FILE_DATA_OFFSET        0x0B
#define IS3_FILE_DATE               0x0F
#define IS3_FILE_TIME               0x11
#define IS3_FILE_ENTRY_SIZE         0x17
#define IS3_FILE_NAME_LENGTH        0x1D
#define IS3_FILE_NAME               0x1E

#define MAX_ARCHIVES                16
#define DEFAULT_GROUP               "Group1"  /* files for the program folder */
#define MAX_PATH_TEXT               260

typedef struct {
    char path[MAX_PATH_TEXT];   /* directory\name as stored */
    size_t name_at;             /* where the name starts in path */
    DWORD size, packed_size, data_offset;
    WORD dos_date, dos_time;
} Is3File;

typedef struct {
    DWORD at;                   /* file offset of the archive */
    DWORD size;
    WORD file_count, dir_count;
    Is3File *files;
} Is3Archive;

/*
 * table_fits - 1 if offset..offset+size lies inside a buffer of length
 * limit (without overflow).
 */
static int table_fits(DWORD offset, DWORD size, DWORD limit)
{
    return offset <= limit && size <= limit - offset;
}

/*
 * archive_problem - print why the archive at 'at' was not accepted,
 * with the header and, if given, the offending entry bytes.
 */
static void archive_problem(const InputFile *file, DWORD at, const char *what,
                            DWORD entry_at)
{
    printf("  InstallShield 3 signature at %08lX: %s\n", at, what);
    printf("    header:\n");
    dump_bytes(file, at, HEADER_DUMP_BYTES);
    if (entry_at) {
        printf("    entry at %08lX:\n", entry_at);
        dump_bytes(file, entry_at, HEADER_DUMP_BYTES);
    }
}

/*
 * parse_archive - read and check the archive header and tables at 'at'.
 * In:  file, at. Out: *archive (files allocated). Returns 0 after
 * printing the problem if anything does not fit.
 */
static int parse_archive(const InputFile *file, DWORD at, Is3Archive *archive)
{
    const BYTE *a = file->data + at;
    DWORD limit, dir_table, dir_table_size, file_table, file_table_size;
    DWORD dir_pos, file_pos, d;
    WORD files_done = 0;

    memset(archive, 0, sizeof *archive);
    archive->at = at;
    if (file->size - at < IS3_HDR_SIZE_MIN) {
        archive_problem(file, at, "header runs past the end of the file", 0);
        return 0;
    }
    archive->size = get32(a + IS3_HDR_ARCHIVE_SIZE);
    archive->file_count = get16(a + IS3_HDR_FILE_COUNT);
    archive->dir_count = get16(a + IS3_HDR_DIR_COUNT);
    dir_table = get32(a + IS3_HDR_DIR_TABLE);
    dir_table_size = get32(a + IS3_HDR_DIR_TABLE_SIZE);
    file_table = get32(a + IS3_HDR_FILE_TABLE);
    file_table_size = get32(a + IS3_HDR_FILE_TABLE_SIZE);
    limit = archive->size;

    if (!table_fits(at, limit, file->size) || limit < IS3_HDR_SIZE_MIN) {
        archive_problem(file, at, "archive size does not fit in the file", 0);
        return 0;
    }
    if (!table_fits(dir_table, dir_table_size, limit)
        || !table_fits(file_table, file_table_size, limit)) {
        archive_problem(file, at, "directory or file table outside the archive", 0);
        return 0;
    }
    archive->files = (Is3File *)calloc(archive->file_count ? archive->file_count : 1,
                                       sizeof(Is3File));
    if (!archive->files) {
        printf("Out of memory\n");
        return 0;
    }

    dir_pos = dir_table;
    file_pos = file_table;
    for (d = 0; d < archive->dir_count; d++) {
        char dir_name[MAX_PATH_TEXT];
        WORD dir_files, entry_size, name_length, f;
        if (dir_pos + IS3_DIR_NAME > dir_table + dir_table_size) {
            archive_problem(file, at, "directory table shorter than its count", at + dir_pos);
            return 0;
        }
        dir_files = get16(a + dir_pos + IS3_DIR_FILE_COUNT);
        entry_size = get16(a + dir_pos + IS3_DIR_ENTRY_SIZE);
        name_length = get16(a + dir_pos + IS3_DIR_NAME_LENGTH);
        if (entry_size < IS3_DIR_NAME + name_length || name_length >= MAX_PATH_TEXT
            || dir_pos + entry_size > dir_table + dir_table_size
            || (DWORD)files_done + dir_files > archive->file_count) {
            archive_problem(file, at, "directory entry does not fit", at + dir_pos);
            return 0;
        }
        memcpy(dir_name, a + dir_pos + IS3_DIR_NAME, name_length);
        dir_name[name_length] = 0;

        for (f = 0; f < dir_files; f++) {
            Is3File *out = &archive->files[files_done];
            WORD file_entry_size;
            BYTE file_name_length;
            if (file_pos + IS3_FILE_NAME > file_table + file_table_size) {
                archive_problem(file, at, "file table shorter than the file count",
                                at + file_pos);
                return 0;
            }
            file_entry_size = get16(a + file_pos + IS3_FILE_ENTRY_SIZE);
            file_name_length = a[file_pos + IS3_FILE_NAME_LENGTH];
            out->size = get32(a + file_pos + IS3_FILE_SIZE);
            out->packed_size = get32(a + file_pos + IS3_FILE_PACKED_SIZE);
            out->data_offset = get32(a + file_pos + IS3_FILE_DATA_OFFSET);
            out->dos_date = get16(a + file_pos + IS3_FILE_DATE);
            out->dos_time = get16(a + file_pos + IS3_FILE_TIME);
            if (file_entry_size < IS3_FILE_NAME + file_name_length
                || file_pos + file_entry_size > file_table + file_table_size
                || name_length + 1 + file_name_length >= MAX_PATH_TEXT
                || !table_fits(out->data_offset, out->packed_size, limit)) {
                archive_problem(file, at, "file entry does not fit", at + file_pos);
                return 0;
            }
            out->name_at = name_length ? (size_t)name_length + 1 : 0;
            if (name_length)
                sprintf(out->path, "%s\\%.*s", dir_name, file_name_length,
                        (const char *)a + file_pos + IS3_FILE_NAME);
            else
                sprintf(out->path, "%.*s", file_name_length,
                        (const char *)a + file_pos + IS3_FILE_NAME);
            file_pos += file_entry_size;
            files_done++;
        }
        dir_pos += entry_size;
    }
    if (files_done != archive->file_count) {
        archive_problem(file, at, "directories hold fewer files than the header says", 0);
        return 0;
    }
    return 1;
}

/*
 * find_archives - parse every InstallShield 3 signature in the file.
 * Out: archives[], returns how many were accepted; rejected signatures
 * are reported. A signature inside an accepted archive is skipped.
 */
static int find_archives(const InputFile *file, Is3Archive *archives)
{
    DWORD offset;
    int count = 0;
    for (offset = 0; offset + 4 <= file->size; offset++) {
        if (get32(file->data + offset) != IS3_SIGNATURE) continue;
        if (count && offset < archives[count - 1].at + archives[count - 1].size)
            continue;
        if (count == MAX_ARCHIVES) {
            printf("More than %d archives; the rest are ignored\n", MAX_ARCHIVES);
            break;
        }
        if (parse_archive(file, offset, &archives[count])) count++;
    }
    return count;
}

/* print_dos_time - "YYYY-MM-DD hh:mm:ss" from a DOS date and time. */
static void print_dos_time(WORD date, WORD time)
{
    printf("%04u-%02u-%02u %02u:%02u:%02u",
           1980 + (date >> 9), (date >> 5) & 0x0F, date & 0x1F,
           time >> 11, (time >> 5) & 0x3F, (time & 0x1F) * 2);
}

/*
 * list - the --list command. Returns the process exit code.
 */
static int list(const char *path)
{
    InputFile file;
    Is3Archive archives[MAX_ARCHIVES];
    int count, i;
    WORD f;

    if (!read_whole_file(path, &file)) return 1;
    count = find_archives(&file, archives);
    if (!count) {
        printf("No InstallShield 3 archive found in %s (run --probe and report its output)\n",
               path);
        return 1;
    }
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
    return 0;
}

/* ------------------------------------------------------------------ */
/* Extraction                                                          */
/* ------------------------------------------------------------------ */

/*
 * safe_relative_path - 1 if a stored path can go below the output folder:
 * not empty, not absolute, no drive, no ".." component, no wildcards.
 */
static int safe_relative_path(const char *path)
{
    const char *p = path;
    if (!*p || *p == '\\' || *p == '/' || strchr(p, ':')) return 0;
    if (strpbrk(p, "*?\"<>|")) return 0;
    while (*p) {
        const char *end = p + strcspn(p, "\\/");
        if (end - p == 2 && p[0] == '.' && p[1] == '.') return 0;
        if (end == p) return 0;              /* empty component */
        p = *end ? end + 1 : end;
    }
    return 1;
}

/*
 * make_parent_folders - create every folder above the file at path.
 * Returns 0 (message printed) on failure.
 */
static int make_parent_folders(const char *path)
{
    char folder[MAX_PATH_TEXT * 2];
    size_t i;
    strcpy(folder, path);
    for (i = 1; folder[i]; i++) {
        if (folder[i] != '\\' || folder[i - 1] == ':') continue;
        folder[i] = 0;
        if (!CreateDirectoryA(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            fprintf(stderr, "Cannot create folder \"%s\" (error %lu)\n", folder,
                    GetLastError());
            return 0;
        }
        folder[i] = '\\';
    }
    return 1;
}

/*
 * write_output_file - write data to path and give it the archive's
 * date and time (DOS times are local time). Returns 0 on failure.
 */
static int write_output_file(const char *path, const BYTE *data, DWORD size,
                             WORD dos_date, WORD dos_time, int force)
{
    HANDLE h;
    DWORD written;
    FILETIME local, utc;

    if (!make_parent_folders(path)) return 0;
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, force ? CREATE_ALWAYS : CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_EXISTS)
            fprintf(stderr, "\"%s\" exists; use --force to overwrite\n", path);
        else
            fprintf(stderr, "Cannot create \"%s\" (error %lu)\n", path, GetLastError());
        return 0;
    }
    if (!WriteFile(h, data, size, &written, NULL) || written != size) {
        fprintf(stderr, "Cannot write \"%s\" (error %lu)\n", path, GetLastError());
        CloseHandle(h);
        return 0;
    }
    if (DosDateTimeToFileTime(dos_date, dos_time, &local)
        && LocalFileTimeToFileTime(&local, &utc))
        SetFileTime(h, NULL, NULL, &utc);
    CloseHandle(h);
    return 1;
}

/*
 * in_group - 1 if the file lies in the archive directory named group
 * (case does not matter).
 */
static int in_group(const Is3File *e, const char *group)
{
    size_t n = strlen(group);
    return e->name_at == n + 1 && _strnicmp(e->path, group, n) == 0;
}

/*
 * extract_archive - unpack files of one archive below folder: all of
 * them with their directory (group NULL), or only those in directory
 * group, without the directory.
 * Out: *files_tried counts the files selected. Returns how many failed.
 */
static int extract_archive(const InputFile *file, const Is3Archive *archive,
                           const char *folder, const char *group, int force,
                           int *files_tried)
{
    int failures = 0;
    WORD f;
    for (f = 0; f < archive->file_count; f++) {
        const Is3File *e = &archive->files[f];
        const char *relative = group ? e->path + e->name_at : e->path;
        char out_path[MAX_PATH_TEXT * 2];
        BYTE *buffer;
        DWORD got, used;
        ExplodeResult r;

        if (group && !in_group(e, group)) continue;
        (*files_tried)++;
        if (!safe_relative_path(relative)
            || strlen(folder) + strlen(relative) + 2 > sizeof out_path) {
            fprintf(stderr, "  %s: unsafe or too long path, skipped\n", e->path);
            failures++;
            continue;
        }
        sprintf(out_path, "%s\\%s", folder, relative);
        buffer = (BYTE *)malloc(e->size ? e->size : 1);
        if (!buffer) {
            fprintf(stderr, "  %s: out of memory\n", e->path);
            failures++;
            continue;
        }
        r = explode(file->data + archive->at + e->data_offset, e->packed_size,
                    buffer, e->size, &got, &used);
        if (r == EXPLODE_OK && got != e->size) r = EXPLODE_TRUNCATED;
        if (r != EXPLODE_OK) {
            fprintf(stderr, "  %s: %s (%lu of %lu bytes, %lu of %lu packed bytes used)\n",
                    e->path, explode_message(r), got, e->size, used, e->packed_size);
            failures++;
        } else if (write_output_file(out_path, buffer, e->size, e->dos_date,
                                     e->dos_time, force)) {
            printf("  %s (%lu bytes)\n", out_path, e->size);
        } else {
            failures++;
        }
        free(buffer);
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
    InputFile file;
    Is3Archive archives[MAX_ARCHIVES];
    int count, i, failures = 0, files = 0;

    if (!read_whole_file(path, &file)) return 1;
    count = find_archives(&file, archives);
    if (!count) {
        printf("No InstallShield 3 archive found in %s (run --probe and report its output)\n",
               path);
        return 1;
    }
    if (strlen(folder) + 16 > MAX_PATH_TEXT) {
        fprintf(stderr, "Output folder name too long\n");
        return 1;
    }
    for (i = 0; i < count; i++) {
        char sub[MAX_PATH_TEXT];
        if (group) strcpy(sub, folder);
        else sprintf(sub, "%s\\archive-%d", folder, i + 1);
        printf("Archive %d at %08lX -> %s\n", i + 1, archives[i].at, sub);
        failures += extract_archive(&file, &archives[i], sub, group, force, &files);
    }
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

/* ------------------------------------------------------------------ */
/* Self-test                                                           */
/* ------------------------------------------------------------------ */

/*
 * self_test - check the code tables and one known stream (plain
 * literals, 1 KB dictionary, an overlapping match). Returns the exit code.
 */
static int self_test(void)
{
    static const BYTE packed[] = { 0x00, 0x04, 0x82, 0x24, 0x25, 0x8F, 0x80, 0x7F };
    static const char expected[] = "AIAIAIAIAIAIA";
    BYTE out[32];
    DWORD got, used;
    ExplodeResult r;

    if (!dcl_init()) {
        printf("FAIL: built-in code tables\n");
        return 1;
    }
    r = explode(packed, sizeof packed, out, sizeof out, &got, &used);
    if (r != EXPLODE_OK || got != sizeof expected - 1
        || memcmp(out, expected, got) != 0) {
        printf("FAIL: known stream: %s, %lu bytes\n", explode_message(r), got);
        return 1;
    }
    printf("Self-test passed\n");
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
        "  --extract   unpack the application (directory " DEFAULT_GROUP ") into OUTDIR;\n"
        "              --group NAME: that directory instead; --all: every file,\n"
        "              into OUTDIR\\archive-N\\<directory>\\\n"
        "  --force     overwrite existing files\n");
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0) return self_test();
    if (argc == 3 && strcmp(argv[1], "--probe") == 0) return probe(argv[2]);
    if (argc == 3 && strcmp(argv[1], "--list") == 0) return list(argv[2]);
    if (argc >= 4 && strcmp(argv[1], "--extract") == 0) {
        int i, force = 0;
        const char *group = DEFAULT_GROUP;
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
