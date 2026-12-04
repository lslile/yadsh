# yadsh dialects: a Rosetta guide

yadsh drives one engine behind three command-line grammars, one per IBM
lineage. This page is the practical "how do I do X in each dialect"; for the
exact grammar of any one, see its man page (`dsh.pssp(1)`, `dsh.dsm(1)`,
`dsh.csm(1)`).

| Dialect | Binary     | Lineage              | Target selection                |
|---------|------------|----------------------|---------------------------------|
| PSSP    | `dsh.pssp` | IBM PSSP (SA22-7351) | `-w` working collective, `WCOLL`|
| DSM     | `dsh.dsm`  | IBM AIX DSM          | `-n`/`-N`/`-a`, `DSH_NODE_LIST`  |
| CSM     | `dsh.csm`  | IBM CSM (SA22-7933)  | both: `-w` and `-n`/`-N`/`-a`    |

`dsh` (the installed symlink) is whichever dialect the build selected
(`--enable-dialect=`, default `pssp`); all three are coinstallable and share the
same engine, fanout, output collation (`dshbak`), and remote-shell plumbing.

## Read this first: where the dialects bite

- **`-t` is not the same flag.** In PSSP, `-t` sets the remote-shell *syntax*
  (`csh|tcsh|sh|ksh`). In DSM and CSM, `-t` is the per-host *timeout* in seconds,
  and the syntax flag is `-S`. So `dsh.dsm -t ksh` is an error (`ksh` is not a
  number) -- you want `-S ksh`.
- **Timeout.** PSSP has no timeout *flag*; set `DSH_TIMEOUT` in the environment.
  DSM and CSM use `-t <seconds>` (or `DSH_TIMEOUT`).
- **The host-list environment variable differs:** `WCOLL` (PSSP),
  `DSH_NODE_LIST` (DSM), `DSH_LIST` or `WCOLL` (CSM).
- **PSSP only:** `-Y <domain>` resolves an `@netgroup` collective in a named NIS
  domain.
- **DSM only:** loadable contexts (`-C`, `context:selector`), file distribution
  (`-e`/`-E`), environment scrub (`-X`), and device targets (`-d`/`-D`/`-A`).
- **CSM only:** reporting -- `-R`/`--reports <dir>`, `--reportName`,
  `--noReporting`, `-W`/`--noFileWriting`, `--noLogging`.
- **DSM and CSM (not PSSP):** `-z` exit-status report, and `-S` for syntax.

## Rosetta: the same job in each dialect

`CMD` is the command to run; omit it for interactive mode where the dialect
offers `-i`.

| Task                          | PSSP                               | DSM                                      | CSM                                  |
|-------------------------------|------------------------------------|------------------------------------------|--------------------------------------|
| Explicit host list            | `dsh -w h1,h2 CMD`                 | `dsh.dsm -n h1,h2 CMD`                   | `dsh.csm -w h1,h2 CMD` (or `-n`)     |
| Host list from a file         | `WCOLL=hosts dsh CMD`              | `DSH_NODE_LIST=hosts dsh.dsm CMD`       | `WCOLL=hosts dsh.csm CMD`            |
| A named group                 | `dsh -w @netgroup CMD` (NIS)       | `dsh.dsm -N web CMD`                     | `dsh.csm -N web CMD`                 |
| Every group on the path       | (n/a)                              | `dsh.dsm -a CMD`                         | `dsh.csm -a CMD`                     |
| Fanout of 16                  | `dsh -w ... -f 16 CMD`             | `dsh.dsm -f 16 ... CMD`                  | `dsh.csm -f 16 ... CMD`              |
| Per-host timeout of 30s       | `DSH_TIMEOUT=30 dsh ... CMD`       | `dsh.dsm -t 30 ... CMD`                  | `dsh.csm -t 30 ... CMD`              |
| Remote shell is ksh           | `dsh -t ksh ... CMD`               | `dsh.dsm -S ksh ... CMD`                 | `dsh.csm -S ksh ... CMD`             |
| Collate identical output      | `dsh ... CMD \| dshbak -c`         | `dsh.dsm ... CMD \| dshbak -c`           | `dsh.csm ... CMD \| dshbak -c`       |
| Report per-host exit codes    | (n/a)                              | `dsh.dsm -z ... CMD`                     | `dsh.csm -z ... CMD`                 |
| NIS netgroup, foreign domain  | `dsh -Y corp -w @admins CMD`       | (n/a)                                    | (n/a)                                |
| Resolve targets via a plugin  | (n/a)                              | `dsh.dsm -N PVE:cluster:tag=web CMD`     | (n/a)                                |
| Ship and run a local script   | (n/a)                              | `dsh.dsm -n h1,h2 -e ./s.sh CMD`         | (n/a)                                |
| Write per-host report files   | (n/a)                              | (n/a)                                    | `dsh.csm -R ./reports ... CMD`       |

## Which dialect to install

Pick the grammar your existing scripts and habits already expect: **PSSP** for
classic `-w`/`WCOLL` sites, **DSM** for AIX DSM `-n`/`-N` sites (and the only
dialect with loadable contexts, file distribution, and device targets), or
**CSM** when you want to accept both the PSSP and DSM target forms. Nothing in
the engine, the collation, or the remote-shell layer changes between them.

## See also

- Man pages: `dsh.pssp(1)`, `dsh.dsm(1)`, `dsh.csm(1)`, `dshbak(1)`,
  `dsh.context.pve(1)`.
- [`README.md`](../README.md) for build and a quick start; [`NEWS.md`](../NEWS.md)
  for what shipped in this release.
