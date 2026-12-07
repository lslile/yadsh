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

/*
 * The IBM PSSP dsh command-line and environment parser.  It turns argv and
 * the environment into a struct invocation and nothing else: the engine,
 * queue and output code read that struct and never look at argv or getenv.
 * Keeping the dialect here is what lets a second syntax be added later as a
 * second parser filling the same struct.
 */

#include "includes.h"
#include "parse.h"
#include "targetlist.h"

#if !defined(RSH_DFLT)
#define RSH_DFLT "/usr/bin/rsh"
#endif /* !defined RSH_DFLT */

#if !defined(SSH_DFLT)
#define SSH_DFLT "/usr/bin/ssh"
#endif /* !defined SSH_DFLT */

#if !defined(DSHPATH_DFLT)
#define DSHPATH_DFLT "/usr/ucb:/bin:/usr/bin:."
#endif /* !defined DSHPATH_DFLT */

#define MAX_FANOUT(x)	((x - 3) / 3)
#define TIMEOUT		180

/* push_remote_argv() and invocation_free() live in invocation.c, shared by
 * every dialect parser (declared in invocation.h). */

void
parse_invocation(int argc, char **argv, struct invocation *inv)
{
	int		 ch,
			 i,
			 max_fanout = 0;
	char		*fanout,
			*dsh_remote_cmd = RSH_DFLT,
			*rcmd_pgm = "rsh",
			*dshpath = (char *)NULL,
			*envp;

	/* Flags that stay local to the parser: they only shape remote_argv. */
	unsigned int	 tflag = 1,	/* -t: 1 = csh syntax, 0 = sh syntax */
			 dflag = 0,	/* -d: remote -f */
			 Dflag = 0;	/* -D: remote -F */
	int		 fflag = -1;	/* -f fanout (>=1 when given, -1 = unset) */
	char		*lflag = (char *)NULL,	/* -l login name */
			*oflag = (char *)NULL,	/* -o remote flags */
			*wflag = (char *)NULL;	/* -w collective spec */
	int		 addr_family = AF_UNSPEC;	/* -4/-6 (T23) */
	const char	*fam_flag = (char *)NULL;	/* "-4"/"-6" for ssh, else NULL */

#if defined(RLIMIT_NOFILE) || defined(RLIMIT_NPROC)
	struct rlimit	 rl;
#endif /* defined(RLIMIT_NOFILE) || defined(RLIMIT_NPROC) */

	if (getenv("DSH_DEBUG") != NULL)
		set_debug(1);
	debug_msg("DSH_DEBUG\n");

	/* Defaults; the environment and options override below. */
	inv->fanout = 64;
	inv->timeout = TIMEOUT;

	/*
	 * Leading '+': stop option parsing at the first non-option argument, so
	 * flags belonging to the remote command (e.g. the -ef in
	 * `dsh ps -ef "|" grep root` from the PSSP man page) are passed through
	 * rather than parsed as dsh options.  Without it, getopt permutes argv
	 * and would reject the remote command's flags.
	 */
	while ((ch = getopt(argc, argv, "+qhVivct:dDl:w:f:o:Y:46")) != -1)
	{
		switch(ch)
		{
			case 'q':
				inv->quiet = 1;
				break;
			case 'h':
				exit(usage(argv[0]));
				break;
			case 'V':
				/* yadsh extension: a uniform version/personality
				 * report across all dialects (IBM PSSP dsh has no
				 * -V).  The leading "dsh.pssp" token lets a wrapper
				 * detect which dialect it is driving. */
				printf("dsh.pssp (yadsh) %s\n", VERSION);
				exit(0);
				break;
			case 'i':
				inv->echo = 1;
				break;
			case 'v':
				inv->verify = 1;
				break;
			case 'c':
				inv->all = 1;
				break;
			case '4':
				/* -4/-6: force the address family; last wins. */
				addr_family = AF_INET;
				break;
			case '6':
				addr_family = AF_INET6;
				break;
			case 't':
				if (!strcmp(optarg, "sh") || !strcmp(optarg, "ksh"))
					tflag = 0;
				else if (!strcmp(optarg, "csh") || !strcmp(optarg, "tcsh"))
					tflag = 1;
				else
				{
					print_error("-t %s: expected csh, tcsh, "
					    "sh or ksh\n", optarg);
					exit(1);
				}
				break;
			case 'd':
				dflag = 1;
				if (Dflag)
				{
					print_error("-D and -d cannot be used at the same time.\n");
					exit(1);
				}
				break;
			case 'D':
				Dflag = 1;
				if (dflag)
				{
					print_error("-D and -d cannot be used at the same time.\n");
					exit(1);
				}
				break;
			case 'l':
				lflag = strdup(optarg);
				break;
			case 'w':
				wflag = strdup(optarg);
				break;
			case 'f':
				if (parse_nonneg_int(optarg, &fflag) != 0 ||
				    fflag < 1)
				{
					print_error("-f %s: expected a positive "
					    "integer (fanout)\n", optarg);
					exit(1);
				}
				break;
			case 'o':
				/* Accumulate repeated -o; split after parsing. */
				if (oflag == (char *)NULL)
					oflag = strdup(optarg);
				else
				{
					size_t	n = strlen(oflag) + 1 +
					    strlen(optarg) + 1;
					char	*j = (char *)malloc(n);

					if (j == (char *)NULL)
					{
						perror("malloc");
						exit(1);
					}
					snprintf(j, n, "%s %s", oflag, optarg);
					free(oflag);
					oflag = j;
				}
				break;
			case 'Y':
				/*
				 * One non-empty foreign NIS domain: reject a
				 * repeat, and reject -Y '' (an empty domain
				 * would silently fall back to the default).
				 */
				if (__ypdomain != (char *)NULL)
				{
					print_error("only one -Y NIS domain "
					    "may be given\n");
					exit(1);
				}
				if (*optarg == '\0')
				{
					print_error("-Y requires a non-empty "
					    "NIS domain\n");
					exit(1);
				}
				if ((__ypdomain = strdup(optarg)) ==
				    (char *)NULL)
				{
					perror("strdup");
					exit(1);
				}
				break;
			default:
				exit(!usage(argv[0]));
				break;
		}
	}

	/*
	 * Resolve and validate the environment AFTER the option loop, so -V and -h
	 * (handled by getopt above) short-circuit before a malformed RCMD_PGM,
	 * HN_METHOD or DSH_TIMEOUT can exit -- a wrapper can thus detect the dialect
	 * with `dsh -V' regardless of the caller's DSH_* settings, and getopt (not a
	 * hand-rolled scan) reports any option/value error in argv order.  This
	 * matches the DSM and CSM parsers, which also validate after their loop.
	 * The remote shell is pushed here as remote_argv[0], before the options,
	 * host slot and command appended below.
	 */
	rcmd_pgm = (envp = getenv("RCMD_PGM")) ? envp : "rsh";
	if (!strcmp(rcmd_pgm, "rsh"))
		dsh_remote_cmd = (envp = getenv("DSH_REMOTE_CMD")) ? envp : RSH_DFLT;
	else if (!strcmp(rcmd_pgm, "secrshell"))
		dsh_remote_cmd = (envp = getenv("DSH_REMOTE_CMD")) ? envp : SSH_DFLT;
	else
	{
		print_error("unknown RCMD_PGM %s\n", rcmd_pgm);
		exit(1);
	}
	debug_msg("DSH_REMOTE_CMD = %s\n", dsh_remote_cmd);
	debug_msg("RCMD_PGM = %s\n", rcmd_pgm);

	/*
	 * T23: -4/-6 forces the address family.  The resolver (resolv_host) uses
	 * it only to FILTER the target set -- dsh hands the transport a name, not
	 * a resolved address, and the transport resolves again itself.  The family
	 * is forced on the wire only by telling an ssh-family remote shell -4/-6;
	 * a non-ssh shell (rsh) has no such flag and cannot enforce it, so reject
	 * that combination rather than connect over the wrong one.  PSSP does not
	 * parse [user@]host[:port] (addr_fields stays 0), so a bare IPv6 literal
	 * works but the bracket/port forms are DSM/CSM only.
	 */
	if (addr_family != AF_UNSPEC && prog_is_ssh(dsh_remote_cmd))
		fam_flag = (addr_family == AF_INET) ? "-4" : "-6";
	else if (addr_family != AF_UNSPEC)
	{
		print_error("-4/-6 forces the address family, but the remote shell "
		    "'%s' is not ssh and cannot enforce it\n", dsh_remote_cmd);
		exit(1);
	}
	inv->addr_family = addr_family;

	push_remote_argv(inv, dsh_remote_cmd);
	if (fam_flag != (char *)NULL)		/* T23: ssh -4/-6 */
		push_remote_argv(inv, (char *)fam_flag);

	inv->hn_method = (envp = getenv("HN_METHOD")) ? envp : "initial_hostname";
	if (strcmp(inv->hn_method, "initial_hostname") &&
	    strcmp(inv->hn_method, "reliable"))
	{
		print_error("unknown HN_METHOD %s\n", inv->hn_method);
		exit(1);
	}
	debug_msg("HN_METHOD = %s\n", inv->hn_method);

	dshpath = (envp = getenv("DSHPATH")) ? envp : DSHPATH_DFLT;
	debug_msg("DSHPATH = %s\n", dshpath);

	if ((envp = getenv("DSH_TIMEOUT")) != NULL)
	{
		if (parse_nonneg_int(envp, &inv->timeout) != 0)
		{
			print_error("DSH_TIMEOUT=%s: expected a non-negative "
			    "integer (timeout in seconds)\n", envp);
			exit(1);
		}
	}
	debug_msg("DSH_TIMEOUT = %d\n", inv->timeout);

	if (getenv("DSH_COLLATE") != NULL)
	{
		inv->collate = 1;
		debug_msg("DSH_COLLATE\n");
	}

#if defined(RLIMIT_NOFILE)
	if (getrlimit(RLIMIT_NOFILE, &rl) == -1)
	{
		perror("getrlimit");
	} else {
		debug_msg("RLIMIT_NOFILE = %llu (%llu)\n",
		    (unsigned long long)rl.rlim_cur,
		    (unsigned long long)rl.rlim_max);
		debug_msg("maximum fanout: %llu\n",
		    (unsigned long long)MAX_FANOUT(rl.rlim_cur));
		if (rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 3)
			max_fanout = MAX_FANOUT(rl.rlim_cur);
	}
#endif /* defined(RLIMIT_NOFILE) */

#if defined(RLIMIT_NPROC)
	if (getrlimit(RLIMIT_NPROC, &rl) == -1)
	{
		perror("getrlimit");
	} else {
		debug_msg("RLIMIT_NPROC = %llu (%llu)\n",
		    (unsigned long long)rl.rlim_cur,
		    (unsigned long long)rl.rlim_max);
		/* XXX Reduce fanout if necessary */
	}
#endif /* defined(RLIMIT_NPROC) */

	/* -f overrides FANOUT; an unused (overridden) env value is not validated.
	 * Flag and env must both be a positive integer.  Default (64) stands when
	 * neither is given. */
	if (fflag >= 0)
		inv->fanout = fflag;
	else if ((fanout = getenv("FANOUT")) != NULL)
	{
		int	fv;
		if (parse_nonneg_int(fanout, &fv) != 0 || fv < 1)
		{
			print_error("FANOUT=%s: expected a positive integer\n",
			    fanout);
			exit(1);
		}
		inv->fanout = fv;
	}

	/* Cap fanout to what RLIMIT_NOFILE can support (3 pipe fds per child). */
	if (max_fanout > 0 && inv->fanout > max_fanout)
	{
		print_error("fanout %d exceeds RLIMIT_NOFILE capacity; reducing to %d\n",
		    inv->fanout, max_fanout);
		inv->fanout = max_fanout;
	}

	argc -= optind;
	argv += optind;

	/* -o: split the accumulated value on whitespace so each flag/parameter
	 * reaches the remote shell as its own argument (dsh's long-standing
	 * behavior; `-o '-o LogLevel=ERROR'` and `-o -o -o LogLevel=ERROR` are
	 * equivalent).  A value with an embedded space in one token is not
	 * supported, as ever.  Pushed before -l and the host slot. */
	if (oflag != (char *)NULL)
	{
		char	*copy, *t, *save;

		if ((copy = strdup(oflag)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		for (t = strtok_r(copy, " \t", &save); t != (char *)NULL;
		     t = strtok_r(NULL, " \t", &save))
			push_remote_argv(inv, t);
		free(copy);
	}

	if (lflag)
	{
		push_remote_argv(inv, "-l");
		push_remote_argv(inv, lflag);
	}
	if (dflag)
		push_remote_argv(inv, "-f");
	if (Dflag)
		push_remote_argv(inv, "-F");

	/* XXX First NULL argument becomes hostname */
	push_remote_argv(inv, NULL);

	if (strlen(dshpath))
	{
		char *tmp, *qpath = shell_squote(dshpath);	/* guard injection */
		if (tflag)
		{
			tmp = (char *)malloc(sizeof(char) *
				(strlen(qpath) + strlen("setenv PATH ;") + 1) );
			sprintf(tmp, "setenv PATH %s;", qpath);
		} else {
			tmp = (char *)malloc(sizeof(char) *
				(strlen(qpath) + strlen("PATH=; export PATH;") + 1) );
			sprintf(tmp, "PATH=%s; export PATH;", qpath);
		}
		push_remote_argv(inv, tmp);
		free(tmp);
		free(qpath);
	}

	if (argc)
		for (i = 0; i < argc; i++)
			push_remote_argv(inv, argv[i]);
	inv->remote_cmdv = &inv->remote_argv[inv->remote_argc - argc];
	inv->cmd_argc = argc;

	debug_msg("remote_argv = ");
	for (i = 0; i < inv->remote_argc; i++)
		debug_msg("%s ", (inv->remote_argv[i] ? inv->remote_argv[i] : "(NULL)"));

	debug_msg("\nremote_argc = %d\n", inv->remote_argc);

	/* The collective source is resolved by the caller against $WCOLL. */
	inv->collective_arg = wflag;

	/*
	 * lflag/oflag were copied into remote_argv by push_remote_argv (which
	 * strdups), so the parser's own copies are no longer needed.  The -Y
	 * domain lives in __ypdomain (defined in resolv.c) for the resolver.
	 */
	if (lflag)
		free(lflag);
	if (oflag)
		free(oflag);
}
