# The bundled context helpers (e.g. PVE) serve the dsm dialect's loadable
# contexts, so they are built and installed only with a dsm build.  Automake
# still distributes the directory (via DIST_SUBDIRS) from either dialect.
# Keep it ahead of tests: a bare `make check' must generate the helper before
# context-pve.test looks for it.
if DIALECT_DSM
context_dir = context
endif
SUBDIRS = dsh dshbak contrib $(context_dir) tests

EXTRA_DIST = autogen.sh dsh.spec git-version-gen \
	README.md NEWS.md INSTALL.md AUTHORS.md CHANGELOG.md LICENSE \
	docs/wiki

DISTCHECK_CONFIGURE_FLAGS = \
	CFLAGS="-Wall -pedantic -Wshadow -Wpointer-arith -Wcast-align -Wmissing-prototypes -Wmissing-declarations -Wnested-externs -Winline -W -Werror"

# Bake the resolved version into the dist tarball so a re-bootstrapped tarball
# (no .git) still reports its release version via git-version-gen.
dist-hook:
	echo '$(VERSION)' > '$(distdir)/.tarball-version'
