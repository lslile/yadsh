/*
 * Copyright (c) 2004-2026, Larry Lile <lile@users.sourceforge.net>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 */

#ifndef _invocation_h
#define _invocation_h

/*
 * The canonical, dialect-neutral result of parsing a dsh command line.
 *
 * A front-end parser fills this struct and nothing else; the engine, queue
 * and output code read it and never touch argv or the environment.  Today
 * the only parser is parse_pssp.c (the IBM PSSP dsh syntax); a second
 * dialect (e.g. CSM/DSM) becomes a second parser that fills the same struct,
 * leaving the engine unchanged.  That separation is the point of this struct.
 *
 * Ownership: remote_argv and its elements, and collective_arg, are owned by
 * the invocation and released by invocation_free().  remote_cmdv points into
 * remote_argv and is not separately freed.  hn_method points at an
 * environment string or a string literal and is likewise not freed.
 */
struct invocation
{
	/* Behaviour flags the engine acts on. */
	int	 quiet;		/* -q: list the collective, suppress host errors */
	int	 echo;		/* -i: echo the collective and command first */
	int	 verify;	/* -v: ping members before running */
	int	 notify;	/* -i (DSM): interactively prompt instead of
				 * dropping a node that fails -v verification or
				 * killing one that exceeds the -t timeout */
	int	 show_rc;	/* -z: report every target's exit status, including
				 * zero (a non-zero status is always reported) */
	int	 all;		/* -c/--continue: act on every member regardless
				 * of its responding flag, so a node that returns
				 * non-zero is not pruned from later interactive
				 * commands (the documented continue behavior) */
	int	 collate;	/* DSH_COLLATE: buffer each host's output */
	int	 fanout;	/* -f / FANOUT: max concurrent remote children */
	int	 timeout;	/* DSH_TIMEOUT: per-command watchdog seconds */
	char	*hn_method;	/* HN_METHOD: "initial_hostname" or "reliable" */

	/* DSM output/diagnostic controls (dsh.dsm). */
	int	 silent;	/* -Q: suppress each target's stdout/stderr on the
				 * console (-m monitor messages still print) */
	char	*output_path;	/* -F / DSH_OUTPUT: dir to also copy each target's
				 * output into (<dir>/<target>.output|.error) */
	char	*log_path;	/* --log / DSH_LOG: append a run log to this file */
	int	 monitor;	/* -m: print "dsh> ..." start/finish status lines */
	int	 trace;		/* -T: print settings + the remote command per target */

	/* The collective source, as named on the command line. */
	char	*collective_arg;	/* -w value, "-" for stdin, NULL => $WCOLL */

	/* The assembled remote command vector (the dialect's output). */
	char	**remote_argv;	/* argv for the remote shell, NULL-terminated */
	int	  remote_argc;	/* element count (excludes the NULL terminator) */
	char	**remote_cmdv;	/* -> the command words within remote_argv */
	int	  cmd_argc;	/* trailing command-word count; 0 => interactive */

	/*
	 * T5 file distribution (dsh.dsm -e/-E).  When -e (local script) or -E
	 * (environment file) is given, each target first gets one or two local
	 * files copied to a random /tmp name with the resolved copy program,
	 * before the remote command runs.  The engine performs the per-target
	 * copy; everything constant across targets (the copy-command prefix, the
	 * random remote paths, the rewritten command words and the -E source
	 * prefix) is built by the dialect parser.  ncopy == 0 disables the stage.
	 */
	int	  ncopy;		/* number of files to ship per target (0-2) */
	struct {
		char	*local;		/* local file to copy */
		char	*remote;	/* random /tmp path it lands at on each target */
	} copy[2];
	char	**copy_argv;	/* copy-program prefix (prog + flags), NULL-terminated */
	int	  copy_argc;	/* prefix element count (excludes the NULL terminator) */
	char	 *copy_user;	/* -l user, folded into the user@host dest, or NULL */

	/*
	 * T15 per-target transport (DSM context resolution).  When addr_fields
	 * is set, a target token is parsed as [user@]host[:port] and the member
	 * carries any user/port override; the PSSP dialect leaves it 0, so a
	 * target is a bare host exactly as before.  Because a per-target user
	 * must override the global -l and ssh honors the FIRST user it is given
	 * (not the last), the DSM parser does NOT bake "-l user" into the
	 * template; it records the login here and the engine emits the effective
	 * user (member override, else this) once, at the host slot.  The *_opt
	 * strings are the port-flag spelling for the chosen remote shell / copy
	 * program (e.g. "-p" for ssh, "-P" for scp), or NULL when that program
	 * has no port option -- in which case a target that carries a :port is
	 * rejected, fail-loud, rather than silently reaching the default port.
	 */
	int	  addr_fields;	/* parse targets as [user@]host[:port] (DSM) */
	char	 *login_user;	/* DSM global -l, emitted per-member by the engine */
	char	 *rsh_port_opt;	/* remote-shell port flag ("-p"), or NULL */
	char	 *copy_port_opt;/* copy-program port flag ("-P"), or NULL */

	/*
	 * T23 address family selection (-4/-6, all three dialects).  AF_UNSPEC
	 * (the default) obeys the system's own preference: resolution accepts any
	 * family and the transport is given no family flag.  -4 (AF_INET) / -6
	 * (AF_INET6) force the family: resolution requires an address in it and
	 * fails loud otherwise, and, when the transport is ssh-family, the matching
	 * "-4"/"-6" flag is baked into the reach template(s) so ssh/scp enforce it
	 * too.  A transport with no family flag (e.g. rsh/rcp) still gets the
	 * resolver guarantee but cannot be told to force it.
	 */
	int	  addr_family;	/* AF_UNSPEC (default), AF_INET (-4), AF_INET6 (-6) */

	/*
	 * T16 device targets (dsh.dsm -d/-D/-A).  A device is reached by its own
	 * remote shell and the command is a raw CLI line, so device members use a
	 * SEPARATE reach template built from the device remote shell and options
	 * and WITHOUT the node shell setup (no DSH_PATH/locale export, no -e/-E
	 * file distribution).  The engine picks the template per member by its
	 * is_device class.  device_remote_argv is NULL when the run has no device
	 * targets; the PSSP dialect never sets it.  Like remote_argv, it carries
	 * one reserved NULL host slot that the engine fills with the effective
	 * [-l user] [port] host for each device member.
	 */
	char	**device_remote_argv;	/* device reach template, NULL host slot */
	int	  device_remote_argc;	/* element count (excludes NULL terminator) */
	char	 *device_rsh_port_opt;	/* device remote-shell port flag, or NULL */
	char	 *device_collective_arg;/* device target list (parsed as is_device) */
};

/*
 * Append one argument to inv->remote_argv, keeping it NULL-terminated.  A NULL
 * argument advances the count without storing anything, reserving the slot
 * (used for the per-member hostname, which queue_insert fills in).  Shared by
 * every dialect parser; implemented in invocation.c.
 */
void push_remote_argv(struct invocation *inv, char *argument);

/*
 * Append one argument to inv->device_remote_argv (T16), the device reach
 * template, keeping it NULL-terminated.  As with push_remote_argv a NULL
 * argument reserves the host slot the engine fills.  Shared by the dialect
 * parsers; implemented in invocation.c.
 */
void push_device_argv(struct invocation *inv, char *argument);

/*
 * Append one word to inv->copy_argv, the -e/-E copy-command prefix (program
 * plus its flags).  The engine appends the local file and the per-target
 * destination after this prefix.  Shared by the dialect parsers; implemented
 * in invocation.c.
 */
void push_copy_argv(struct invocation *inv, char *word);

/*
 * Parse a non-negative base-10 integer (e.g. a timeout) from an option or
 * environment string.  Returns 0 and stores the value in *out, or -1 on
 * empty, non-numeric, trailing-junk, negative or out-of-range input (leaving
 * *out untouched).  Shared by the dialect parsers; implemented in
 * invocation.c.
 */
int parse_nonneg_int(const char *s, int *out);

/* Free everything a parser allocated into *inv (but not *inv itself). */
void invocation_free(struct invocation *inv);

#endif /* _invocation_h */
