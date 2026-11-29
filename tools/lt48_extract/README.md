# lt48_extract - the application's files without running its installer

The LT48 / DataMan-48 application comes as an old InstallShield 3
self-extracting installer, which no longer runs on current Windows. The
application itself runs fine once its files are in a folder. This tool takes
those files out of the installer without running any of its code.

**The installer and everything extracted from it are proprietary: keep them
out of the repository.** Put them in `third_party\` (git-ignored) or anywhere
outside the working tree.

## Build

From the repository root (32-bit; Windows XP and later):

```
tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I tools\common /Fo:build\ /Fe:build\lt48_extract.exe tools\lt48_extract\lt48_extract.c tools\common\is3_archive.c version.lib
```

## Use

```
build\lt48_extract.exe --extract INSTALLER.exe third_party\lt48\app
build\usb2lt48_run.exe third_party\lt48\app\DatamanWDR.exe
```

| Command | What it does |
|---|---|
| `--probe INSTALLER` | Describes the file: executable layout, version resource, appended data, where archive signatures occur (with short header dumps). Reads only. |
| `--list INSTALLER` | Lists every InstallShield 3 archive found, and the files in it (size, packed size, date, directory\name). |
| `--extract INSTALLER OUTDIR` | Unpacks the application's files (archive directory `Group1`) straight into OUTDIR. |
| `... --group NAME` | Unpacks directory NAME instead (see `--list`). |
| `... --all` | Unpacks every file of every archive into `OUTDIR\archive-N\<directory>\`. |
| `... --force` | Overwrites existing files (otherwise an existing file is an error). |
| `--self-test` | Checks the decompressor's built-in tables and a known stream. |

Each file is checked to decode to exactly its listed size, and its date is set
from the archive. Stored paths that would leave OUTDIR (absolute, drive
letters, `..`) are refused.

## What the DataMan-48 installer holds

The installer (`Dataman48SoftwareWindows.exe`, 3,657,660 bytes) is a 1997
32-bit self-extractor stub followed by three InstallShield 3 archives. The
first two hold the installer's own files (the first: `SETUP.INS`); the
third holds the application, in directories that are InstallShield file
groups:

| Directory | Contents | Needed |
|---|---|---|
| `Group1` | `DatamanWDR.exe`, its `.rez` resource files, `.wav` sounds, help (`.hlp`, `.cnt`) | **yes**: the program folder |
| `Group2` | `IsStub32.exe`, `IsUn32ex.exe` (uninstaller) | no |
| `Group3` | `windrvr.vxd`, `ltkp1..3.vxd` (Windows 9x drivers) | no: the shim replaces them |
| `Group4` | `Windrvr.sys`, `Ltkp1..3.sys` (NT kernel drivers) | no: the shim replaces them; do not install them |
| `Group5` | `MFC42.DLL`, `MSVCRT.DLL`, `Msvcirt.dll` | no: Windows XP and later ship these |

## Format

Implemented from public, behaviour-level format descriptions; no third-party
code is used.

- **Self-extractor:** a small PE executable; the archives follow its image
  and are found by their signature `13 5D 65 8C`. The bytes between them
  (the stub's own wrapping) are not needed.
- **InstallShield 3 archive** (offsets from the archive start, little
  endian): header with the file count (0Ch), archive size (12h), directory
  table offset, size and count (29h, 2Dh, 31h), file table offset and size
  (33h, 37h). A directory entry holds its file count, entry size and name;
  a file entry its size (03h), packed size (07h), data offset (0Bh), DOS
  date and time (0Fh, 11h), entry size (17h) and name (1Dh length, 1Eh).
  Every field is range-checked; a mismatch prints the header and entry
  bytes.
- **Compression:** each file is one PKWARE DCL "implode" stream (fixed
  Huffman codes for literals, lengths and distances; 1-4 KB dictionary),
  decoded by the `explode` routine in the source.

If a different installer does not fit, run `--probe` and `--list` and keep
their output: they say what was found and where.
