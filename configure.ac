
dnl Process this file with autoconf to produce a configure script.
AC_INIT([dsh], [m4_esyscmd_s([sh ./git-version-gen .tarball-version])])
AC_CONFIG_HEADERS([config.h])
dnl Expose pipe2() and friends (sets _GNU_SOURCE etc.) where the platform
dnl offers them, so proc_spawn can create pipes with O_CLOEXEC atomically.
AC_USE_SYSTEM_EXTENSIONS
AM_INIT_AUTOMAKE([foreign])

dnl Checks for programs.
AC_PROG_AWK
AC_PROG_CC
AC_PROG_INSTALL
AC_PROG_LN_S

dnl Optional sanitizer builds (developer / CI use).  --enable-asan and
dnl --enable-ubsan add the sanitizer flags to this project's own targets
dnl only, leaving the user's CFLAGS intact.  ASan and ThreadSanitizer are
dnl mutually exclusive; TSan arrives with the threaded engine (T9).
AC_ARG_ENABLE([asan],
  [AS_HELP_STRING([--enable-asan], [build with AddressSanitizer (-fsanitize=address)])],
  [enable_asan=$enableval], [enable_asan=no])
AC_ARG_ENABLE([ubsan],
  [AS_HELP_STRING([--enable-ubsan], [build with UndefinedBehaviorSanitizer (-fsanitize=undefined)])],
  [enable_ubsan=$enableval], [enable_ubsan=no])
AC_ARG_ENABLE([tsan],
  [AS_HELP_STRING([--enable-tsan], [build with ThreadSanitizer (-fsanitize=thread)])],
  [enable_tsan=$enableval], [enable_tsan=no])
SANITIZE_FLAGS=
AS_IF([test "x$enable_tsan" = xyes && test "x$enable_asan" = xyes],
  [AC_MSG_ERROR([--enable-tsan cannot be combined with --enable-asan])])
AS_IF([test "x$enable_asan" = xyes],
  [SANITIZE_FLAGS="$SANITIZE_FLAGS -fsanitize=address"])
AS_IF([test "x$enable_ubsan" = xyes],
  [SANITIZE_FLAGS="$SANITIZE_FLAGS -fsanitize=undefined"])
AS_IF([test "x$enable_tsan" = xyes],
  [SANITIZE_FLAGS="$SANITIZE_FLAGS -fsanitize=thread"])
AS_IF([test -n "$SANITIZE_FLAGS"],
  [SANITIZE_FLAGS="$SANITIZE_FLAGS -fno-omit-frame-pointer -g"])
AC_SUBST([SANITIZE_FLAGS])

dnl ******************************
dnl Dialect selection (T14)
dnl ******************************
dnl Build-time CLI grammar selection.  Each build produces exactly one
dnl dialect binary (dsh.$DIALECT); `make install' adds a convenience `dsh'
dnl symlink pointing at it.  Default is pssp so existing scripts and ~/bin
dnl wrappers never break.  pssp = IBM PSSP dsh syntax; dsm = IBM DSM dsh
dnl syntax (AIX Distributed Systems Management); csm = IBM CSM dsh syntax
dnl (Cluster Systems Management, the PSSP->CSM->DSM lineage bridge).  The
dnl binaries are coinstallable (dsh.pssp, dsh.dsm, dsh.csm) and share the
dnl engine; only the parser and usage text differ per dialect.
AC_ARG_ENABLE([dialect],
  [AS_HELP_STRING([--enable-dialect=pssp|dsm|csm],
    [CLI grammar to build (default: pssp)])],
  [dialect=$enableval], [dialect=pssp])
AS_CASE([$dialect],
  [pssp], [],
  [dsm], [],
  [csm], [],
  [AC_MSG_ERROR([invalid --enable-dialect=$dialect (expected pssp, dsm, or csm)])])
AC_SUBST([DIALECT], [$dialect])
AM_CONDITIONAL([DIALECT_DSM], [test "x$dialect" = xdsm])
AM_CONDITIONAL([DIALECT_CSM], [test "x$dialect" = xcsm])

dnl Checks for libraries.
AC_SEARCH_LIBS(inet_aton, resolv)
AC_SEARCH_LIBS(gethostbyname, nsl)
AC_SEARCH_LIBS(basename, gen)

dnl POSIX threads (T4 engine).  -pthread sets the right compile/link mode on
dnl gcc/clang; AC_SEARCH_LIBS also links the library explicitly where the flag
dnl alone does not (e.g. -lpthreads on AIX).
PTHREAD_CFLAGS="-pthread"
AC_SUBST([PTHREAD_CFLAGS])
AC_SEARCH_LIBS([pthread_create], [pthread pthreads], [],
  [AC_MSG_ERROR([POSIX threads are required to build the dsh engine])])

dnl ******************************
dnl readline checking
dnl ******************************
msg_readline=no
AC_ARG_WITH(readline,      [  --with-readline         use readline [default=yes]])
if test "x$with_readline" != "xno"; then
LIBS="$LIBS -lreadline"

	dnl Let's check all the possible places for readline
	for termlib in ncurses curses termcap terminfo termlib ; do
		AC_CHECK_LIB(${termlib}, tputs, [LIBS="-l${termlib} $LIBS"; break])
		LIBS="$ac_save_LIBS"
	done

	AC_MSG_CHECKING(for readline)
	AC_TRY_LINK(,[(void)readline(0);], RL_LIBS="-lreadline",
		AC_TRY_LINK(,[(void)readline(0);], 
		RL_LIBS="-lreadline -l${termlib}"))

	if test "x$RL_LIBS" = "x"; then
		AC_MSG_RESULT(not found)
	else
		AC_MSG_RESULT(found)
	fi
fi

if test "x$RL_LIBS" != "x"; then
	AC_MSG_CHECKING(for basic readline functions)

	ac_save_LIBS="$LIBS"

	LIBS="$LIBS $RL_LIBS"
	AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
char *line; 
line = readline("prompt");], 
	[AC_TRY_LINK([
#include <stdio.h>
#include <readline/history.h>], [
add_history("test");],
	[msg_readline=partial])])

	LIBS="$ac_save_LIBS"

	if test "xmsg_readline" = "xno"; then
		AC_MSG_RESULT(no)
	else
		AC_MSG_RESULT(yes)
	fi
fi
if test "x$msg_readline" != "xno"; then
	AC_MSG_CHECKING(for extra readline functions)

	ac_save_LIBS="$LIBS"

	LIBS="$LIBS $RL_LIBS"
	AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
rl_callback_read_char();], 
	[AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
static void execline(char *line)
{}
rl_callback_handler_install("prompt", execline);],
	[AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
rl_callback_handler_remove();],
	[AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
rl_forced_update_display();],
	[msg_readline=full])])])])

	LIBS="$ac_save_LIBS"

	if test "x$msg_readline" != "xfull"; then
		AC_MSG_RESULT(no)
	else
		AC_MSG_RESULT(yes)
	fi
fi

if test "x$msg_readline" = "xpartial"; then
	AC_DEFINE(HAVE_READLINE, 1, [Define if we have readline support])
fi
if test "x$msg_readline" = "xfull"; then
	AC_DEFINE(HAVE_READLINE, 1, [Define if we have readline support])
	AC_DEFINE(HAVE_READLINE_EXTRA, 1, [Define if we have extra readline support])
fi

dnl The interactive prompt cancels the current line on Ctrl-C using
dnl rl_event_hook / rl_done / rl_replace_line.  A thin readline (or an
dnl editline shim) may lack these, so probe for them; without them the
dnl prompt simply ignores Ctrl-C instead (see dsh.c).
if test "x$msg_readline" != "xno"; then
	AC_MSG_CHECKING(for readline line-cancel support)
	ac_save_LIBS="$LIBS"
	LIBS="$LIBS $RL_LIBS"
	AC_TRY_LINK([
#include <stdio.h>
#include <readline/readline.h>], [
	rl_event_hook = 0;
	rl_done = 0;
	rl_replace_line("", 0);],
	[AC_DEFINE(HAVE_RL_LINE_CANCEL, 1,
		[Define if readline provides rl_event_hook, rl_done and rl_replace_line])
	 AC_MSG_RESULT(yes)],
	[AC_MSG_RESULT(no)])
	LIBS="$ac_save_LIBS"
fi
AC_SUBST(RL_CFLAGS)
AC_SUBST(RL_LIBS)

dnl
dnl begin --with-rsh
dnl

# What remote shell transport should dsh default to using?
AC_ARG_WITH(
  [rsh],
  [  --with-rsh		  Specify the remote shell program (default rsh)], ,
  [with_rsh="rsh ssh"])

if test no = "$with_rsh"; then
  AC_MSG_WARN([Failed to find usable remote shell. Using 'rsh'.])
  with_rsh=rsh
elif test yes = "$with_rsh"; then
  # Make --with-rsh mean the same thing as --with-rsh=rsh
  with_rsh=rsh
fi

if echo $with_rsh |grep ^/ >/dev/null; then
  # If $with_rsh is an absolute path, issue a warning if the executable
  # doesn't exist or isn't usable, but then trust the user and use it
  # regardless
  with_default_rsh=$with_rsh
  AC_MSG_CHECKING([for a remote shell])
  if ! test -f $with_rsh \
      || ! test -x $with_rsh; then
    # warn the user that they may encounter problems
    AC_MSG_WARN([$with_rsh is not a path to an executable file])
  fi
else
  # Search for a remote shell
  dnl AC_CHECK_PROGS([with_default_rsh], [$with_rsh], "rsh")
  AC_PATH_PROGS([with_default_rsh], [$with_rsh], , [$PATH])
fi

AC_DEFINE_UNQUOTED(
  [RSH_DFLT], ["$with_default_rsh"],
  [The default remote shell to use.])
RSH_DFLT=$with_default_rsh
AC_SUBST(RSH_DFLT)
dnl
dnl end --with-rsh
dnl

dnl
dnl begin --with-ssh
dnl

# What remote secure shell transport should dsh default to using?
AC_ARG_WITH(
  [ssh],
  [  --with-ssh		  Specify the remote secure shell program (default ssh)], ,
  [with_ssh="ssh"])

if test no = "$with_ssh"; then
  AC_MSG_WARN([Failed to find usable remote shell. Using 'ssh'.])
  with_ssh=ssh
elif test yes = "$with_ssh"; then
  # Make --with-ssh mean the same thing as --with-ssh=ssh
  with_ssh=ssh
fi

if echo $with_ssh |grep ^/ >/dev/null; then
  # If $with_ssh is an absolute path, issue a warning if the executable
  # doesn't exist or isn't usable, but then trust the user and use it
  # regardless
  with_default_ssh=$with_ssh
  AC_MSG_CHECKING([for a remote shell])
  if ! test -f $with_ssh \
      || ! test -x $with_ssh; then
    # warn the user that they may encounter problems
    AC_MSG_WARN([$with_ssh is not a path to an executable file])
  fi
else
  # Search for a remote shell
  dnl AC_CHECK_PROGS([with_default_ssh], [$with_ssh], "ssh")
  AC_PATH_PROGS([with_default_ssh], [$with_ssh], , [$PATH])
fi

AC_DEFINE_UNQUOTED(
  [SSH_DFLT], ["$with_default_ssh"],
  [The default secure shell to use.])
SSH_DFLT=$with_default_ssh
AC_SUBST(SSH_DFLT)
dnl
dnl end --with-ssh
dnl

# What is the default for DSHPATH?
AC_ARG_WITH(dshpath,
	[  --with-dshpath=PATH	  The default value for DSHPATH],
	[with_dshpath=$withval],
	[with_dshpath=''])
if test "$with_dshpath" != "yes" && test -z "$with_dshpath"; then
	with_dshpath=''
else
	AC_MSG_RESULT([Setting default DSHPATH to $with_dshpath])
	AC_DEFINE_UNQUOTED(DSHPATH_DFLT,"$with_dshpath", Define to specify the default DSHPATH.)
fi

dnl ******************************
dnl --with-nodegroup-path (T15)
dnl ******************************
dnl Compiled-in default search path for the built-in DSH context's node-group
dnl files, used when DSH_NODEGROUP_PATH is unset (after the user's XDG config
dnl dir).  Defaults to $(sysconfdir)/yadsh/DSH; a packager may override it, or
dnl extend it with a colon-separated list.  It is injected into the build via
dnl AM_CPPFLAGS at make time (dsh/Makefile.am), NOT with AC_DEFINE here, so that
dnl $(sysconfdir) expands under --prefix/--sysconfdir instead of freezing to the
dnl literal ${prefix}/etc at configure time.
AC_ARG_WITH([nodegroup-path],
  [AS_HELP_STRING([--with-nodegroup-path=PATH],
    [compiled-in default DSH node-group search path @<:@SYSCONFDIR/yadsh/DSH@:>@])],
  [], [with_nodegroup_path=''])
AS_IF([test "x$with_nodegroup_path" = x \
       || test "x$with_nodegroup_path" = xyes \
       || test "x$with_nodegroup_path" = xno],
  [NODEGROUP_PATH_DEFAULT='$(sysconfdir)/yadsh/DSH'],
  [dnl The value is substituted verbatim into a make variable and then into a
   dnl single-quoted -D"..." compiler argument, so it must be used literally.
   dnl Reject every character that is special in one of those layers rather than
   dnl try to escape each: quote/backslash (shell, C string), `$'/backtick (make
   dnl and shell expansion, e.g. $(sysconfdir) or $(shell ...)), `#' (starts a
   dnl comment in a make assignment, truncating the value) and a newline (ends
   dnl the make assignment line).  (The default, set in the other branch,
   dnl intentionally keeps its own $(sysconfdir).)
   AS_CASE([$with_nodegroup_path],
     [*\'* | *\"* | *\\* | *\$* | *\`*],
       [AC_MSG_ERROR([--with-nodegroup-path must not contain quotes, a backslash, a dollar sign, or a backtick])])
   AS_CASE([$with_nodegroup_path],
     [*"$as_nl"*],
       [AC_MSG_ERROR([--with-nodegroup-path must not contain a newline])])
   dnl A literal hash cannot go in an AS_CASE pattern (m4 mangles it), so detect
   dnl it with parameter expansion: stripping from the first hash changes the
   dnl value only when one is present.  A hash would start a comment in the make
   dnl assignment and truncate the path.
   AS_IF([test "x$with_nodegroup_path" != "x${with_nodegroup_path%%[#]*}"],
     [AC_MSG_ERROR([--with-nodegroup-path must not contain a hash])])
   dnl Leading or trailing whitespace is trimmed by make from the assignment, so
   dnl it would not survive literally.  (Internal whitespace is preserved and is
   dnl allowed.)  Use shell variables for the space and tab so no literal tab has
   dnl to appear in an AS_CASE pattern.
   dsh_sp=' '
   dsh_tab=`printf '\t'`
   AS_CASE([$with_nodegroup_path],
     ["$dsh_sp"* | "$dsh_tab"* | *"$dsh_sp" | *"$dsh_tab"],
       [AC_MSG_ERROR([--with-nodegroup-path must not have leading or trailing whitespace])])
   NODEGROUP_PATH_DEFAULT="$with_nodegroup_path"])
AC_SUBST([NODEGROUP_PATH_DEFAULT])

dnl --with-devicegroup-path (T16)
dnl ******************************
dnl Compiled-in default search path for the built-in DSH context's DEVICE-group
dnl files, used when DSH_DEVICEGROUP_PATH is unset (after the user's XDG config
dnl dir).  Defaults to $(sysconfdir)/yadsh/devices.  A yadsh extension (IBM's DSH
dnl context has no device groups).  Injected via AM_CPPFLAGS at make time, not
dnl AC_DEFINE, and rejected for the same make/compiler-special characters, for
dnl the same layered reasons as --with-nodegroup-path above.
AC_ARG_WITH([devicegroup-path],
  [AS_HELP_STRING([--with-devicegroup-path=PATH],
    [compiled-in default DSH device-group search path @<:@SYSCONFDIR/yadsh/devices@:>@])],
  [], [with_devicegroup_path=''])
AS_IF([test "x$with_devicegroup_path" = x \
       || test "x$with_devicegroup_path" = xyes \
       || test "x$with_devicegroup_path" = xno],
  [DEVICEGROUP_PATH_DEFAULT='$(sysconfdir)/yadsh/devices'],
  [AS_CASE([$with_devicegroup_path],
     [*\'* | *\"* | *\\* | *\$* | *\`*],
       [AC_MSG_ERROR([--with-devicegroup-path must not contain quotes, a backslash, a dollar sign, or a backtick])])
   AS_CASE([$with_devicegroup_path],
     [*"$as_nl"*],
       [AC_MSG_ERROR([--with-devicegroup-path must not contain a newline])])
   AS_IF([test "x$with_devicegroup_path" != "x${with_devicegroup_path%%[#]*}"],
     [AC_MSG_ERROR([--with-devicegroup-path must not contain a hash])])
   dsh_sp=' '
   dsh_tab=`printf '\t'`
   AS_CASE([$with_devicegroup_path],
     ["$dsh_sp"* | "$dsh_tab"* | *"$dsh_sp" | *"$dsh_tab"],
       [AC_MSG_ERROR([--with-devicegroup-path must not have leading or trailing whitespace])])
   DEVICEGROUP_PATH_DEFAULT="$with_devicegroup_path"])
AC_SUBST([DEVICEGROUP_PATH_DEFAULT])

dnl --with-context-path (T15)
dnl ******************************
dnl Compiled-in directory that loadable context helper programs are executed
dnl from (the only trusted location; dsh refuses a helper that is not a
dnl root-owned, non-writable regular file there).  Defaults to
dnl $(libexecdir)/yadsh/context.  Injected via AM_CPPFLAGS at make time (not
dnl AC_DEFINE) for the same reason as the node-group path: so $(libexecdir)
dnl expands under --prefix/--libexecdir rather than freezing here.  The value is
dnl rejected for the same make/compiler-special characters, for the same layered
dnl reasons documented above.
AC_ARG_WITH([context-path],
  [AS_HELP_STRING([--with-context-path=PATH],
    [compiled-in directory for loadable context helpers @<:@LIBEXECDIR/yadsh/context@:>@])],
  [], [with_context_path=''])
AS_IF([test "x$with_context_path" = x \
       || test "x$with_context_path" = xyes \
       || test "x$with_context_path" = xno],
  [CONTEXT_PATH_DEFAULT='$(libexecdir)/yadsh/context'],
  [AS_CASE([$with_context_path],
     [*\'* | *\"* | *\\* | *\$* | *\`*],
       [AC_MSG_ERROR([--with-context-path must not contain quotes, a backslash, a dollar sign, or a backtick])])
   AS_CASE([$with_context_path],
     [*"$as_nl"*],
       [AC_MSG_ERROR([--with-context-path must not contain a newline])])
   AS_IF([test "x$with_context_path" != "x${with_context_path%%[#]*}"],
     [AC_MSG_ERROR([--with-context-path must not contain a hash])])
   dsh_sp=' '
   dsh_tab=`printf '\t'`
   AS_CASE([$with_context_path],
     ["$dsh_sp"* | "$dsh_tab"* | *"$dsh_sp" | *"$dsh_tab"],
       [AC_MSG_ERROR([--with-context-path must not have leading or trailing whitespace])])
   CONTEXT_PATH_DEFAULT="$with_context_path"])
AC_SUBST([CONTEXT_PATH_DEFAULT])

dnl Checks for header files.
AC_HEADER_STDC
AC_HEADER_SYS_WAIT
AC_CHECK_HEADERS(fcntl.h sys/time.h string.h unistd.h netdb.h getopt.h readline/readline.h readline/history.h)

dnl Checks for typedefs, structures, and compiler characteristics.
AC_C_CONST
AC_TYPE_PID_T
AC_HEADER_TIME

dnl Checks for library functions.
AC_FUNC_MMAP
AC_TYPE_SIGNAL
AC_FUNC_VPRINTF
AC_CHECK_FUNCS(unsetenv putenv select strdup strerror getopt_long readline add_history read_history write_history append_history pipe2 fexecve)

dnl The threaded engine fork()s from worker threads, so each pipe must be created
dnl close-on-exec atomically (a plain pipe()+fcntl() leaves a window in which a
dnl peer worker's fork inherits the fd).  Require pipe2(); every supported target
dnl (EL7+, the BSDs) provides it.
AS_IF([test "x$ac_cv_func_pipe2" != xyes],
  [AC_MSG_ERROR([pipe2() is required: the threaded engine needs atomic close-on-exec pipe creation.])])

dnl The netgroup null-host regression test (tests/netgroup_null.c) stubs the
dnl libc netgroup calls and relies on their glibc prototypes (setnetgrent()
dnl returns int) and on ELF executable symbol interposition.  On the BSDs
dnl setnetgrent() returns void, so the stub will not compile there; build and
dnl run that test on glibc only.  The resolv.c fix itself builds everywhere.
AC_CACHE_CHECK([for glibc], [dsh_cv_glibc],
  [AC_COMPILE_IFELSE(
     [AC_LANG_PROGRAM([[#include <features.h>
#ifndef __GLIBC__
# error not glibc
#endif]], [[]])],
     [dsh_cv_glibc=yes], [dsh_cv_glibc=no])])
AM_CONDITIONAL([NETGROUP_STUB_TEST], [test "x$dsh_cv_glibc" = xyes])

dnl Optional NIS/yp client support for `dsh.pssp -Y domain'.  Resolving a
dnl netgroup in a foreign NIS domain uses yp_match() from the NIS client
dnl library: present on EL8 and the BSDs, dropped on EL9/10.  When it is absent
dnl the build still succeeds; a -Y to a non-default domain then fails cleanly at
dnl runtime, and the default-domain netgroup path (getnetgrent) is unaffected.
have_yp=no
AC_CHECK_HEADERS([rpcsvc/ypclnt.h],
  [AC_SEARCH_LIBS([yp_match], [nsl], [have_yp=yes])],
  [], [AC_INCLUDES_DEFAULT])
AS_IF([test "x$have_yp" = xyes],
  [AC_DEFINE([HAVE_YP], [1],
     [Define if NIS/yp client support (rpcsvc/ypclnt.h + yp_match) is available.])])

dnl The foreign-domain routing test (tests/netgroup_yp.c) stubs yp_match(),
dnl getdomainname() and the netgroup calls by ELF symbol interposition, so it
dnl needs both glibc and the yp path compiled in.
AM_CONDITIONAL([NETGROUP_YP_TEST],
  [test "x$dsh_cv_glibc" = xyes && test "x$have_yp" = xyes])

AC_EXEEXT
AC_CONFIG_FILES([Makefile dsh/Makefile dshbak/Makefile contrib/Makefile context/Makefile tests/Makefile dsh.spec])
AC_OUTPUT
