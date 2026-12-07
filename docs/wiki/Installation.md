# Installation

yadsh uses autotools and needs only a C compiler, `make`, and a POSIX threads
library. GNU Readline is used for the interactive shell when present.

## From a release tarball

```sh
tar xzf dsh-X.Y.Z.tar.gz
cd dsh-X.Y.Z
./configure                 # default dialect: pssp
make
make check                 # run the test suite
sudo make install
```

Release tarballs and RPMs are on the
[Releases page](https://github.com/lslile/yadsh/releases).

## From a git checkout

The checkout needs the autotools bootstrap first:

```sh
./autogen.sh               # bootstraps configure (or: autoreconf -fi)
./configure
make && make check
sudo make install
```

## Choosing the dialect

The dialect is selected at configure time. You can build and install all three;
they are coinstallable.

```sh
./configure --enable-dialect=pssp    # dsh.pssp  (default)
./configure --enable-dialect=dsm     # dsh.dsm
./configure --enable-dialect=csm     # dsh.csm
```

Each build installs its own binary (`dsh.pssp`, `dsh.dsm`, `dsh.csm`) plus a
`dsh` symlink pointing at the dialect that build selected as default. To ship all
three, configure/build/install once per dialect. See **[[Choosing a Dialect]]**.

## Useful configure options

| Option | Effect |
|--------|--------|
| `--enable-dialect=pssp\|dsm\|csm` | select the command grammar (default `pssp`) |
| `--with-nodegroup-path=DIR` | system node-group directory for the built-in `DSH` context (default `SYSCONFDIR/yadsh/DSH`) |
| `--with-devicegroup-path=DIR` | system device-group directory (DSM, default `SYSCONFDIR/yadsh/devices`) |
| `--with-context-path=DIR` | trusted directory for loadable context helpers (default `LIBEXECDIR/yadsh/context`) |

## Platforms

Builds on Linux, the \*BSDs, and Enterprise Linux back to **EL7** (gcc 4.8.5,
glibc 2.17). CI covers Ubuntu, AlmaLinux 8/9/10, and FreeBSD/OpenBSD/NetBSD,
with AddressSanitizer, UndefinedBehavior, and ThreadSanitizer lanes.

### Building on CentOS 7 / EL7

The canonical tree ships generated autotools files made with a newer automake, so
on EL7 (automake 1.13) run `autoreconf -fi` (or `./autogen.sh`) before
`./configure`, otherwise `make` tries to re-run a missing `aclocal-1.x`.

CentOS 7 reached end of life on 2024-06-30; the stock `mirrorlist.centos.org` is
gone. Point yum at a stable vault mirror rather than `vault.centos.org` (whose
CDN intermittently 403s individual objects), e.g.:

```
baseurl=https://archive.kernel.org/centos-vault/7.9.2009/os/x86_64/
# also /updates/x86_64/ and /extras/x86_64/
```

See [`INSTALL.md`](https://github.com/lslile/yadsh/blob/main/INSTALL.md) in the
source tree for the full requirements and options.
