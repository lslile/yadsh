# Test harness: run with `make check`. Tests are plain POSIX-sh scripts that
# exit 0 (pass) / non-zero (fail); automake's test runner aggregates them.

# The configured dialect decides which dsh binary is built and which dsh tests
# apply: the PSSP tests drive -w / RCMD_PGM, the DSM test drives -n / -r.
# dshbak.test is dialect-neutral and always runs.
if DIALECT_DSM
dsh_binary = dsh.dsm
dialect_TESTS = dsh-dsm.test dsh-dsm-notify.test dsh-dsm-filedist.test \
		dsh-dsm-context.test dsh-dsm-memberaddr.test dsh-dsm-loader.test \
		dsh-dsm-device.test dsh-dsm-ipv6.test context-pve.test
else
if DIALECT_CSM
dsh_binary = dsh.csm
dialect_TESTS = dsh-csm.test dsh-csm-ipv6.test
else
dsh_binary = dsh.pssp
dialect_TESTS = dsh.test dsh-interactive.test dsh-pssp-ipv6.test
endif
endif

AM_TESTS_ENVIRONMENT = \
	DSH='$(abs_top_builddir)/dsh/$(dsh_binary)'; export DSH; \
	DSHBAK='$(abs_top_builddir)/dshbak/dshbak'; export DSHBAK; \
	FAKE_RCMD='$(abs_srcdir)/fake-rcmd'; export FAKE_RCMD; \
	PVE_SYSTEM_CONF='$(sysconfdir)/yadsh/context/PVE.conf'; export PVE_SYSTEM_CONF; \
	DSHPATH=''; export DSHPATH; \
	unset DSH_COLLATE FANOUT DSH_TIMEOUT HN_METHOD DSH_DEBUG WCOLL \
	      RCMD_PGM DSH_REMOTE_CMD \
	      DSH_NODE_LIST DSH_NODEGROUP_PATH DSH_NODE_RSH DSH_NODE_OPTS \
	      DSH_FANOUT DSH_SYNTAX DSH_PATH;

# netgroup_null is a compiled C regression test (dialect-neutral): it stubs the
# libc netgroup calls and drives resolv_netgroup() with null-/empty-host
# triples, guarding against the strdup(NULL) segfault.  resolv.c is compiled
# straight into it (it pulls in only libc), with per-target CPPFLAGS so its
# object stays separate from the dsh binary's.  It builds on glibc only
# (NETGROUP_STUB_TEST): the stub matches glibc's setnetgrent() prototype and
# needs ELF symbol interposition; the BSDs differ.  The resolv.c fix builds
# everywhere regardless.
# Defined unconditionally so each test's conditional can use '+=' (automake
# treats the conditions as independent, even though YP implies STUB).
check_PROGRAMS =

if NETGROUP_STUB_TEST
check_PROGRAMS += netgroup_null
netgroup_null_SOURCES = netgroup_null.c $(top_srcdir)/dsh/resolv.c
netgroup_null_CPPFLAGS = -I$(top_srcdir)/dsh -I$(top_builddir)
# Instrument the test (and its copy of resolv.c) under --enable-asan/--enable-tsan,
# matching the dsh binaries; SANITIZE_FLAGS is empty in a normal build.
netgroup_null_CFLAGS = $(SANITIZE_FLAGS)
netgroup_null_LDFLAGS = $(SANITIZE_FLAGS)
dialect_TESTS += netgroup_null
endif

# netgroup_yp is a compiled C behaviour test for `-Y domain' routing: it stubs
# yp_match(), getdomainname() and the netgroup calls (ELF interposition) and
# checks that a foreign -Y uses the yp_match() walk while the bound/absent cases
# use getnetgrent().  It needs both glibc (interposition) and the yp path
# compiled in (HAVE_YP); NETGROUP_YP_TEST is true only then, and only then is
# NETGROUP_STUB_TEST (glibc) also true, so check_PROGRAMS is already set.
if NETGROUP_YP_TEST
check_PROGRAMS += netgroup_yp
netgroup_yp_SOURCES = netgroup_yp.c $(top_srcdir)/dsh/resolv.c
netgroup_yp_CPPFLAGS = -I$(top_srcdir)/dsh -I$(top_builddir)
netgroup_yp_CFLAGS = $(SANITIZE_FLAGS)
netgroup_yp_LDFLAGS = $(SANITIZE_FLAGS)
dialect_TESTS += netgroup_yp
endif

TESTS = dshbak.test $(dialect_TESTS)

# Ship every dialect's test scripts in the tarball regardless of which dialect
# was configured, so `make dist' from either build yields a tree that can
# `make check' both.
EXTRA_DIST = dshbak.test dsh.test dsh-interactive.test dsh-dsm.test \
	     dsh-dsm-notify.test dsh-dsm-filedist.test dsh-dsm-context.test \
	     dsh-dsm-memberaddr.test dsh-dsm-loader.test dsh-dsm-device.test \
	     dsh-dsm-ipv6.test dsh-csm-ipv6.test dsh-pssp-ipv6.test \
	     context-pve.test dsh-csm.test \
	     notify-pty.py fake-rcmd netgroup_null.c netgroup_yp.c
