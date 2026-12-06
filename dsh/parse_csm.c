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
 * The IBM CSM dsh command-line and environment parser (Cluster Systems
 * Management).  Reference: IBM CSM for Linux Command and Technical Reference,
 * SA22-7933-01, the "dsh Command" (pp. 54-61) -- the authoritative, fullest
 * CSM dsh man page.  CSM is the lineage bridge PSSP -> CSM -> DSM, so most of
 * its grammar is shared with one end or the other; this dialect follows the
 * CSM man page exactly where the three disagree.
 *
 * Like the other dialect parsers it turns argv and the environment into a
 * struct invocation and nothing else; the engine, queue and output code read
 * that struct and never look at argv or getenv.
 *
 * CSM specifics this implements:
 *  - Targets: -n (DSH_LIST), -w (WCOLL working collective), -N node groups,
 *    -a all nodes, noderanges (node[1-4,7]), "-" for stdin host entry.  Source
 *    precedence -n > -w > DSH_LIST > WCOLL; -N groups are additive; -a may not
 *    combine with -n/-w.  (yadsh resolves -N/-a from a flat group-file search
 *    path, the stand-in for the CSM node-group database, which yadsh has no
 *    backend for.)
 *  - Transport: -r remote shell (DSH_REMOTE_CMD, default rsh), -o options
 *    (DSH_REMOTE_OPTS), -l remote user.
 *  - Remote syntax: -S csh|ksh (default ksh); locale is exported by default and
 *    -L suppresses it (as DSM); DSH_PATH sets the remote PATH.
 *  - Execution: -f fanout (DSH_FANOUT, default 64), -t timeout (DSH_TIMEOUT),
 *    -s streaming, -v verify, -c continue, -i not-responding prompt, -m monitor,
 *    -z exit status per node, -q show settings (alone), -h usage.
 *  - Reporting/logging: -R/--reports dir (DSH_REPORTS_DIRECTORY) with
 *    --reportName and --noReporting; -W/--noFileWriting; --log (DSH_LOG) with
 *    --noLogging.  v1 writes per-target output into a unique reports subdirectory
 *    and the run log; the generated summary-report file is deferred.
 *
 * CSM has no -C context modules, no -X env filtering, no device targets
 * (-d/-D/-A/-O), no -e/-E file distribution, and no -Q/-F/-T; those are DSM
 * (or PSSP) only and are absent here by design.
 */

#include "includes.h"
#include "parse.h"
#include "targetlist.h"

#if defined(HAVE_GETOPT_H)
#include <getopt.h>
#endif

#if !defined(RSH_DFLT)
#define RSH_DFLT "/usr/bin/rsh"
#endif

#if !defined(SSH_DFLT)
#define SSH_DFLT "/usr/bin/ssh"
#endif

#if !defined(DSHPATH_DFLT)
#define DSHPATH_DFLT ""
#endif

#if !defined(YADSH_NODEGROUP_PATH_DEFAULT)
/* Compiled-in system default for the node-group search path, used when
 * DSH_NODEGROUP_PATH is unset (after the user's XDG dir).  The build injects
 * the real value via AM_CPPFLAGS (dsh/Makefile.am); this keeps a direct compile
 * sane. */
#define YADSH_NODEGROUP_PATH_DEFAULT "/usr/local/etc/yadsh/DSH"
#endif

#define MAX_FANOUT(x)	((x - 3) / 3)
#define CSM_TIMEOUT	0		/* wait indefinitely unless -t/DSH_TIMEOUT */

/* getopt_long vals for long-only options (> any char value). */
#define OPT_LOG		256
#define OPT_REPORTNAME	257
#define OPT_NOREPORTING	258
#define OPT_NOLOGGING	259

/* strbuf/sb_add, shell_squote, valid_syntax, expand_token, read_group_file,
 * resolve_group/resolve_all_groups, read_list_file and default_group_path are
 * the dialect-neutral target-list helpers, shared via targetlist.[ch]. */

/* Return strdup("base,add"), freeing base: accumulate a repeated -n/-w/-N into
 * one comma list.  Avoids asprintf (not portable without _GNU_SOURCE). */
static char *
join_opt(char *base, const char *add)
{
	size_t	 n = strlen(base) + 1 + strlen(add) + 1;
	char	*m;

	if ((m = (char *)malloc(n)) == NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(m, n, "%s,%s", base, add);
	free(base);
	return m;
}

/*
 * -R/--reports: create a unique per-invocation reports subdirectory under the
 * given directory and return its path (the caller points inv->output_path at it
 * so the per-target <host>.output/.error files land there).  The subdirectory
 * name is <base> (default "dsh", or --reportName) with an integer extension
 * added to make it unique, matching the CSM man page.  The reports directory
 * itself is created if absent.  Exits on failure.
 */
static char *
make_reports_subdir(const char *dir, const char *base)
{
	char	path[4096];
	int	i;

	/* Create the reports directory (one level); ignore EEXIST. */
	if (mkdir(dir, 0777) != 0 && errno != EEXIST)
	{
		print_error("-R %s: cannot create reports directory: %s\n",
		    dir, strerror(errno));
		exit(1);
	}

	for (i = 0; i < 100000; i++)
	{
		int	w;

		if (i == 0)
			w = snprintf(path, sizeof(path), "%s/%s", dir, base);
		else
			w = snprintf(path, sizeof(path), "%s/%s.%d", dir,
			    base, i);
		if (w <= 0 || (size_t)w >= sizeof(path))
		{
			print_error("-R %s: reports path too long\n", dir);
			exit(1);
		}
		if (mkdir(path, 0777) == 0)
		{
			char	*r;

			if ((r = strdup(path)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			return r;
		}
		if (errno != EEXIST)
		{
			print_error("-R %s: cannot create report subdirectory "
			    "%s: %s\n", dir, path, strerror(errno));
			exit(1);
		}
	}
	print_error("-R %s: could not find a unique report subdirectory\n", dir);
	exit(1);
}

static int
show_config(const char *rsh, int fanout, int timeout, const char *syntax,
    const char *ngpath, const char *nodelist, const char *wcoll)
{
	printf("dsh.csm configuration:\n");
	printf("  remote shell (-r/DSH_REMOTE_CMD):  %s\n", rsh);
	printf("  fanout (-f/DSH_FANOUT):            %d\n", fanout);
	if (timeout > 0)
		printf("  timeout (-t/DSH_TIMEOUT):          %d s\n", timeout);
	else
		printf("  timeout (-t/DSH_TIMEOUT):          (wait indefinitely)\n");
	printf("  remote syntax (-S):               %s\n", syntax);
	printf("  node groups (DSH_NODEGROUP_PATH):  %s\n",
	    (ngpath && *ngpath) ? ngpath : "(unset)");
	printf("  node list (DSH_LIST):             %s\n",
	    (nodelist && *nodelist) ? nodelist : "(unset)");
	printf("  working collective (WCOLL):       %s\n",
	    (wcoll && *wcoll) ? wcoll : "(unset)");
	return 0;
}

void
parse_invocation(int argc, char **argv, struct invocation *inv)
{
	int		 ch, i, max_fanout = 0;
	struct strbuf	 targets = { NULL, 0, 0 };
	int		 use_stdin = 0;

	/* Flag presence / values (NULL or -1 => not given on the command line). */
	char		*nflag = NULL;	/* accumulated -n values (comma list) */
	char		*wflag = NULL;	/* accumulated -w values */
	char		*Nflag = NULL;	/* accumulated -N values */
	int		 aflag = 0;	/* -a all groups */
	int		 fflag = -1;	/* -f fanout */
	int		 tflag = -1;	/* -t timeout */
	int		 sflag = 0;	/* -s streaming */
	char		*lflag = NULL;	/* -l user */
	char		*oflag = NULL;	/* -o remote options */
	char		*rflag = NULL;	/* -r remote shell */
	char		*Sflag = NULL;	/* -S csh|ksh */
	int		 qflag = 0;	/* -q show config */
	int		 iflag = 0;	/* -i not-responding prompt */
	int		 Lflag = 0;	/* -L: do not export locale */
	char		*logflag = NULL;	/* --log file */
	int		 noLogging = 0;	/* --noLogging */
	char		*Rflag = NULL;	/* -R/--reports directory */
	char		*reportName = NULL;	/* --reportName base */
	int		 noReporting = 0;	/* --noReporting */
	int		 Wflag = 0;	/* -W/--noFileWriting */
	int		 addr_family = AF_UNSPEC;	/* -4/-6 (T23) */
	const char	*fam_flag = (char *)NULL;	/* "-4"/"-6" for ssh, else NULL */

	/* Resolved settings (env defaults, then flag overrides). */
	char		*rsh, *node_opts, *dsh_path, *syntax;
	char		*ngpath, *ngpath_default = (char *)NULL;
	char		*node_list_env, *wcoll_env, *envp;
	int		 csh;		/* 1 => csh syntax, 0 => sh/ksh syntax */

#if defined(RLIMIT_NOFILE)
	struct rlimit	 rl;
#endif

#if defined(HAVE_GETOPT_LONG)
	static const struct option longopts[] = {
		{ "nodes",         required_argument, NULL, 'n' },
		{ "collective",    required_argument, NULL, 'w' },
		{ "nodegroups",    required_argument, NULL, 'N' },
		{ "all",           no_argument,       NULL, 'a' },
		{ "fanout",        required_argument, NULL, 'f' },
		{ "timeout",       required_argument, NULL, 't' },
		{ "syntax",        required_argument, NULL, 'S' },
		{ "stream",        no_argument,       NULL, 's' },
		{ "verify",        no_argument,       NULL, 'v' },
		{ "version",       no_argument,       NULL, 'V' },
		{ "help",          no_argument,       NULL, 'h' },
		{ "show-config",   no_argument,       NULL, 'q' },
		{ "continue",      no_argument,       NULL, 'c' },
		{ "remote-shell",  required_argument, NULL, 'r' },
		{ "options",       required_argument, NULL, 'o' },
		{ "user",          required_argument, NULL, 'l' },
		{ "monitor",       no_argument,       NULL, 'm' },
		{ "notify",        no_argument,       NULL, 'i' },
		{ "no-locale",     no_argument,       NULL, 'L' },
		{ "reports",       required_argument, NULL, 'R' },
		{ "noFileWriting", no_argument,       NULL, 'W' },
		{ "reportName",    required_argument, NULL, OPT_REPORTNAME },
		{ "noReporting",   no_argument,       NULL, OPT_NOREPORTING },
		{ "log",           required_argument, NULL, OPT_LOG },
		{ "noLogging",     no_argument,       NULL, OPT_NOLOGGING },
		{ "ipv4",          no_argument,       NULL, '4' },
		{ "ipv6",          no_argument,       NULL, '6' },
		{ NULL,            0,                 NULL,  0  }
	};
#endif
	/*
	 * Leading '+': stop at the first non-option so the remote command's own
	 * flags (e.g. `dsh.csm -n h1 ls -l') are not parsed as dsh options.
	 * -w takes a required argument here (CSM allows the host list positionally
	 * too, but getopt optional arguments must be attached; "-w host,host" is
	 * the form users type).  -W/-R/-s/-S/etc. follow the CSM man page.
	 */
	static const char optstring[] =
	    "+acf:hil:mn:N:o:qr:R:sS:t:vVw:WzL46";

	while ((ch =
#if defined(HAVE_GETOPT_LONG)
	    getopt_long(argc, argv, optstring, longopts, NULL)
#else
	    getopt(argc, argv, optstring)
#endif
	    ) != -1)
	{
		switch (ch)
		{
			case 'n':
				nflag = nflag ? join_opt(nflag, optarg)
				    : strdup(optarg);
				break;
			case 'w':
				wflag = wflag ? join_opt(wflag, optarg)
				    : strdup(optarg);
				break;
			case 'N':
				Nflag = Nflag ? join_opt(Nflag, optarg)
				    : strdup(optarg);
				break;
			case 'a':
				aflag = 1;
				break;
			case '4':
				/* -4/-6: force the address family; last wins. */
				addr_family = AF_INET;
				break;
			case '6':
				addr_family = AF_INET6;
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
			case 't':
				if (parse_nonneg_int(optarg, &tflag) != 0)
				{
					print_error("-t %s: expected a "
					    "non-negative integer (timeout in "
					    "seconds)\n", optarg);
					exit(1);
				}
				break;
			case 's':
				sflag = 1;
				break;
			case 'v':
				inv->verify = 1;
				break;
			case 'z':
				inv->show_rc = 1;
				break;
			case 'm':
				inv->monitor = 1;
				break;
			case 'i':
				iflag = 1;
				break;
			case 'L':
				Lflag = 1;
				break;
			case 'c':
				inv->all = 1;
				break;
			case 'l':
				free(lflag);
				lflag = strdup(optarg);
				break;
			case 'o':
				if (oflag == NULL)
					oflag = strdup(optarg);
				else
				{
					size_t	n = strlen(oflag) + 1 +
					    strlen(optarg) + 1;
					char	*j = (char *)malloc(n);

					if (j == NULL)
					{
						perror("malloc");
						exit(1);
					}
					snprintf(j, n, "%s %s", oflag, optarg);
					free(oflag);
					oflag = j;
				}
				break;
			case 'r':
				free(rflag);
				rflag = strdup(optarg);
				break;
			case 'S':
				free(Sflag);
				Sflag = strdup(optarg);
				break;
			case 'R':
				free(Rflag);
				Rflag = strdup(optarg);
				break;
			case 'W':
				Wflag = 1;
				break;
			case OPT_REPORTNAME:
				free(reportName);
				reportName = strdup(optarg);
				break;
			case OPT_NOREPORTING:
				noReporting = 1;
				break;
			case OPT_LOG:
				free(logflag);
				logflag = strdup(optarg);
				break;
			case OPT_NOLOGGING:
				noLogging = 1;
				break;
			case 'q':
				qflag = 1;
				break;
			case 'V':
				printf("dsh.csm (yadsh) %s\n", VERSION);
				exit(0);
			case 'h':
				exit(usage(argv[0]));
			default:
				exit(!usage(argv[0]));
		}
	}

	if (Sflag != NULL && !valid_syntax(Sflag))
	{
		print_error("-S %s: expected csh or ksh\n", Sflag);
		exit(1);
	}

	/* -a cannot combine with -n or -w (CSM man page). */
	if (aflag && (nflag != NULL || wflag != NULL))
	{
		print_error("-a cannot be used with -n or -w\n");
		exit(1);
	}

	inv->notify = iflag;

	if (getenv("DSH_DEBUG") != NULL)
		set_debug(1);
	debug_msg("DSH_DEBUG\n");

	/* -f overrides DSH_FANOUT; an unused (overridden) env value is not
	 * validated.  Flag and env must both be a positive integer. */
	if (fflag >= 0)
		inv->fanout = fflag;
	else if ((envp = getenv("DSH_FANOUT")) != NULL)
	{
		if (parse_nonneg_int(envp, &inv->fanout) != 0 ||
		    inv->fanout < 1)
		{
			print_error("DSH_FANOUT=%s: expected a positive "
			    "integer\n", envp);
			exit(1);
		}
	}
	else
		inv->fanout = 64;

	/* -t overrides DSH_TIMEOUT. */
	if (tflag >= 0)
		inv->timeout = tflag;
	else if ((envp = getenv("DSH_TIMEOUT")) != NULL)
	{
		if (parse_nonneg_int(envp, &inv->timeout) != 0)
		{
			print_error("DSH_TIMEOUT=%s: expected a non-negative "
			    "integer (timeout in seconds)\n", envp);
			exit(1);
		}
	}
	else
		inv->timeout = CSM_TIMEOUT;

	/* --log / DSH_LOG: run log file; --noLogging overrides both. */
	if (!noLogging)
	{
		if (logflag != NULL)
		{
			inv->log_path = logflag;	/* transfer ownership */
			logflag = NULL;
		}
		else if ((envp = getenv("DSH_LOG")) != NULL)
			inv->log_path = strdup(envp);
	}

	/* -S overrides DSH_SYNTAX? CSM has no syntax env: -S only, default ksh. */
	if (Sflag != NULL)
		syntax = Sflag;
	else
		syntax = "ksh";
	csh = (strcmp(syntax, "csh") == 0 || strcmp(syntax, "tcsh") == 0);

	/* Remote shell precedence: -r > DSH_REMOTE_CMD > rsh. */
	rsh = rflag ? rflag : (envp = getenv("DSH_REMOTE_CMD")) ? envp : NULL;
	if (rsh == NULL)
		rsh = (RSH_DFLT[0] != '\0') ? RSH_DFLT : SSH_DFLT;

	/* Targets resolve as [user@]host[:port] (member model); a :port needs an
	 * ssh-style port flag, else a :port target is refused fail-loud. */
	inv->addr_fields = 1;
	inv->rsh_port_opt = (strstr(rsh, "ssh") != (char *)NULL)
	    ? (char *)"-p" : (char *)NULL;

	/*
	 * T23: -4/-6 forces the address family.  The resolver uses it only to
	 * FILTER the target set (dsh hands the transport a name, not a resolved
	 * address); the family is forced on the wire only by telling an ssh-family
	 * remote shell -4/-6.  A non-ssh shell has no such flag and cannot enforce
	 * it, so reject that combination rather than connect over the wrong one.
	 */
	if (addr_family != AF_UNSPEC && strstr(rsh, "ssh") != (char *)NULL)
		fam_flag = (addr_family == AF_INET) ? "-4" : "-6";
	else if (addr_family != AF_UNSPEC)
	{
		print_error("-4/-6 forces the address family, but the remote shell "
		    "'%s' is not ssh and cannot enforce it\n", rsh);
		exit(1);
	}
	inv->addr_family = addr_family;

	node_opts = oflag ? oflag :
	    ((envp = getenv("DSH_REMOTE_OPTS")) ? envp : NULL);
	dsh_path = (envp = getenv("DSH_PATH")) ? envp : DSHPATH_DFLT;
	ngpath = getenv("DSH_NODEGROUP_PATH");
	if (ngpath == NULL)
		ngpath = ngpath_default =
		    default_group_path("DSH", YADSH_NODEGROUP_PATH_DEFAULT);
	node_list_env = getenv("DSH_LIST");
	wcoll_env = getenv("WCOLL");

	inv->collate = sflag ? 0 : 1;	/* -s streaming disables buffering */
	inv->hn_method = "initial_hostname";

	if (qflag)
	{
		show_config(rsh, inv->fanout, inv->timeout, syntax, ngpath,
		    node_list_env, wcoll_env);
		exit(0);
	}

#if defined(RLIMIT_NOFILE)
	if (getrlimit(RLIMIT_NOFILE, &rl) == 0 &&
	    rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 3)
		max_fanout = MAX_FANOUT(rl.rlim_cur);
	if (max_fanout > 0 && inv->fanout > max_fanout)
	{
		print_error("fanout %d exceeds RLIMIT_NOFILE capacity; "
		    "reducing to %d\n", inv->fanout, max_fanout);
		inv->fanout = max_fanout;
	}
#endif

	/*
	 * Assemble the target set with CSM precedence: -n, else -w, else (no
	 * explicit -n/-w/-N/-a) DSH_LIST, else WCOLL.  -N groups are additive;
	 * -a (all groups) is exclusive with -n/-w (checked above).  A "-" as the
	 * -n or -w value means stdin host entry and is the sole source.
	 */
	if (aflag)
		resolve_all_groups(&targets, ngpath);
	else if (nflag != NULL)
	{
		if (strcmp(nflag, "-") == 0)
			use_stdin = 1;
		else
			add_plain_tokens(&targets, nflag, 0);
	}
	else if (wflag != NULL)
	{
		if (strcmp(wflag, "-") == 0)
			use_stdin = 1;
		else
			add_plain_tokens(&targets, wflag, 0);
	}

	if (Nflag != NULL)
	{
		char	*copy, *g, *save;

		if (use_stdin)
		{
			print_error("-N cannot be combined with '-' (stdin host "
			    "entry)\n");
			exit(1);
		}
		if ((copy = strdup(Nflag)) == NULL)
		{
			perror("strdup");
			exit(1);
		}
		for (g = strtok_r(copy, ", \t", &save); g != NULL;
		     g = strtok_r(NULL, ", \t", &save))
			resolve_group(&targets, ngpath, g);
		free(copy);
	}

	/* Fallback to the env list sources only when nothing explicit was named. */
	if (!use_stdin && !aflag && nflag == NULL && wflag == NULL &&
	    Nflag == NULL)
	{
		if (node_list_env != NULL)
			read_list_file(&targets, node_list_env, "DSH_LIST");
		else if (wcoll_env != NULL)
			read_list_file(&targets, wcoll_env, "WCOLL");
	}

	if (!use_stdin && targets.len == 0)
	{
		print_error("no targets specified (use -n, -w, -N, -a, or set "
		    "DSH_LIST/WCOLL)\n");
		exit(1);
	}

	/*
	 * -R/--reports: point the per-target output at a unique reports
	 * subdirectory, unless --noReporting or -W (no file writing).  --reportName
	 * (or DSH_REPORTS_DIRECTORY's default "dsh") names the subdirectory base.
	 */
	{
		char	*reports_dir = NULL;

		if (!noReporting)
		{
			if (Rflag != NULL)
				reports_dir = Rflag;
			else if ((envp = getenv("DSH_REPORTS_DIRECTORY")) != NULL
			    && *envp != '\0')
				reports_dir = envp;
		}
		if (reports_dir != NULL && !Wflag)
		{
			const char	*base = (reportName != NULL
					       && *reportName != '\0')
					      ? reportName : "dsh";

			inv->output_path = make_reports_subdir(reports_dir, base);
		}
	}

	/*
	 * Build the remote command vector: <rsh> [opts] [-l user] HOST [setup] cmd.
	 * CSM bakes -l globally like PSSP (its targets are plain host names), but
	 * the member model (addr_fields) still lets a group-file line carry a
	 * user@host; the engine emits the effective user at the host slot, so -l is
	 * recorded as login_user rather than baked into the template.
	 */
	push_remote_argv(inv, rsh);
	if (fam_flag != (char *)NULL)		/* T23: ssh -4/-6 */
		push_remote_argv(inv, (char *)fam_flag);
	if (node_opts != NULL && *node_opts != '\0')
	{
		char	*copy, *t, *save;

		if ((copy = strdup(node_opts)) == NULL)
		{
			perror("strdup");
			exit(1);
		}
		for (t = strtok_r(copy, " \t", &save); t != NULL;
		     t = strtok_r(NULL, " \t", &save))
			push_remote_argv(inv, t);
		free(copy);
	}
	if (lflag != NULL && (inv->login_user = strdup(lflag)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	push_remote_argv(inv, NULL);		/* host slot: engine fills it */

	/* Unless -L, export the local locale to each target (CSM exports locale
	 * by default; -L suppresses).  Not DSH_* variables: plain getenv. */
	if (!Lflag)
	{
		static const char *const locale_vars[] = {
			"LANG", "LANGUAGE", "LC_ALL", "LC_COLLATE", "LC_CTYPE",
			"LC_MESSAGES", "LC_MONETARY", "LC_NUMERIC", "LC_TIME",
			"LC_PAPER", "LC_NAME", "LC_ADDRESS", "LC_TELEPHONE",
			"LC_MEASUREMENT", "LC_IDENTIFICATION", NULL
		};
		int	lv;

		for (lv = 0; locale_vars[lv] != NULL; lv++)
		{
			const char	*val = getenv(locale_vars[lv]);
			char		*tmp, *qval;
			size_t		 n;

			if (val == NULL)
				continue;
			if (strpbrk(val, "\r\n") != NULL)
				continue;
			qval = shell_squote(val);
			if (csh)
			{
				n = strlen("setenv  ;") + strlen(locale_vars[lv])
				    + strlen(qval) + 1;
				if ((tmp = (char *)malloc(n)) == NULL)
				{
					perror("malloc");
					exit(1);
				}
				snprintf(tmp, n, "setenv %s %s;",
				    locale_vars[lv], qval);
			}
			else
			{
				n = strlen("=; export ;")
				    + 2 * strlen(locale_vars[lv])
				    + strlen(qval) + 1;
				if ((tmp = (char *)malloc(n)) == NULL)
				{
					perror("malloc");
					exit(1);
				}
				snprintf(tmp, n, "%s=%s; export %s;",
				    locale_vars[lv], qval, locale_vars[lv]);
			}
			push_remote_argv(inv, tmp);
			free(tmp);
			free(qval);
		}
	}

	if (dsh_path != NULL && *dsh_path != '\0')
	{
		char	*tmp, *qpath = shell_squote(dsh_path);	/* guard injection */
		size_t	 n;

		if (csh)
		{
			n = strlen("setenv PATH ;") + strlen(qpath) + 1;
			if ((tmp = (char *)malloc(n)) == NULL)
			{
				perror("malloc");
				exit(1);
			}
			snprintf(tmp, n, "setenv PATH %s;", qpath);
		}
		else
		{
			n = strlen("PATH=; export PATH;") + strlen(qpath) + 1;
			if ((tmp = (char *)malloc(n)) == NULL)
			{
				perror("malloc");
				exit(1);
			}
			snprintf(tmp, n, "PATH=%s; export PATH;", qpath);
		}
		push_remote_argv(inv, tmp);
		free(tmp);
		free(qpath);
	}

	argc -= optind;
	argv += optind;

	{
		int	cmd_start = inv->remote_argc;

		for (i = 0; i < argc; i++)
			push_remote_argv(inv, argv[i]);
		inv->remote_cmdv = &inv->remote_argv[cmd_start];
		inv->cmd_argc = inv->remote_argc - cmd_start;
	}

	debug_msg("remote_argv = ");
	for (i = 0; i < inv->remote_argc; i++)
		debug_msg("%s ",
		    (inv->remote_argv[i] ? inv->remote_argv[i] : "(NULL)"));
	debug_msg("\nremote_argc = %d\n", inv->remote_argc);

	/* Hand the assembled target list to the engine's collective loader.  A
	 * "-" source means stdin: leave collective_arg "-" so dsh.c reads hosts
	 * from the terminal. */
	if (use_stdin)
	{
		if ((inv->collective_arg = strdup("-")) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		free(targets.buf);
	}
	else
		inv->collective_arg = targets.buf;

	free(nflag);
	free(wflag);
	free(Nflag);
	free(ngpath_default);	/* NULL unless the default path was built */
	free(lflag);
	free(oflag);
	free(rflag);
	free(Sflag);
	free(Rflag);
	free(reportName);
	free(logflag);		/* NULL once transferred to inv->log_path */
}
