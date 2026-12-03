#!/bin/sh
# Bootstrap the build system from a git checkout: regenerate configure and the
# Makefile.in files with the autotools.  Release tarballs already ship these,
# so this is only needed when building from git.
#
# By default it then runs ./configure, passing along any arguments given to
# this script (e.g. ./autogen.sh --enable-dialect=dsm).  Set NOCONFIGURE=1 to
# stop after bootstrapping.
set -e

srcdir=$(dirname "$0")
cd "$srcdir"

autoreconf --force --install --verbose

if [ -n "$NOCONFIGURE" ]; then
	echo "Skipping configure (NOCONFIGURE set); run ./configure when ready."
	exit 0
fi

echo "Running ./configure $*"
exec ./configure "$@"
