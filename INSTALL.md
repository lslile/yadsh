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

## Building on CentOS 7 / EL7

CentOS 7 reached end-of-life on 2024-06-30, so a stock `centos:7` image can no
longer install packages: its repos point at the retired `mirror.centos.org` /
`mirrorlist.centos.org`. The archived packages live at `vault.centos.org`, but
that host is now a CloudFront CDN that intermittently returns **HTTP 403** on
individual objects even though the content exists — a flaky edge, not an outage.
Rewriting the repos to a stable archive mirror avoids it. For example:

```sh
cat > /etc/yum.repos.d/CentOS-Base.repo <<'EOF'
[base]
name=CentOS-7 - Base
baseurl=https://archive.kernel.org/centos-vault/7.9.2009/os/x86_64/
gpgcheck=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-CentOS-7
[updates]
name=CentOS-7 - Updates
baseurl=https://archive.kernel.org/centos-vault/7.9.2009/updates/x86_64/
gpgcheck=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-CentOS-7
[extras]
name=CentOS-7 - Extras
baseurl=https://archive.kernel.org/centos-vault/7.9.2009/extras/x86_64/
gpgcheck=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-CentOS-7
EOF
yum -y install gcc make autoconf automake libtool gettext-devel git
```

The stock `RPM-GPG-KEY-CentOS-7` key still verifies these packages. Other stable
mirrors: `linuxsoft.cern.ch/centos-vault/7.9.2009`,
`mirror.nsc.liu.se/centos-store/7.9.2009`.

When building from a git checkout on EL7, bootstrap with the host's own autotools
(`autoreconf -fi`) before `./configure`: a tree whose generated files came from a
newer automake will otherwise try to re-run a version of `aclocal` that EL7 does
not have.
