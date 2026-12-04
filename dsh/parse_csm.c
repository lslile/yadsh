/*
 * Copyright (c) 2004-2024, Larry Lile <lile@users.sourceforge.net>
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

#include <dirent.h>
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
#define NODERANGE_CAP	100000		/* guard against runaway [1-N] blowups */

/* getopt_long vals for long-only options (> any char value). */
#define OPT_LOG		256
#define OPT_REPORTNAME	257
#define OPT_NOREPORTING	258
#define OPT_NOLOGGING	259

/*
 * The remote shell syntaxes dsh knows how to export DSH_PATH / locale for.
 * Only the export-vs-setenv distinction matters: the csh family uses `setenv',
 * the Bourne family (sh, ksh) uses `export'.  CSM accepts csh|ksh (the man
 * page's two choices); yadsh also accepts tcsh/sh as the obvious members of
 * each family.
 */
static int
valid_syntax(const char *s)
{
	return strcmp(s, "csh") == 0 || strcmp(s, "tcsh") == 0 ||
	    strcmp(s, "ksh") == 0 || strcmp(s, "sh") == 0;
}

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
 * A growable comma-separated string of target names.  sb_add() appends one
 * name, inserting the separating comma as needed.
 */
struct strbuf
{
	char	*buf;
	size_t	 len;	/* strlen(buf) */
	size_t	 cap;
};

static void
sb_add(struct strbuf *sb, const char *name)
{
	size_t	 add = strlen(name);
	size_t	 need = sb->len + add + 2;	/* comma + NUL */

	if (need > sb->cap)
	{
		size_t	 ncap = sb->cap ? sb->cap : 64;
		char	*nb;

		while (ncap < need)
			ncap *= 2;
		if ((nb = (char *)realloc(sb->buf, ncap)) == NULL)
		{
			perror("Unable to allocate target list - realloc");
			exit(1);
		}
		sb->buf = nb;
		sb->cap = ncap;
	}
	if (sb->len > 0)
		sb->buf[sb->len++] = ',';
	memcpy(sb->buf + sb->len, name, add);
	sb->len += add;
	sb->buf[sb->len] = '\0';
}

/*
 * Single-quote a string for safe interpolation into a Bourne/csh setup word,
 * so a locale (or any) value cannot inject shell code into the remote command.
 * Each embedded ' becomes '\'' (close quote, escaped quote, reopen).  Returns a
 * malloc'd string including the surrounding quotes; the caller frees it.
 */
static char *
shell_squote(const char *s)
{
	size_t	 n = strlen(s) * 4 + 3;		/* each ' -> 4 chars, + '' + NUL */
	char	*q, *p;
	const char *c;

	if ((q = (char *)malloc(n)) == NULL)
	{
		perror("malloc");
		exit(1);
	}
	p = q;
	*p++ = '\'';
	for (c = s; *c != '\0'; c++)
	{
		if (*c == '\'')
		{
			*p++ = '\'';
			*p++ = '\\';
			*p++ = '\'';
			*p++ = '\'';
		}
		else
			*p++ = *c;
	}
	*p++ = '\'';
	*p = '\0';
	return q;
}

/*
 * Expand one target token that may contain a single bracketed range/list,
 * e.g. "node[1-4,7]" -> node1 node2 node3 node4 node7, preserving the zero-pad
 * width of the low bound.  A token with no '[' is added verbatim.  Only one
 * bracket pair per token is handled.
 */
static void
expand_token(struct strbuf *sb, const char *token)
{
	const char	*lb = strchr(token, '[');
	const char	*rb = lb ? strchr(lb, ']') : NULL;
	size_t		 prelen;
	const char	*suffix;
	char		*spec, *item, *save;
	char		 name[1024];

	if (lb == NULL || rb == NULL || rb < lb)
	{
		sb_add(sb, token);		/* no range: literal */
		return;
	}

	prelen = (size_t)(lb - token);
	suffix = rb + 1;
	if (prelen >= sizeof(name))
	{
		sb_add(sb, token);		/* too long to expand: literal */
		return;
	}

	{
		size_t	 blen = (size_t)(rb - lb - 1);
		if ((spec = (char *)malloc(blen + 1)) == NULL)
		{
			perror("malloc");
			exit(1);
		}
		memcpy(spec, lb + 1, blen);
		spec[blen] = '\0';
	}

	for (item = strtok_r(spec, ",", &save); item != NULL;
	     item = strtok_r(NULL, ",", &save))
	{
		char	*dash = strchr(item, '-');
		long	 lo, hi, span, k;
		int	 width;
		char	*end;

		if (dash == NULL)
		{
			if (prelen + strlen(item) + strlen(suffix) < sizeof(name))
			{
				snprintf(name, sizeof(name), "%.*s%s%s",
				    (int)prelen, token, item, suffix);
				sb_add(sb, name);
			}
			continue;
		}

		*dash = '\0';
		errno = 0;
		lo = strtol(item, &end, 10);
		if (*item == '\0' || *end != '\0' || errno != 0 || lo < 0)
			continue;		/* malformed/overflowing low bound: skip */
		errno = 0;
		hi = strtol(dash + 1, &end, 10);
		if (*(dash + 1) == '\0' || *end != '\0' || errno != 0 || hi < lo)
			continue;		/* malformed/empty/reversed/overflow: skip */
		/* hi >= lo >= 0, so hi - lo cannot overflow a long; check the span
		 * before adding 1, and iterate by count so the index never has to
		 * increment past hi (which would overflow at LONG_MAX). */
		if (hi - lo >= NODERANGE_CAP)
		{
			print_error("noderange %s expands past %d entries\n",
			    token, NODERANGE_CAP);
			exit(1);
		}
		width = (int)strlen(item);	/* zero-pad to low-bound width */
		span = hi - lo + 1;
		for (k = 0; k < span; k++)
		{
			snprintf(name, sizeof(name), "%.*s%0*ld%s",
			    (int)prelen, token, width, lo + k, suffix);
			sb_add(sb, name);
		}
	}
	free(spec);
}

/*
 * Split a string into target tokens on comma/space/newline separators, but
 * treat a bracketed [...] span as part of its surrounding token so a range like
 * node[1-4,7] survives the comma inside the brackets.  Each token is expanded
 * as a literal target (noderange aware).  When stop_at_comment is set, a token
 * beginning with '#' ends the string (group-file comments).  CSM has no context
 * grammar, so a colon is an ordinary character here (unlike the DSM parser).
 */
static void
add_tokens(struct strbuf *sb, const char *str, int stop_at_comment)
{
	const char	*p = str;
	char		 tok[1024];

	while (*p != '\0')
	{
		size_t	 len = 0;
		int	 depth = 0;

		while (*p == ',' || *p == ' ' || *p == '\t' ||
		    *p == '\r' || *p == '\n')
			p++;
		if (*p == '\0')
			break;
		while (*p != '\0' && (depth > 0 ||
		    (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
		     *p != ',')))
		{
			if (*p == '[')
				depth++;
			else if (*p == ']' && depth > 0)
				depth--;
			if (len < sizeof(tok) - 1)
				tok[len++] = *p;
			p++;
		}
		tok[len] = '\0';
		if (stop_at_comment && tok[0] == '#')
			break;
		if (len == 0)
			continue;
		expand_token(sb, tok);
	}
}

/*
 * Read a node-group / collective file, adding each whitespace-separated name.
 * Blank lines and lines beginning with '#' are ignored.  Returns 0 on success,
 * -1 if the file could not be opened, is not a regular file, or could not be
 * read in full.  On failure errno is left meaningful; any targets added from a
 * file that then failed mid-read are rolled back, so a partial group never
 * lingers and never shadows a complete copy later on the search path.
 */
static int
read_group_file(struct strbuf *sb, const char *path)
{
	FILE		*fp;
	char		 line[4096];
	struct stat	 st;
	size_t		 saved_len = sb->len;
	int		 fd, fs, saved;

	/* Open non-blocking and check the type BEFORE reading: fopen() blocks
	 * forever on a FIFO and opens a directory happily on Linux.  A
	 * non-regular entry named like a group must count as "not found" so -N/-a
	 * reach a real group file later on the path -- without hanging. */
	if ((fd = open(path, O_RDONLY | O_NONBLOCK)) < 0)
		return -1;
	fs = fstat(fd, &st);
	if (fs != 0 || !S_ISREG(st.st_mode))
	{
		saved = (fs != 0) ? errno : EISDIR;
		close(fd);
		errno = saved;
		return -1;
	}
	if ((fp = fdopen(fd, "r")) == (FILE *)NULL)
	{
		saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}
	while (fgets(line, sizeof(line), fp) != NULL)
		add_tokens(sb, line, 1);	/* '#' ends the line */
	if (ferror(fp))
	{
		saved = errno;
		fclose(fp);
		sb->len = saved_len;
		if (sb->buf != (char *)NULL)
			sb->buf[saved_len] = '\0';
		errno = saved;
		return -1;
	}
	fclose(fp);
	return 0;
}

/*
 * Build the default node-group search path, used when DSH_NODEGROUP_PATH is
 * unset.  The user's XDG config dir comes first (so a user's groups shadow the
 * system's), then the compiled-in system default.  XDG_CONFIG_HOME and HOME are
 * not DSH_* variables and are read with plain getenv().  Returns a malloc'd
 * string the caller frees; exits on OOM.
 */
static char *
default_nodegroup_path(void)
{
	const char	*xdg = getenv("XDG_CONFIG_HOME");
	const char	*home = getenv("HOME");
	char		*user = (char *)NULL;
	char		*path;
	size_t		 n;

	if (xdg != (const char *)NULL && xdg[0] == '/')
	{
		n = strlen(xdg) + sizeof("/yadsh/DSH");
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/yadsh/DSH", xdg);
	}
	else if (home != (const char *)NULL && home[0] == '/')
	{
		n = strlen(home) + sizeof("/.config/yadsh/DSH");
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/.config/yadsh/DSH", home);
	}

	if (user == (char *)NULL)
	{
		if ((path = strdup(YADSH_NODEGROUP_PATH_DEFAULT)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		return path;
	}

	n = strlen(user) + 1 + sizeof(YADSH_NODEGROUP_PATH_DEFAULT);
	if ((path = (char *)malloc(n)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(path, n, "%s:%s", user, YADSH_NODEGROUP_PATH_DEFAULT);
	free(user);
	return path;
}

/* Resolve one named group by searching each directory in the group path. */
static void
resolve_group(struct strbuf *sb, const char *ngpath, const char *group)
{
	char	*copy, *dir, *save;
	char	 path[4096];
	int	 found = 0;

	if (ngpath == NULL || *ngpath == '\0')
	{
		print_error("-N %s: no node-group search path is set\n", group);
		exit(1);
	}
	if ((copy = strdup(ngpath)) == NULL)
	{
		perror("strdup");
		exit(1);
	}
	for (dir = strtok_r(copy, ":", &save); dir != NULL && !found;
	     dir = strtok_r(NULL, ":", &save))
	{
		snprintf(path, sizeof(path), "%s/%s", dir, group);
		if (read_group_file(sb, path) == 0)
			found = 1;
	}
	free(copy);
	if (!found)
	{
		print_error("node group '%s' not found in the node-group "
		    "search path\n", group);
		exit(1);
	}
}

/* -a: union of every node in every group file under the group path. */
static void
resolve_all_groups(struct strbuf *sb, const char *ngpath)
{
	char	 *copy, *dir, *save;
	char	**seen = (char **)NULL;	/* group names already taken */
	size_t	  nseen = 0, i;

	if (ngpath == NULL || *ngpath == '\0')
	{
		print_error("-a: no node-group search path is set\n");
		exit(1);
	}
	if ((copy = strdup(ngpath)) == NULL)
	{
		perror("strdup");
		exit(1);
	}
	for (dir = strtok_r(copy, ":", &save); dir != NULL;
	     dir = strtok_r(NULL, ":", &save))
	{
		DIR		*d;
		struct dirent	*ent;
		char		 path[4096];

		if ((d = opendir(dir)) == NULL)
			continue;
		while ((ent = readdir(d)) != NULL)
		{
			struct stat	 st;
			char		**tmp;
			int		 dup = 0;

			if (ent->d_name[0] == '.')
				continue;
			/* First directory with a given group name wins, so a
			 * user group shadows a system group of the same name --
			 * the precedence -N uses. */
			for (i = 0; i < nseen; i++)
				if (strcmp(seen[i], ent->d_name) == 0)
				{
					dup = 1;
					break;
				}
			if (dup)
				continue;
			snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
			if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
				continue;
			if (read_group_file(sb, path) != 0)
				continue;	/* unreadable: not taken */
			if ((tmp = (char **)realloc(seen,
			    sizeof(char *) * (nseen + 1))) == (char **)NULL)
			{
				perror("realloc");
				exit(1);
			}
			seen = tmp;
			if ((seen[nseen] = strdup(ent->d_name)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			nseen++;
		}
		closedir(d);
	}
	for (i = 0; i < nseen; i++)
		free(seen[i]);
	free(seen);
	free(copy);
}

/* Read a node-list / working-collective file (DSH_LIST, WCOLL) into the set. */
static void
read_list_file(struct strbuf *sb, const char *path, const char *what)
{
	if (read_group_file(sb, path) != 0)
	{
		print_error("cannot open %s file %s: %s\n", what, path,
		    strerror(errno));
		exit(1);
	}
}

/*
 * -R/--reports: create a unique per-invocation subdirectory under the reports
 * directory and return its path (the caller points inv->output_path at it so
 * the per-target <host>.output/.error files land there).  The subdirectory name
 * is <base> (default "dsh", or --reportName) with an integer extension added to
 * make it unique, matching the CSM man page.  The reports directory itself is
 * created if absent.  Exits on failure.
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
	    "+acf:hil:mn:N:o:qr:R:sS:t:vVw:WzL";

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

	node_opts = oflag ? oflag :
	    ((envp = getenv("DSH_REMOTE_OPTS")) ? envp : NULL);
	dsh_path = (envp = getenv("DSH_PATH")) ? envp : DSHPATH_DFLT;
	ngpath = getenv("DSH_NODEGROUP_PATH");
	if (ngpath == NULL)
		ngpath = ngpath_default = default_nodegroup_path();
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
			add_tokens(&targets, nflag, 0);
	}
	else if (wflag != NULL)
	{
		if (strcmp(wflag, "-") == 0)
			use_stdin = 1;
		else
			add_tokens(&targets, wflag, 0);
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
