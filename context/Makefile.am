# Bundled context helper programs for the dsm dialect's loadable contexts.
# Each helper installs into $(libexecdir)/yadsh/context -- the single trusted
# directory dsh.dsm executes a context helper from (it must be root-owned and
# not group/world-writable there for a privileged dsh to use it) -- and ships a
# dsh.context.<name>(1) man page built from a .in template so the installed
# paths are substituted in.

contextexecdir = $(libexecdir)/yadsh/context
dist_contextexec_SCRIPTS = pve

man_MANS = dsh.context.pve.1
CLEANFILES = dsh.context.pve.1
EXTRA_DIST = dsh.context.pve.1.in

# Substitute the compiled-in locations into the man page so it documents the
# actual paths this build installs to.
edit = sed \
	-e 's,@libexecdir\@,$(libexecdir),g' \
	-e 's,@sysconfdir\@,$(sysconfdir),g' \
	-e 's,@VERSION\@,$(VERSION),g'

dsh.context.pve.1: Makefile $(srcdir)/dsh.context.pve.1.in
	rm -f dsh.context.pve.1
	$(edit) $(srcdir)/dsh.context.pve.1.in > dsh.context.pve.1
