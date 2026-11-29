/*
 * is3_archive - read InstallShield 3 archives and unpack their files.
 * See is3_archive.h; the formats are described in
 * tools/lt48_extract/README.md and at each section below.
 */
#include "is3_archive.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define IS3_MAX_INPUT_SIZE  (256u * 1024u * 1024u) /* refuse anything larger */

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


/* ------------------------------------------------------------------ */
/* Reports, input file, byte readers                                   */
/* ------------------------------------------------------------------ */

/*
 * is3_report - printf-style message to the report's stream and/or text
 * buffer (truncated when full). report NULL: nothing.
 */
void is3_report(Is3Report *report, const char *format, ...)
{
    va_list args;
    if (!report) return;
    if (report->stream) {
        va_start(args, format);
        vfprintf(report->stream, format, args);
        va_end(args);
    }
    if (report->text && report->text_used + 1 < report->text_size) {
        int n;
        size_t room = report->text_size - report->text_used;
        va_start(args, format);
        n = _vsnprintf(report->text + report->text_used, room, format, args);
        va_end(args);
        report->text_used = (n < 0 || (size_t)n >= room) ? report->text_size - 1
                                                         : report->text_used + (size_t)n;
        report->text[report->text_used] = 0;
    }
}

WORD is3_get16(const BYTE *p) { return (WORD)(p[0] | p[1] << 8); }
DWORD is3_get32(const BYTE *p)
{
    return (DWORD)p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16 | (DWORD)p[3] << 24;
}

/*
 * is3_dump_bytes - report up to count bytes from offset as hex and
 * ASCII, 16 per line, prefixed with the file offset.
 */
void is3_dump_bytes(Is3Report *report, const Is3Input *input, DWORD offset, DWORD count)
{
    DWORD line, i;
    if (offset >= input->size) return;
    if (count > input->size - offset) count = input->size - offset;
    for (line = 0; line < count; line += 16) {
        char ascii[17];
        is3_report(report, "      %08lX ", offset + line);
        for (i = 0; i < 16; i++) {
            if (line + i < count) {
                BYTE c = input->data[offset + line + i];
                is3_report(report, " %02X", c);
                ascii[i] = (char)(c >= 0x20 && c < 0x7F ? c : '.');
            } else {
                is3_report(report, "   ");
                ascii[i] = 0;
            }
        }
        ascii[16] = 0;
        is3_report(report, "  %s\n", ascii);
    }
}

/*
 * is3_read_file - load a whole file into memory.
 * Out: *input. Returns 0 (problem reported) on failure.
 */
int is3_read_file(const char *path, Is3Input *input, Is3Report *report)
{
    HANDLE h;
    DWORD size_high, got;

    memset(input, 0, sizeof *input);
    input->path = path;
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        is3_report(report, "Cannot open \"%s\" (error %lu)\n", path, GetLastError());
        return 0;
    }
    input->size = GetFileSize(h, &size_high);
    if (size_high || input->size > IS3_MAX_INPUT_SIZE) {
        is3_report(report, "\"%s\" is larger than %u MB; not an installer of that era\n",
                   path, IS3_MAX_INPUT_SIZE >> 20);
        CloseHandle(h);
        return 0;
    }
    input->data = (BYTE *)malloc(input->size ? input->size : 1);
    if (!input->data) {
        is3_report(report, "Out of memory\n");
        CloseHandle(h);
        return 0;
    }
    if (!ReadFile(h, input->data, input->size, &got, NULL) || got != input->size) {
        is3_report(report, "Cannot read \"%s\" (error %lu)\n", path, GetLastError());
        CloseHandle(h);
        is3_free_file(input);
        return 0;
    }
    CloseHandle(h);
    return 1;
}

void is3_free_file(Is3Input *input)
{
    free(input->data);
    input->data = NULL;
    input->size = 0;
}

/* ------------------------------------------------------------------ */
/* Archive tables                                                      */
/* ------------------------------------------------------------------ */

/*
 * table_fits - 1 if offset..offset+size lies inside a buffer of length
 * limit (without overflow).
 */
static int table_fits(DWORD offset, DWORD size, DWORD limit)
{
    return offset <= limit && size <= limit - offset;
}

/*
 * archive_problem - report why the archive at 'at' was not accepted,
 * with the header and, if given, the offending entry bytes.
 */
static void archive_problem(Is3Report *report, const Is3Input *input, DWORD at,
                            const char *what, DWORD entry_at)
{
    is3_report(report, "  InstallShield 3 signature at %08lX: %s\n", at, what);
    is3_report(report, "    header:\n");
    is3_dump_bytes(report, input, at, IS3_DUMP_BYTES);
    if (entry_at) {
        is3_report(report, "    entry at %08lX:\n", entry_at);
        is3_dump_bytes(report, input, entry_at, IS3_DUMP_BYTES);
    }
}

/*
 * parse_archive - read and check the archive header and tables at 'at'.
 * Out: *archive (files allocated, also on failure: free it). Returns 0
 * after reporting the problem if anything does not fit.
 */
static int parse_archive(const Is3Input *input, DWORD at, Is3Archive *archive,
                         Is3Report *report)
{
    const BYTE *a = input->data + at;
    DWORD limit, dir_table, dir_table_size, file_table, file_table_size;
    DWORD dir_pos, file_pos, d;
    WORD files_done = 0;

    memset(archive, 0, sizeof *archive);
    archive->at = at;
    if (input->size - at < IS3_HDR_SIZE_MIN) {
        archive_problem(report, input, at, "header runs past the end of the file", 0);
        return 0;
    }
    archive->size = is3_get32(a + IS3_HDR_ARCHIVE_SIZE);
    archive->file_count = is3_get16(a + IS3_HDR_FILE_COUNT);
    archive->dir_count = is3_get16(a + IS3_HDR_DIR_COUNT);
    dir_table = is3_get32(a + IS3_HDR_DIR_TABLE);
    dir_table_size = is3_get32(a + IS3_HDR_DIR_TABLE_SIZE);
    file_table = is3_get32(a + IS3_HDR_FILE_TABLE);
    file_table_size = is3_get32(a + IS3_HDR_FILE_TABLE_SIZE);
    limit = archive->size;

    if (!table_fits(at, limit, input->size) || limit < IS3_HDR_SIZE_MIN) {
        archive_problem(report, input, at, "archive size does not fit in the file", 0);
        return 0;
    }
    if (!table_fits(dir_table, dir_table_size, limit)
        || !table_fits(file_table, file_table_size, limit)) {
        archive_problem(report, input, at, "directory or file table outside the archive", 0);
        return 0;
    }
    archive->files = (Is3File *)calloc(archive->file_count ? archive->file_count : 1,
                                       sizeof(Is3File));
    if (!archive->files) {
        is3_report(report, "Out of memory\n");
        return 0;
    }

    dir_pos = dir_table;
    file_pos = file_table;
    for (d = 0; d < archive->dir_count; d++) {
        char dir_name[IS3_MAX_PATH];
        WORD dir_files, entry_size, name_length, f;
        if (dir_pos + IS3_DIR_NAME > dir_table + dir_table_size) {
            archive_problem(report, input, at, "directory table shorter than its count",
                            at + dir_pos);
            return 0;
        }
        dir_files = is3_get16(a + dir_pos + IS3_DIR_FILE_COUNT);
        entry_size = is3_get16(a + dir_pos + IS3_DIR_ENTRY_SIZE);
        name_length = is3_get16(a + dir_pos + IS3_DIR_NAME_LENGTH);
        if (entry_size < IS3_DIR_NAME + name_length || name_length >= IS3_MAX_PATH
            || dir_pos + entry_size > dir_table + dir_table_size
            || (DWORD)files_done + dir_files > archive->file_count) {
            archive_problem(report, input, at, "directory entry does not fit", at + dir_pos);
            return 0;
        }
        memcpy(dir_name, a + dir_pos + IS3_DIR_NAME, name_length);
        dir_name[name_length] = 0;

        for (f = 0; f < dir_files; f++) {
            Is3File *out = &archive->files[files_done];
            WORD file_entry_size;
            BYTE file_name_length;
            if (file_pos + IS3_FILE_NAME > file_table + file_table_size) {
                archive_problem(report, input, at, "file table shorter than the file count",
                                at + file_pos);
                return 0;
            }
            file_entry_size = is3_get16(a + file_pos + IS3_FILE_ENTRY_SIZE);
            file_name_length = a[file_pos + IS3_FILE_NAME_LENGTH];
            out->size = is3_get32(a + file_pos + IS3_FILE_SIZE);
            out->packed_size = is3_get32(a + file_pos + IS3_FILE_PACKED_SIZE);
            out->data_offset = is3_get32(a + file_pos + IS3_FILE_DATA_OFFSET);
            out->dos_date = is3_get16(a + file_pos + IS3_FILE_DATE);
            out->dos_time = is3_get16(a + file_pos + IS3_FILE_TIME);
            if (file_entry_size < IS3_FILE_NAME + file_name_length
                || file_pos + file_entry_size > file_table + file_table_size
                || name_length + 1 + file_name_length >= IS3_MAX_PATH
                || !table_fits(out->data_offset, out->packed_size, limit)) {
                archive_problem(report, input, at, "file entry does not fit", at + file_pos);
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
        archive_problem(report, input, at,
                        "directories hold fewer files than the header says", 0);
        return 0;
    }
    return 1;
}

/*
 * is3_find_archives - parse every InstallShield 3 signature in the file.
 * Out: archives[IS3_MAX_ARCHIVES]; returns how many were accepted
 * (free them with is3_free_archives). Rejected signatures are reported.
 * A signature inside an accepted archive is skipped.
 */
int is3_find_archives(const Is3Input *input, Is3Archive *archives, Is3Report *report)
{
    DWORD offset;
    int count = 0;
    for (offset = 0; offset + 4 <= input->size; offset++) {
        if (is3_get32(input->data + offset) != IS3_SIGNATURE) continue;
        if (count && offset < archives[count - 1].at + archives[count - 1].size)
            continue;
        if (count == IS3_MAX_ARCHIVES) {
            is3_report(report, "More than %d archives; the rest are ignored\n",
                       IS3_MAX_ARCHIVES);
            break;
        }
        if (parse_archive(input, offset, &archives[count], report)) count++;
        else free(archives[count].files);
    }
    return count;
}

void is3_free_archives(Is3Archive *archives, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        free(archives[i].files);
        archives[i].files = NULL;
    }
}

/*
 * is3_in_group - 1 if the file lies in the archive directory named group
 * (case does not matter).
 */
int is3_in_group(const Is3File *file, const char *group)
{
    size_t n = strlen(group);
    return file->name_at == n + 1 && _strnicmp(file->path, group, n) == 0;
}

/* ------------------------------------------------------------------ */
/* Unpacking and writing                                               */
/* ------------------------------------------------------------------ */

/*
 * is3_unpack - decompress one file of an archive and check that it gives
 * exactly its listed size.
 * Returns a malloc'd buffer of file->size bytes, or NULL after
 * reporting the problem.
 */
BYTE *is3_unpack(const Is3Input *input, const Is3Archive *archive, const Is3File *file,
                 Is3Report *report)
{
    BYTE *buffer = (BYTE *)malloc(file->size ? file->size : 1);
    DWORD got, used;
    ExplodeResult r;

    if (!buffer) {
        is3_report(report, "%s: out of memory\n", file->path);
        return NULL;
    }
    r = explode(input->data + archive->at + file->data_offset, file->packed_size,
                buffer, file->size, &got, &used);
    if (r == EXPLODE_OK && got != file->size) r = EXPLODE_TRUNCATED;
    if (r != EXPLODE_OK) {
        is3_report(report, "%s: %s (%lu of %lu bytes, %lu of %lu packed bytes used)\n",
                   file->path, explode_message(r), got, file->size, used, file->packed_size);
        free(buffer);
        return NULL;
    }
    return buffer;
}

/*
 * is3_safe_relative_path - 1 if a stored path can go below an output
 * folder: not empty, not absolute, no drive, no "." or ".." component,
 * no wildcards.
 */
int is3_safe_relative_path(const char *path)
{
    const char *p = path;
    if (!*p || *p == '\\' || *p == '/' || strchr(p, ':')) return 0;
    if (strpbrk(p, "*?\"<>|")) return 0;
    while (*p) {
        const char *end = p + strcspn(p, "\\/");
        if (end == p) return 0;              /* empty component */
        if (end - p == 1 && p[0] == '.') return 0;
        if (end - p == 2 && p[0] == '.' && p[1] == '.') return 0;
        p = *end ? end + 1 : end;
    }
    return 1;
}

/*
 * is3_make_parent_folders - create every folder above the file at path.
 * Returns 0 (problem reported) on failure.
 */
int is3_make_parent_folders(const char *path, Is3Report *report)
{
    char folder[IS3_MAX_PATH * 2];
    size_t i;
    if (strlen(path) >= sizeof folder) {
        is3_report(report, "Path too long: \"%s\"\n", path);
        return 0;
    }
    strcpy(folder, path);
    for (i = 1; folder[i]; i++) {
        if (folder[i] != '\\' || folder[i - 1] == ':' || folder[i - 1] == '\\') continue;
        folder[i] = 0;
        if (!CreateDirectoryA(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            is3_report(report, "Cannot create folder \"%s\" (error %lu)\n", folder,
                       GetLastError());
            return 0;
        }
        folder[i] = '\\';
    }
    return 1;
}

/*
 * is3_write_file - write data to path (creating its folders) and give it
 * the archive's date and time (DOS times are local time; both 0: leave
 * the time). overwrite 0: an existing file is an error.
 * Returns 0 (problem reported) on failure.
 */
int is3_write_file(const char *path, const BYTE *data, DWORD size, WORD dos_date,
                   WORD dos_time, int overwrite, Is3Report *report)
{
    HANDLE h;
    DWORD written;
    FILETIME local, utc;

    if (!is3_make_parent_folders(path, report)) return 0;
    h = CreateFileA(path, GENERIC_WRITE, 0, NULL, overwrite ? CREATE_ALWAYS : CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_EXISTS)
            is3_report(report, "\"%s\" exists already\n", path);
        else
            is3_report(report, "Cannot create \"%s\" (error %lu)\n", path, GetLastError());
        return 0;
    }
    if (!WriteFile(h, data, size, &written, NULL) || written != size) {
        is3_report(report, "Cannot write \"%s\" (error %lu)\n", path, GetLastError());
        CloseHandle(h);
        return 0;
    }
    if ((dos_date || dos_time) && DosDateTimeToFileTime(dos_date, dos_time, &local)
        && LocalFileTimeToFileTime(&local, &utc))
        SetFileTime(h, NULL, NULL, &utc);
    CloseHandle(h);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Self-test                                                           */
/* ------------------------------------------------------------------ */

/*
 * is3_self_test - check the code tables and one known stream (plain
 * literals, 1 KB dictionary, an overlapping match). Returns 1 if good.
 */
int is3_self_test(void)
{
    static const BYTE packed[] = { 0x00, 0x04, 0x82, 0x24, 0x25, 0x8F, 0x80, 0x7F };
    static const char expected[] = "AIAIAIAIAIAIA";
    BYTE out[32];
    DWORD got, used;

    if (!dcl_init()) return 0;
    return explode(packed, sizeof packed, out, sizeof out, &got, &used) == EXPLODE_OK
        && got == sizeof expected - 1 && memcmp(out, expected, got) == 0;
}
