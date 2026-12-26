# yadsh release notes

Notable, user-visible changes. Pre-fork history is in
[`CHANGELOG.md`](CHANGELOG.md); the full record is in the git log.

## Unreleased

### Bug fixes
- The PVE context helper now works on Python 3.6 (the `python3` of EL7 and EL8):
  a numeric `vmid=` filter crashed there on `str.isascii()`, which needs
  Python 3.7 ([#14](https://github.com/lslile/yadsh/issues/14)).
- `dsh.pssp`: the `getrlimit` limits shown in `-v` debug output were printed
  with an `int` format specifier even though `rlim_t` is wider, which produced
  garbled numbers on 64-bit systems and was undefined behavior. They are now
  printed correctly as unsigned values. This also clears the CodeQL
  `cpp/wrong-type-format-argument` findings.
- The PVE context helper now reads its system config from
  `SYSCONFDIR/yadsh/context/PVE.conf`, as its man page documents, instead of
  always `/etc/yadsh/context/PVE.conf`
  ([#13](https://github.com/lslile/yadsh/issues/13)). **Upgrade note:** a
  source build with the default prefix now reads
  `/usr/local/etc/yadsh/context/PVE.conf`. If you have a config under `/etc`,
  move it there or configure with `--sysconfdir=/etc`. The RPMs still use
  `/etc`, and the per-user config file is unaffected.

## 2.1.0

### Networking
- IPv6 across all three dialects: hostnames and literals resolve over IPv4 or
  IPv6 (via `getaddrinfo`), following the system's own preference by default.
  `-4`/`-6` force a family — resolution requires an address in it (else the
  target is reported unknown and skipped), and the matching `-4`/`-6` flag is
  passed to an `ssh`-family transport so it forces the family on the wire. A
  non-`ssh` transport (`rsh`/`rcp`) has no such flag and cannot enforce the
  family, so `-4`/`-6` with one is refused rather than connecting over the
  wrong family. An IPv6 literal target is written in brackets, `[address]` or
  `[address]:port` (DSM/CSM; PSSP uses a bare literal), and the `scp`/`rsync`
  copy destination brackets it automatically.
- Transport programs are now classified by their basename rather than a
  whole-path substring match, so a remote-shell path such as
  `/home/sshuser/bin/rsh` is no longer misread as `ssh`. `ssh` and `scp` match
  an exact basename; `rsync` matches a basename containing `rsync` (per the DSM
  specification).

### Build and portability
- Builds cleanly on EL7 (gcc 4.8.5): a C99 `restrict` qualifier in a test stub
  that the compiler's default gnu90 mode rejected has been removed, so the test
  suite compiles and passes there. `INSTALL.md` documents the EL7/CentOS 7
  build recipe (use a stable vault mirror; run `autoreconf -fi` first).

## 2.0.0

First modern release of the C reimplementation. Highlights since the 1.22
PSSP-only codebase:

### Dialects
- Build-time dialect selection (`--enable-dialect=pssp|dsm|csm`) produces three
  coinstallable binaries — `dsh.pssp`, `dsh.dsm`, and `dsh.csm` — that share one
  engine, plus a `dsh` symlink to the default. `pssp` follows IBM PSSP
  (SA22-7351); `dsm` follows IBM AIX DSM; `csm` follows IBM CSM (SA22-7933) and
  bridges the two, accepting both the PSSP `-w` collective and the DSM
  `-n`/`-N`/`-a` forms. All three report `-V`/`--version` uniformly.
- The grammars differ in sharp spots — notably `-t` is the remote-shell *syntax*
  in PSSP but the per-host *timeout* in DSM and CSM (which use `-S` for syntax).
  The [Choosing a Dialect](https://github.com/lslile/yadsh/wiki/Choosing-a-Dialect)
  wiki page is a side-by-side guide.

### Engine
- Rewritten on a bounded pthreads worker pool (previously a `select()`/SIGCHLD
  reactor): portable off Linux, no watchdog or hot-spin, and race-free
  per-host output under a single stdout lock.

### dshbak
- Reimplemented in C — no more Perl or `Digest::MD5` dependency. `-c` coalesces
  identical output; `-x` gives a compact `host: line` form; headers size to the
  terminal, falling back to 78 columns when redirected.

### DSM features
- Node groups (`-N`), union of all groups (`-a`), bracketed noderanges
  (`node[1-4,7]`), and per-target `[user@]host[:port]` endpoints.
- Device targets: `-d`/`-D`/`-A` address network devices (BMCs, switches) as a
  class distinct from POSIX nodes, with their own built-in device groups and
  transport knobs (`--device-rsh`, `-O`).
- File distribution: `-e` ships and runs a local script or binary on each
  target; `-E` ships and sources an environment file. `DSH_NODE_RCP` selects
  the copy program (scp/rcp/rsync).
- Reporting and UX: `-z` exit-status report, `-Q` silent, `-F`/`--log` output
  capture, `-m` monitor, `-T` trace, `-L` no-locale export, `-S` remote syntax,
  `-X` environment scrubbing, and `-i` interactive verify/timeout prompts.
- **Loadable contexts** (`-C`, `context:selector`): the built-in `DSH` context
  (flat node-group files on `DSH_NODEGROUP_PATH`) plus pluggable helper programs
  run from a trusted directory. First helper: **PVE** (Proxmox VE), resolving
  guests and nodes by tag, pool, node, vmid (exact or range), name (glob),
  type, status, and class, with two-tier introspection (`PVE:help`,
  `PVE:<cluster>:help`).

### CSM features
- `dsh.csm` takes the PSSP working collective (`-w`) and the DSM `-n`/`-N`/`-a`
  node forms interchangeably — the historical bridge between the two grammars —
  and adds CSM-style reporting: `-R`/`--reports <dir>`, `--reportName`,
  `--noReporting`, `-W`/`--noFileWriting`, and `--log`/`--noLogging`.

### PSSP features
- `-Y domain` resolves `@netgroup` collectives in a named NIS domain (via
  `yp_match`, following nested netgroups) where NIS client support is built in.

### Contrib wrappers
- `contrib/` ships dialect-adaptive helper scripts (each detects the installed
  dialect via a shared `dsh-personality.sh`): `sdsh` (dsh over key-only ssh),
  `dshpass` (dsh over password ssh via `sshpass`, for freshly imaged hosts),
  `dipmi` (fan `ipmitool` out over a BMC list), and `dldapsearch` + `dldapcheck`
  (run one LDAP query across replicas — show each server's data, or report
  whether the replicas agree).

### Build and portability
- autotools build; the version is derived from git tags. Builds on Linux, the
  \*BSDs, and Enterprise Linux back to EL7 (gcc 4.8.5, glibc 2.17). CI covers
  Ubuntu, AlmaLinux 8/9/10, FreeBSD/OpenBSD/NetBSD, plus ASan, UBSan, and TSan
  lanes.
- Hardening throughout: closed standard fds bound to `/dev/null` at startup,
  fixed resolver crashes and memory leaks, and strict option parsing.

### Known gaps
- Loadable *device* context helpers are not yet implemented. Device *targets*
  work (`-d`/`-D`/`-A` via the built-in device groups), and *node* context
  plugins work (e.g. PVE), but routing a device through a context helper (a
  `context:` prefix on `-d`/`-D`) fails loud rather than being silently
  accepted.
