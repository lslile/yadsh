# Installing yadsh

## Requirements

- A C compiler and `make`.
- A POSIX threads library (`-pthread`).
- GNU autotools (`autoconf`, `automake`) — only when building from a git
  checkout; release tarballs ship a ready `configure`.
- GNU Readline (optional) for the interactive shell; configure
  `--without-readline` to skip it.
- A remote shell at runtime: `ssh` (default) or `rsh`.

## Quick start

From a release tarball:

```sh
./configure
make
make check          # optional: run the test suite
sudo make install
```

From a git checkout, bootstrap `configure` first:

```sh
./autogen.sh        # or: autoreconf -i
./configure
make
sudo make install
```

## Choosing a dialect

Each build produces one dialect binary; choose it at configure time:

```sh
./configure --enable-dialect=pssp   # IBM PSSP grammar (default) -> dsh.pssp
./configure --enable-dialect=dsm    # IBM AIX DSM grammar        -> dsh.dsm
```

The binaries are coinstallable, so you can configure, build, and install each
in turn. `make install` also creates a `dsh` symlink pointing at the dialect of
the current build.

## Project-specific configure options

- `--enable-dialect=pssp|dsm` — CLI grammar to build (default `pssp`).
- `--with-rsh=PROG`, `--with-ssh=PROG` — remote shell programs to use.
- `--with-dshpath=PATH` — default remote `PATH`.
- `--with-nodegroup-path=DIR` — compiled-in DSH node-group search path (dsm).
- `--with-context-path=DIR` — trusted loadable-context directory (dsm;
  defaults under `$(libexecdir)/yadsh/context`).
- `--with-readline` / `--without-readline` — interactive-shell line editing.
- `--enable-asan`, `--enable-ubsan`, `--enable-tsan` — sanitizer builds for
  development and CI (ASan and TSan are mutually exclusive).

Run `./configure --help` for the full list, including the standard autotools
paths (`--prefix`, `--bindir`, `--sysconfdir`, `--libexecdir`).

## Installed files

- `bindir/dsh.pssp` and/or `bindir/dsh.dsm`, with a `dsh` symlink to the
  default build.
- `bindir/dshbak`.
- Man pages: `dsh.pssp(1)`, `dsh.dsm(1)`, `dshbak(1)`, and any bundled context
  helpers (e.g. `dsh.context.pve(1)`).
- DSM loadable-context helpers under `libexecdir/yadsh/context/`.

## Tested platforms

Linux (Ubuntu, AlmaLinux 8/9/10), the \*BSDs (FreeBSD, OpenBSD, NetBSD), and
Enterprise Linux back to EL7 (gcc 4.8.5, glibc 2.17).
