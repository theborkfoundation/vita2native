# v2n-utils

Host-side Vita2Native utilities. `extract` turns a PlayStation Vita `.pkg` (plus
its license) into the directory vita2native runs from; `download` fetches a
title straight from the NoPayStation catalog and runs the same pipeline the
launcher's Downloader uses; `search` queries that catalog without downloading.

```sh
cmake -S source/utils --preset macos   # or --preset linux
cmake --build build/utils-macos

build/utils-macos/v2n-utils extract --pkg game.pkg --work-bin work.bin --out ~/apps
build/utils-macos/v2n-utils download PCSA00003 --out ~/apps
build/utils-macos/v2n-utils search muramasa
```

The artifact is `build/utils-macos/v2n-utils` (or `build/utils-linux/`). Needs
CMake 3.18+, a C and C++17 compiler, OpenSSL 3 (`brew install openssl@3` on
macOS), zlib and libcurl development files. The `macos` preset points CMake at
the Homebrew `openssl@3` keg.

## extract

```
v2n-utils extract --pkg <file.pkg> [options]

  --pkg <file>        package to read
  --out <dir>         output directory (default: .)
  --work-bin <file>   NoNpDrm work.bin license
  --zrif <string>     license as a zRIF string, instead of --work-bin
  --list              print the contents and exit (no license needed)
  --keep-temp         keep the intermediate container extraction
  --no-self           stop before SELF decryption
  -q, --quiet         suppress progress messages
```

A Vita package has three encryption layers, and the tool peels them in order:

| Layer | What it is | Key needed |
| --- | --- | --- |
| pkg container | AES-128-CTR over the table of contents and file data | none — three public per-firmware constants |
| PFS | the encrypted filesystem inside modern packages (`sce_pfs/files.db`) | the **license** (`work.bin` → zRIF → klicensee) |
| SELF | `eboot.bin` and `sce_module/*.suprx` | the same klicensee; the per-firmware keys are compiled in |

So there are no keys to supply by hand, but a license is required: without one
the game files stay PFS-encrypted and unusable. Old (non-PFS) packages decrypt
with the container layer alone; the tool still asks for a license because it
cannot tell which files are PFS-managed before decryption.

`--list` needs no license and prints the title, title id, content type and the
table of contents.

## search

```
v2n-utils search [<term>...] [options]

  --region <REGION>   US, EU, JP, ASIA or ALL (default ALL)
  --title-id <ID>     only this exact title ID
  --out <dir>         mark titles already installed under <dir>
  --sort <key>        name (default), size, or id
  --limit <n>         show at most n matches (default 50; 0 = no limit)
  --catalog <file>    catalog cache (same default as download)
  --catalog-url <url> override the catalog URL
  --refresh           re-download the catalog instead of using the cache
  --offline           never fetch; fail if no cache exists
  --json              machine-readable results on stdout
  -q, --quiet         suppress the summary and warnings
```

Read-only: it never downloads, decrypts or installs, and it uses the same
catalog cache as `download`, so the two always agree. Terms are matched
case-insensitively against the title name and the title ID, and every term must
match, so `search muramasa rebirth` narrows and `search --title-id PCSE00240` is
an exact lookup. An unknown `--region` is a usage error listing the regions the
catalog actually has, rather than an empty result.

```
$ v2n-utils search muramasa
TITLE ID   REGION  SIZE      NAME
PCSB00404  EU      449.8 MB  Muramasa Rebirth
PCSE00240  US      449.9 MB  Muramasa Rebirth
2 matches for "muramasa" of 3495 catalog entries.

$ v2n-utils search --out ~/apps --region US muramasa
TITLE ID   REGION  SIZE      NAME               INSTALLED
PCSE00240  US      449.9 MB  Muramasa Rebirth   yes

$ v2n-utils search --json muramasa 2>/dev/null | jq -r '.results[].titleId'
```

The table (and its summary) goes to stdout, so a redirect keeps the
"Showing 2 of 10 matches" line; catalog warnings go to stderr. `--json` prints
one object with `query`, `catalog`, `matches`, `shown` and `results`, where each
result carries `titleId`, `region`, `name`, `bytes`, `sha256`
(`ok`/`unavailable`) and, only with `--out`, `installed`. Exit codes: `0`
matches found, `1` failure, `2` usage, `5` no matches, `130` interrupted.

## download

```
v2n-utils download <TITLE_ID> [options]

  --out <dir>         parent of <TITLE_ID>/ (default: .)
  --force             replace an existing <out>/<TITLE_ID>
  --keep-pkg          keep the downloaded .pkg next to the output
  --work-dir <dir>    staging location (default: <out>/.v2n-work-XXXXXX)
  --skip-verify       skip the SHA-256 check
  --catalog <file>    catalog cache (default: $XDG_CACHE_HOME/v2n-utils/PSV_GAMES.tsv)
  --catalog-url <url> override the catalog URL
  --refresh           re-download the catalog instead of using the cache
  --offline           never fetch; fail if no cache exists
  -q, --quiet         suppress progress messages
  --json              machine-readable result on stdout
```

`TITLE_ID` is matched exactly against `PSV_GAMES.tsv`, the same catalog the
launcher's Downloader lists; discovery of IDs stays in the launcher UI. The
catalog row supplies the `.pkg` URL and the **zRIF**, which is the license, so
`download` needs no `work.bin`. A SHA-256 is verified when the row carries one.

The result is `<out>/<TITLE_ID>/`, the same layout `extract` produces. Staging
(default `<out>/.v2n-work-XXXXXX`) must be on the same filesystem for the final
`rename`; `--work-dir` on another filesystem falls back to a recursive copy.
`--force` moves the existing title aside, installs, then deletes the old copy.
A failed extraction keeps `<work>/stage/import.log` for diagnosis.

Exit codes: `0` ok, `1` failure, `2` usage, `3` title not in catalog, `4`
already installed, `130` interrupted. The first SIGINT/SIGTERM cancels the
download and removes the staging directory; extraction itself is not
interruptible, so a second signal terminates.

## Where the code comes from

The command shares `source/package` (extraction) and `source/download` (catalog,
HTTP and the download/install pipeline) with the launcher.

- **pkg reader** (`source/package/pkg_reader.c`) — C, written here; the container layout
  and the three public keys follow [pkg2zip](https://github.com/mmozeiko/pkg2zip)
  (public domain) and Vita3K's `packages/pkg.cpp`.
- **PFS layer** — the vendored `external/Vita3K/external/psvpfstools`
  (TeamMolecule's psvpfstools, GPLv2), called through its `execute()` entry
  point exactly as Vita3K does.
- **SELF layer** — Vita3K's `vita3k/packages/src/sce_utils.cpp` (GPLv2), which
  carries the key store and `decrypt_fself()`. `source/package/compat/util/log.h` replaces its
  spdlog logging so only that translation unit is needed.
- **Catalog and HTTP** (`source/download/`) — NoPayStation TSV parsing, libcurl
  transfers and SHA-256 verification shared with the launcher.
- **Argument parsing** — the vendored `external/argparse` (cofyc/argparse, MIT),
  the same table-driven parser as the emulator's CLI. `src/args.cpp` pre-checks
  argv against that table because upstream calls `exit()` on bad input, and this
  tool keeps usage errors at exit code 2 on stderr.

The standalone command and the launcher link GPLv2 Vita3K and psvpfstools code.
The emulator also links GPLv2 Vita3K code for the shader recompiler.

## Notes

- The PFS engine and libzrif print diagnostics (`Decrypted: ...`) on stderr;
  stdout carries only the command's own result, so `--json` stays parseable.
- `work.bin` is exactly 512 bytes. `rif2zrif()` needs the stream opened at the
  end (`std::ios::ate`) to size it — a helper here, not the caller, does that.
- The info block's `sfo` offset is absolute, while table-of-contents offsets are
  relative to the data area. pkg2zip and Vita3K disagree only in appearance;
  both are handled.
