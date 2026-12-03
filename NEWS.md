# yadsh release notes

Notable, user-visible changes. Pre-fork history is in
[`CHANGELOG.md`](CHANGELOG.md); the full record is in the git log.

## Unreleased

First modern release of the C reimplementation. Highlights since the 1.22
PSSP-only codebase:

### Dialects
- Build-time dialect selection (`--enable-dialect=pssp|dsm`) produces two
  coinstallable binaries, `dsh.pssp` and `dsh.dsm`, that share one engine, plus
  a `dsh` symlink to the default. `pssp` follows IBM PSSP (SA22-7351); `dsm`
  follows IBM AIX DSM.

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

### PSSP features
- `-Y domain` resolves `@netgroup` collectives in a named NIS domain (via
  `yp_match`, following nested netgroups) where NIS client support is built in.

### Build and portability
- autotools build; the version is derived from git tags. Builds on Linux, the
  \*BSDs, and Enterprise Linux back to EL7 (gcc 4.8.5, glibc 2.17). CI covers
  Ubuntu, AlmaLinux 8/9/10, FreeBSD/OpenBSD/NetBSD, plus ASan, UBSan, and TSan
  lanes.
- Hardening throughout: closed standard fds bound to `/dev/null` at startup,
  fixed resolver crashes and memory leaks, and strict option parsing.

### Known gaps
- Device contexts (`-D`, network devices as distinct from POSIX nodes) are not
  yet implemented and are rejected rather than silently accepted.
