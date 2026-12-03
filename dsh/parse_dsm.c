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
 * The IBM DSM dsh command-line and environment parser (AIX Distributed
 * Systems Management).  Reference: the IBM dsh man page,
 * https://www.ibm.com/docs/en/aix/7.3.0?topic=d-dsh-command
 *
 * Like parse_pssp.c, it turns argv and the environment into a struct
 * invocation and nothing else; the engine, queue and output code read that
 * struct and never look at argv or getenv.  The DSM grammar differs from PSSP
 * (node list is -n not -w, timeout is -t, remote syntax is -S, transport is
 * -r/DSH_NODE_RSH), which is exactly why each dialect is its own binary.
 *
 * This implements the DSM grammar: target selection (-n, -N, -a, noderange,
 * DSH_NODE_LIST), transport (-r, -o, -l), remote syntax (-S), fanout (-f),
 * timeout (-t), streaming (-s), verify (-v), continue (-c), exit status (-z),
 * silent (-Q), per-target output files (-F), run log (--log), monitor (-m),
 * trace (-T), locale export off (-L), -q (show config), -V, -h, and -X (ignore
 * DSH_* env vars).  -C is accepted but deferred to T15 (context modules);
 * remote-copy (-e/-E) is T5.  The deferred flags error rather than be ignored.
 * -i (interactive notify) prompts on a non-responding (-v) or timed-out (-t)
 * target; it requires one of those.
 */

#include "includes.h"
#include "parse.h"
#include "context.h"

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
/* Compiled-in system default for the built-in DSH context's node-group search
 * path, used when DSH_NODEGROUP_PATH is unset (after the user's XDG dir).  The
 * build injects the real value via AM_CPPFLAGS (dsh/Makefile.am); this fallback
 * keeps a direct compile sane. */
#define YADSH_NODEGROUP_PATH_DEFAULT "/usr/local/etc/yadsh/DSH"
#endif

#define MAX_FANOUT(x)	((x - 3) / 3)
#define DSM_TIMEOUT	0		/* DSM default: wait indefinitely */

/* getopt_long vals for long-only options (> any char value). */
#define OPT_LOG		256
#define OPT_DEVICE_RSH	257		/* --device-rsh, no short form (T16) */
#define NODERANGE_CAP	100000		/* guard against runaway [1-N] blowups */

/*
 * -X env-var filtering.  With -X, DSH_* environment variables are ignored
 * unless named in the optional comma-separated keep list.  Everything the
 * parser reads from the environment goes through env_get() so one check
 * enforces this.
 */
static int	 ignore_env = 0;
static char	*env_keep = NULL;	/* comma list of names to NOT ignore */

static int
env_kept(const char *name)
{
	size_t	 nlen;
	char	*p;

	if (!ignore_env)
		return 1;
	if (env_keep == NULL)
		return 0;		/* bare -X: ignore all */

	nlen = strlen(name);
	for (p = env_keep; *p != '\0'; )
	{
		char	*comma = strchr(p, ',');
		size_t	 seg = comma ? (size_t)(comma - p) : strlen(p);

		if (seg == nlen && strncmp(p, name, nlen) == 0)
			return 1;
		if (comma == NULL)
			break;
		p = comma + 1;
	}
	return 0;
}

static char *
env_get(const char *name)
{
	if (!env_kept(name))
		return NULL;
	return getenv(name);
}

/*
 * The remote shell syntaxes dsh knows how to export DSH_PATH for.  Only the
 * export-vs-setenv distinction matters: the csh family (csh, tcsh) uses
 * `setenv', while the Bourne family (sh, ksh) uses `export'.  We accept
 * exactly these four and reject anything else rather than assume an unknown
 * shell (zsh, say) is Bourne-style.
 */
static int
valid_syntax(const char *s)
{
	return strcmp(s, "csh") == 0 || strcmp(s, "tcsh") == 0 ||
	    strcmp(s, "ksh") == 0 || strcmp(s, "sh") == 0;
}

/* Return strdup("base,add"), freeing base.  Avoids asprintf (not portable
 * without _GNU_SOURCE on glibc). */
static char *
join_comma(char *base, const char *add)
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

/* Return strdup("a b"): two words joined by a single space.  Used to pass the
 * remote shell plus its node options to rsync as one -e argument. */
static char *
join_space(const char *a, const char *b)
{
	size_t	 n = strlen(a) + 1 + strlen(b) + 1;
	char	*m;

	if ((m = (char *)malloc(n)) == NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(m, n, "%s %s", a, b);
	return m;
}

/*
 * Normalize a local source path for a copy program (scp/rcp/rsync): a relative
 * path is prefixed with "./" so a leading '-' is not taken as an option and a
 * ':' is not taken as a remote host:path separator (the "./" puts a slash
 * before any colon, which scp/rsync read as a local path).  An absolute path is
 * already safe on both counts.  Returns a malloc'd string; exits on OOM.
 */
static char *
local_src_path(const char *path)
{
	char	*p;
	size_t	 n;

	if (path[0] == '/')
	{
		if ((p = strdup(path)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		return p;
	}
	n = strlen(path) + 3;			/* "./" + path + NUL */
	if ((p = (char *)malloc(n)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(p, n, "./%s", path);
	return p;
}

/*
 * Look up a program on the running user's PATH, the way execvp() will at copy
 * time.  A name containing '/' is taken as a path and returned verbatim if it
 * is executable; a bare name is searched through each PATH element (an empty
 * element meaning the current directory, as the shell does).  Returns a
 * malloc'd string the caller frees, or NULL if nothing executable was found.
 * This runs in dsh's own process, so getenv("PATH") is the user's PATH -- the
 * same environment execvp() resolves against -- and both an absolute
 * DSH_NODE_RCP (e.g. /usr/bin/scp) and a bare one (scp) resolve consistently.
 */
static char *
find_on_path(const char *name)
{
	const char	*path, *seg, *colon;
	char		*found = (char *)NULL;

	if (strchr(name, '/') != (char *)NULL)
		return (access(name, X_OK) == 0) ? strdup(name) : (char *)NULL;

	if ((path = getenv("PATH")) == (const char *)NULL)
		path = "/usr/bin:/bin";		/* unset only: a sane default */

	/* Walk PATH preserving empty elements -- an empty element means the current
	 * directory, which is what execvp() will search at copy time, so a bare
	 * name resolves here the same way it will there (strtok_r would drop them). */
	for (seg = path; ; seg = colon + 1)
	{
		char	cand[4096];
		size_t	seglen;
		int	w;

		colon = strchr(seg, ':');
		seglen = colon ? (size_t)(colon - seg) : strlen(seg);

		if (seglen == 0)
			w = snprintf(cand, sizeof(cand), "./%s", name);
		else
			w = snprintf(cand, sizeof(cand), "%.*s/%s",
			    (int)seglen, seg, name);

		if (w > 0 && (size_t)w < sizeof(cand))
		{
			struct stat	st;

			/* A regular, executable file -- not a directory named like the
			 * program (which has the search bit and would pass X_OK, then
			 * fail at exec and never fall through to the real one). */
			if (stat(cand, &st) == 0 && S_ISREG(st.st_mode)
			    && access(cand, X_OK) == 0)
			{
				found = strdup(cand);
				break;
			}
		}
		if (colon == (const char *)NULL)
			break;
	}
	return found;
}

/*
 * Build an unpredictable /tmp path for a shipped -e/-E file, one per call.  The
 * random part is 8 bytes from the kernel CSPRNG, hex-encoded.  These names
 * become files we chmod +x and exec on each target, so they must be
 * unpredictable: we read /dev/urandom in full (retrying short/interrupted
 * reads) and FAIL CLOSED if it cannot be read, rather than fall back to a
 * guessable time+pid name an attacker could pre-create as a symlink in a shared
 * /tmp -- which would also hand -e and -E the same name within one second and
 * let one overwrite the other.  Exits on failure (matching this file's other
 * allocation sites); never returns NULL.
 *
 * The name is "/tmp/yadsh.<pid>.<hex>": a distinctive, greppable prefix so the
 * files left behind on each target (dsh does not remove them, as IBM dsh does
 * not) are plainly this tool's and not confused with any other /tmp file; the
 * pid ties a file back to the invocation that shipped it.
 */
static char *
mk_remote_tmp(void)
{
	unsigned char	 r[8];
	char		 hex[17], buf[64];
	char		*p;
	int		 i, fd;
	size_t		 off = 0;

	if ((fd = open("/dev/urandom", O_RDONLY)) < 0)
	{
		print_error("-e/-E: cannot open /dev/urandom for a secure temp "
		    "name: %s\n", strerror(errno));
		exit(1);
	}
	while (off < sizeof(r))
	{
		ssize_t	n = read(fd, r + off, sizeof(r) - off);

		if (n > 0)
			off += (size_t)n;
		else if (n < 0 && errno == EINTR)
			continue;
		else
		{
			print_error("-e/-E: short read from /dev/urandom\n");
			close(fd);
			exit(1);
		}
	}
	close(fd);

	for (i = 0; i < 8; i++)
		snprintf(hex + i * 2, 3, "%02x", r[i]);
	snprintf(buf, sizeof(buf), "/tmp/yadsh.%ld.%s", (long)getpid(), hex);
	if ((p = strdup(buf)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	return p;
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
 * bracket pair per token is handled in this first cut.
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

	/* Copy the bracket body ("1-4,7") so strtok_r can carve it up. */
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
		long	 lo, hi, n;
		int	 width;
		char	*end;

		if (dash == NULL)
		{
			/* single value: keep its literal text (and width) */
			if (prelen + strlen(item) + strlen(suffix) < sizeof(name))
			{
				snprintf(name, sizeof(name), "%.*s%s%s",
				    (int)prelen, token, item, suffix);
				sb_add(sb, name);
			}
			continue;
		}

		*dash = '\0';
		lo = strtol(item, &end, 10);
		if (*item == '\0' || *end != '\0')
			continue;		/* malformed low bound: skip */
		hi = strtol(dash + 1, &end, 10);
		if (*(dash + 1) == '\0' || *end != '\0' || hi < lo)
			continue;		/* malformed/empty/reversed: skip */
		if (hi - lo + 1 > NODERANGE_CAP)
		{
			print_error("noderange %s expands past %d entries\n",
			    token, NODERANGE_CAP);
			exit(1);
		}
		width = (int)strlen(item);	/* zero-pad to low-bound width */
		for (n = lo; n <= hi; n++)
		{
			snprintf(name, sizeof(name), "%.*s%0*ld%s",
			    (int)prelen, token, width, n, suffix);
			sb_add(sb, name);
		}
	}
	free(spec);
}

/*
 * The default context for an unprefixed target: -C, else $DSH_CONTEXT, else the
 * built-in "DSH".  Set once in parse_invocation before any target is routed.
 * File-static so the token splitter and the -N loop can read it without
 * threading it through add_tokens (the parser is single-threaded).
 */
static const char	*g_def_ctx = "DSH";
static size_t		 g_def_ctxlen = 3;

/* DSH_NODEGROUP_PATH as finalized in parse_invocation, so add_tokens can
 * resolve a DSH group in TOK_GROUPS mode without threading it through. */
static const char	*g_ngpath;

static void resolve_group(struct strbuf *, const char *, const char *);

/* add_tokens() modes: a plain group-file line, a -n target, or a -N group. */
#define TOK_PLAIN	0
#define TOK_NODES	1
#define TOK_GROUPS	2
#define TOK_DEVICES	3	/* -d: literal device targets (T16) */
#define TOK_DEVICEGROUPS 4	/* -D: device group files (T16) */

/*
 * Split a target token on dsh's one owned separator, the first colon, into a
 * context name and the selector the context will interpret.  An explicit
 * "DSH:" (or an unprefixed token whose default context is DSH) is the built-in
 * context: *ctxlen is set to 0 and the return is the local selector (a group
 * name via -N, or a literal host via -n), which dsh resolves itself.  Any other
 * "<name>:" prefix -- or an unprefixed token under a non-DSH default context --
 * names a loadable helper context: ctxname and ctxlen point at the name and the
 * return is the selector to hand the helper.  The selector is otherwise opaque
 * to dsh (it may contain further colons, which belong to the context).
 */
static const char *
split_context(const char *token, const char **ctxname, size_t *ctxlen)
{
	const char	*colon = strchr(token, ':');
	size_t		 clen;

	*ctxname = (const char *)NULL;
	*ctxlen = 0;

	if (colon == (const char *)NULL)
	{
		/* No prefix: resolve through the default context. */
		if (g_def_ctxlen == 3 && strncmp(g_def_ctx, "DSH", 3) == 0)
			return token;			/* built-in DSH */
		*ctxname = g_def_ctx;
		*ctxlen = g_def_ctxlen;
		return token;
	}
	clen = (size_t)(colon - token);
	if (clen == 3 && strncmp(token, "DSH", 3) == 0)
		return colon + 1;			/* explicit DSH: */
	*ctxname = token;				/* helper context */
	*ctxlen = clen;
	return colon + 1;
}

/*
 * A helper context's selector may be an introspection request rather than a
 * resolve selector: VERB, or CLUSTER:VERB, where VERB is help, version, or
 * capabilities.  If so, return 1 and set *verb to the static verb word and
 * *cluster and *clusterlen to the cluster prefix (clusterlen 0 for the bare
 * form, e.g. PVE:help).  The verb is the final colon word, so an ordinary
 * filter selector (cluster:tag=help, cluster:name=version) is not mistaken for
 * one.  Otherwise return 0 and the selector is resolved normally.
 */
static int
introspect_split(const char *sel, const char **verb, const char **cluster,
    size_t *clusterlen)
{
	static const char *const verbs[] = { "help", "version", "capabilities" };
	const char	*last = strrchr(sel, ':');
	const char	*tail = (last != (const char *)NULL) ? last + 1 : sel;
	size_t		 i;

	for (i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++)
		if (strcmp(tail, verbs[i]) == 0)
		{
			*verb = verbs[i];
			*cluster = sel;
			*clusterlen = (last != (const char *)NULL)
			    ? (size_t)(last - sel) : 0;
			return 1;
		}
	return 0;
}

/* Append one helper-resolved target line to the target buffer (context.c emit
 * callback).  The line is a final [user@]host[:port], added verbatim; the
 * member model parses the user/port downstream, as for a DSH group-file line. */
static void
emit_target(void *arg, const char *line)
{
	sb_add((struct strbuf *)arg, line);
}

/*
 * Split a string into target tokens on comma/space/newline separators, but
 * treat a bracketed [...] span as part of its surrounding token so a range
 * like node[1-4,7] survives the comma inside the brackets.  dsh owns the first
 * colon of a token (the context separator); everything after it is the
 * context's opaque selector, so once a token has passed a colon a comma no
 * longer ends it -- a helper selector like "cluster:tag=web,status=stopped"
 * stays one token instead of splitting into two targets.  (To list several
 * context-prefixed targets, separate them with whitespace, not commas.)  When
 * stop_at_comment is set, a token beginning with '#' ends the string
 * (group-file comments).
 *
 * mode decides what each token becomes: TOK_PLAIN expands it as a literal DSH
 * target (group-file lines and helper output); TOK_NODES is a -n target and
 * TOK_GROUPS a -N group, each split into context + selector -- a built-in DSH
 * selector resolves here (expand/resolve_group) and any other context is
 * recorded for context_resolve().
 */
static void
add_tokens(struct strbuf *sb, const char *str, int stop_at_comment, int mode)
{
	const char	*p = str;
	char		 tok[1024];

	while (*p != '\0')
	{
		size_t	 len = 0;
		int	 depth = 0, seen_colon = 0, colon_done = 0;

		while (*p == ',' || *p == ' ' || *p == '\t' ||
		    *p == '\r' || *p == '\n')
			p++;
		if (*p == '\0')
			break;
		while (*p != '\0' && (depth > 0 ||
		    (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
		     (*p != ',' || seen_colon))))
		{
			if (*p == '[')
				depth++;
			else if (*p == ']' && depth > 0)
				depth--;
			else if (*p == ':' && depth == 0 && !colon_done)
			{
				/* First colon = context separator.  A built-in DSH
				 * selector (a host or group name) never contains a
				 * comma, so keep splitting there -- DSH:a,DSH:b is
				 * two targets.  Only a helper context's selector is
				 * opaque, so its commas stay part of the one token. */
				colon_done = 1;
				if (!(len == 3 && tok[0] == 'D' && tok[1] == 'S'
				    && tok[2] == 'H'))
					seen_colon = 1;
			}
			if (len < sizeof(tok) - 1)
				tok[len++] = *p;
			p++;
		}
		tok[len] = '\0';
		if (stop_at_comment && tok[0] == '#')
			break;
		if (len == 0)
			continue;
		if (mode == TOK_PLAIN)
			expand_token(sb, tok);	/* literal DSH target */
		else
		{
			const char	*name, *sel;
			size_t		 nlen;

			int	is_dev = (mode == TOK_DEVICES
					  || mode == TOK_DEVICEGROUPS);

			sel = split_context(tok, &name, &nlen);
			if (nlen != 0)			/* a helper context */
			{
				const char	*verb, *cluster;
				size_t		 clen;

				/* v1: devices resolve only through the built-in
				 * DSH context; a loadable device-context helper
				 * is not yet supported, so fail loud rather than
				 * silently treat it as a node context. */
				if (is_dev)
				{
					print_error("%.*s: loadable device "
					    "contexts are not supported yet; use "
					    "the built-in DSH context for -d/-D\n",
					    (int)nlen, name);
					exit(1);
				}
				if (introspect_split(sel, &verb, &cluster,
				    &clen))
					context_add_introspect(name, nlen,
					    verb, cluster, clen);
				else
					context_add(name, nlen,
					    (mode == TOK_GROUPS)
					    ? CONTEXT_OP_GROUPS
					    : CONTEXT_OP_NODES, sel);
			}
			else if (mode == TOK_GROUPS
			    || mode == TOK_DEVICEGROUPS)	/* built-in group file */
				resolve_group(sb, g_ngpath, sel);
			else				/* built-in literal host/device */
				expand_token(sb, sel);
		}
	}
}

static void
add_list(struct strbuf *sb, const char *arg)
{
	add_tokens(sb, arg, 0, TOK_NODES);	/* -n: direct targets */
}

/*
 * Read a node-group file, adding each whitespace-separated name.  Blank lines
 * and lines beginning with '#' are ignored.  Returns 0 on success, -1 if the
 * file could not be opened, is not a regular file, or could not be read in
 * full.  On failure errno is left meaningful for the caller's strerror(), and
 * any targets added from a file that then failed mid-read are rolled back, so a
 * partial group never lingers and never shadows a complete copy later on the
 * search path.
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
	 * forever on a FIFO (O_RDONLY waits for a writer) and opens a directory
	 * happily on Linux.  A non-regular entry named like a group must count as
	 * "not found" so -N/-a reach a real group file later on the path -- without
	 * hanging on the way.  (O_NONBLOCK has no effect on regular-file reads.)
	 * Leave errno meaningful: keep an fstat() failure's errno, else EISDIR for
	 * the non-regular case; save it across close(), which may clobber errno. */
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
		add_tokens(sb, line, 1, TOK_PLAIN);	/* '#' ends the line */
	if (ferror(fp))
	{
		/* A read error must not leave a partial, shadowing group: roll the
		 * target buffer back to what it held before this file, then fail. */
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
 * Build the default DSH node-group search path, used when DSH_NODEGROUP_PATH is
 * unset.  The user's XDG config directory comes first (so a user's groups
 * shadow the system's), then the compiled-in system default
 * YADSH_NODEGROUP_PATH_DEFAULT ($(sysconfdir)/yadsh/DSH by default).
 *
 *   user:  $XDG_CONFIG_HOME/yadsh/DSH, else $HOME/.config/yadsh/DSH.  Per the
 *          XDG spec a relative $XDG_CONFIG_HOME is ignored (only an absolute
 *          path counts); with neither XDG nor HOME usable the user element is
 *          omitted and only the system default remains.
 *
 * XDG_CONFIG_HOME and HOME are not DSH_* variables, so they are read with plain
 * getenv() (not env_get()); -X must not hide them.  Returns a malloc'd string
 * the caller frees; exits on OOM.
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

/*
 * T16: the built-in DSH device-group search path when DSH_DEVICEGROUP_PATH is
 * unset -- the user's XDG dir then the compile-time system default, exactly
 * like default_nodegroup_path() but for devices (a yadsh extension; IBM's DSH
 * context has no device groups).  Returns a malloc'd string the caller frees.
 */
static char *
default_devicegroup_path(void)
{
	const char	*xdg = getenv("XDG_CONFIG_HOME");
	const char	*home = getenv("HOME");
	char		*user = (char *)NULL;
	char		*path;
	size_t		 n;

	if (xdg != (const char *)NULL && xdg[0] == '/')
	{
		n = strlen(xdg) + sizeof("/yadsh/devices");
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/yadsh/devices", xdg);
	}
	else if (home != (const char *)NULL && home[0] == '/')
	{
		n = strlen(home) + sizeof("/.config/yadsh/devices");
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/.config/yadsh/devices", home);
	}

	if (user == (char *)NULL)
	{
		if ((path = strdup(YADSH_DEVICEGROUP_PATH_DEFAULT)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		return path;
	}

	n = strlen(user) + 1 + sizeof(YADSH_DEVICEGROUP_PATH_DEFAULT);
	if ((path = (char *)malloc(n)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(path, n, "%s:%s", user, YADSH_DEVICEGROUP_PATH_DEFAULT);
	free(user);
	return path;
}

/* Resolve one named group by searching each directory in DSH_NODEGROUP_PATH. */
static void
resolve_group(struct strbuf *sb, const char *ngpath, const char *group)
{
	char	*copy, *dir, *save;
	char	 path[4096];
	int	 found = 0;

	if (ngpath == NULL || *ngpath == '\0')
	{
		print_error("-N %s: DSH_NODEGROUP_PATH is not set\n", group);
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
		print_error("node group '%s' not found in DSH_NODEGROUP_PATH\n",
		    group);
		exit(1);
	}
}

/* -a: union of every node in every group file under DSH_NODEGROUP_PATH. */
static void
resolve_all_groups(struct strbuf *sb, const char *ngpath)
{
	char	 *copy, *dir, *save;
	char	**seen = (char **)NULL;	/* group names already taken */
	size_t	  nseen = 0, i;

	if (ngpath == NULL || *ngpath == '\0')
	{
		print_error("-a: DSH_NODEGROUP_PATH is not set\n");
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
			 * the same precedence -N uses.  Without this, -a would
			 * union both and run on hosts -N would have shadowed. */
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

/* Read DSH_NODE_LIST (a file that replaced PSSP's WCOLL) into the target set. */
static void
read_node_list_file(struct strbuf *sb, const char *path)
{
	if (read_group_file(sb, path) != 0)
	{
		print_error("cannot open DSH_NODE_LIST file %s: %s\n",
		    path, strerror(errno));
		exit(1);
	}
}

static int
show_config(const char *rsh, int fanout, int timeout, const char *syntax,
    const char *ngpath, const char *nodelist)
{
	printf("dsh.dsm configuration:\n");
	printf("  remote shell (-r/DSH_NODE_RSH):   %s\n", rsh);
	{
		const char	*rcp = env_get("DSH_NODE_RCP");

		printf("  remote copy (DSH_NODE_RCP):       %s\n",
		    (rcp != NULL && *rcp != '\0')
		    ? rcp : "(auto: rsync, else scp/rcp)");
	}
	printf("  fanout (-f/DSH_FANOUT):           %d\n", fanout);
	if (timeout > 0)
		printf("  timeout (-t/DSH_TIMEOUT):         %d s\n", timeout);
	else
		printf("  timeout (-t/DSH_TIMEOUT):         (wait indefinitely)\n");
	printf("  remote syntax (-S/DSH_SYNTAX):    %s\n", syntax);
	printf("  node groups (DSH_NODEGROUP_PATH): %s\n",
	    (ngpath && *ngpath) ? ngpath : "(unset)");
	printf("  node list (DSH_NODE_LIST):        %s\n",
	    (nodelist && *nodelist) ? nodelist : "(unset)");
	if (g_def_ctxlen == 3 && strncmp(g_def_ctx, "DSH", 3) == 0)
		printf("  context (-C/DSH_CONTEXT):         DSH (built-in)\n");
	else
		printf("  context (-C/DSH_CONTEXT):         %.*s (helper)\n",
		    (int)g_def_ctxlen, g_def_ctx);
	return 0;
}

void
parse_invocation(int argc, char **argv, struct invocation *inv)
{
	int		 ch, i, max_fanout = 0, explicit_sel = 0;
	int		 explicit_dev = 0, want_dev = 0;	/* T16 */
	struct strbuf	 targets = { NULL, 0, 0 };
	struct strbuf	 dtargets = { NULL, 0, 0 };	/* device targets (T16) */

	/* Flag presence / values (NULL or -1 => not given on the command line). */
	char		*nflag = NULL;	/* accumulated -n values (comma list) */
	char		*Nflag = NULL;	/* accumulated -N values */
	int		 aflag = 0;	/* -a all groups */
	int		 fflag = -1;	/* -f fanout */
	int		 tflag = -1;	/* -t timeout */
	int		 sflag = 0;	/* -s streaming */
	char		*lflag = NULL;	/* -l user */
	char		*oflag = NULL;	/* -o node options */
	char		*rflag = NULL;	/* -r remote shell */
	char		*Sflag = NULL;	/* -S csh|tcsh|sh|ksh */
	char		*Cflag = NULL;	/* -C context (T15) */
	int		 qflag = 0;	/* -q show config */
	int		 iflag = 0;	/* -i notify */
	char		*Fflag = NULL;	/* -F output dir */
	char		*logflag = NULL;	/* --log file */
	int		 Lflag = 0;	/* -L: do not export locale */
	int		 eflag = 0;	/* -e: command_list is a local script (T5) */
	char		*Eflag = NULL;	/* -E: local environment file (T5) */
	char		*dflag = NULL;	/* -d accumulated device list (T16) */
	char		*Dflag = NULL;	/* -D accumulated device groups (T16) */
	int		 Aflag = 0;	/* -A all device groups (T16) */
	char		*Oflag = NULL;	/* -O device options (T16) */
	char		*drflag = NULL;	/* --device-rsh device remote shell (T16) */

	/* Resolved settings (env defaults, then flag overrides). */
	char		*rsh, *node_opts, *dsh_path, *syntax;
	char		*ngpath, *ngpath_default = (char *)NULL;
	char		*node_list_env, *envp;
	/* T16 device transport + group path (resolved below only if -d/-D/-A). */
	char		*device_rsh = (char *)NULL, *device_opts = (char *)NULL;
	char		*dgpath = (char *)NULL, *dgpath_default = (char *)NULL;
	char		*device_list_env = (char *)NULL;
	int		 csh;		/* 1 => csh syntax, 0 => sh/ksh syntax */
	char		*remote_script = NULL;	/* -e: random /tmp path (T5) */
	char		*remote_env = NULL;	/* -E: random /tmp path (T5) */
	char		*env_file = NULL;	/* -E arg, else DSH_ENVIRONMENT (T5) */

#if defined(RLIMIT_NOFILE)
	struct rlimit	 rl;
#endif

#if defined(HAVE_GETOPT_LONG)
	static const struct option longopts[] = {
		{ "nodes",        required_argument, NULL, 'n' },
		{ "nodegroups",   required_argument, NULL, 'N' },
		{ "devices",      required_argument, NULL, 'd' },
		{ "devicegroups", required_argument, NULL, 'D' },
		{ "all-devices",  no_argument,       NULL, 'A' },
		{ "device-options", required_argument, NULL, 'O' },
		{ "device-rsh",   required_argument, NULL, OPT_DEVICE_RSH },
		{ "fanout",       required_argument, NULL, 'f' },
		{ "timeout",      required_argument, NULL, 't' },
		{ "syntax",       required_argument, NULL, 'S' },
		{ "stream",       no_argument,       NULL, 's' },
		{ "verify",       no_argument,       NULL, 'v' },
		{ "version",      no_argument,       NULL, 'V' },
		{ "help",         no_argument,       NULL, 'h' },
		{ "show-config",  no_argument,       NULL, 'q' },
		{ "continue",     no_argument,       NULL, 'c' },
		{ "context",      required_argument, NULL, 'C' },
		{ "node-rsh",     required_argument, NULL, 'r' },
		{ "node-options", required_argument, NULL, 'o' },
		{ "user",         required_argument, NULL, 'l' },
		{ "silent",       no_argument,       NULL, 'Q' },
		{ "output",       required_argument, NULL, 'F' },
		{ "monitor",      no_argument,       NULL, 'm' },
		{ "trace",        no_argument,       NULL, 'T' },
		{ "notify",       no_argument,       NULL, 'i' },
		{ "no-locale",    no_argument,       NULL, 'L' },
		{ "execute",      no_argument,       NULL, 'e' },
		{ "environment",  required_argument, NULL, 'E' },
		{ "log",          required_argument, NULL, OPT_LOG },
		{ NULL,           0,                 NULL,  0  }
	};
#endif
	/* Leading '+': stop at the first non-option so the remote command's own
	 * flags (e.g. `dsh.dsm -n h1 ls -l') are not parsed as dsh options. */
	static const char optstring[] =
	    "+aAcC:d:D:E:eF:f:hil:mn:N:o:O:qr:sS:t:TvVzLQX::";

	while ((ch =
#if defined(HAVE_GETOPT_LONG)
	    getopt_long(argc, argv, optstring, longopts, NULL)
#else
	    getopt(argc, argv, optstring)	/* long options unavailable */
#endif
	    ) != -1)
	{
		switch (ch)
		{
			case 'n':
				/* Accumulate; multiple -n union together. */
				nflag = nflag ? join_comma(nflag, optarg)
				    : strdup(optarg);
				break;
			case 'N':
				Nflag = Nflag ? join_comma(Nflag, optarg)
				    : strdup(optarg);
				break;
			case 'a':
				aflag = 1;
				break;
			case 'd':
				/* -d device list; multiple -d union together. */
				dflag = dflag ? join_comma(dflag, optarg)
				    : strdup(optarg);
				break;
			case 'D':
				Dflag = Dflag ? join_comma(Dflag, optarg)
				    : strdup(optarg);
				break;
			case 'A':
				Aflag = 1;
				break;
			case 'O':
				/* Accumulate repeated -O, like -o. */
				if (Oflag == NULL)
					Oflag = strdup(optarg);
				else
				{
					size_t	n = strlen(Oflag) + 1 +
					    strlen(optarg) + 1;
					char	*j = (char *)malloc(n);

					if (j == NULL)
					{
						perror("malloc");
						exit(1);
					}
					snprintf(j, n, "%s %s", Oflag, optarg);
					free(Oflag);
					Oflag = j;
				}
				break;
			case OPT_DEVICE_RSH:
				free(drflag);
				drflag = strdup(optarg);
				break;
			case 'c':
				/* -c/--continue: in interactive mode, keep sending
				 * to a node even after a command returns non-zero.
				 * inv->all makes execute_command dispatch to every
				 * member regardless of its responding flag. */
				inv->all = 1;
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
					    "seconds; 0 waits indefinitely)\n",
					    optarg);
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
			case 'Q':
				inv->silent = 1;
				break;
			case 'F':
				free(Fflag);
				Fflag = strdup(optarg);
				break;
			case 'm':
				inv->monitor = 1;
				break;
			case 'T':
				inv->trace = 1;
				break;
			case 'i':
				iflag = 1;	/* deferred; errors below */
				break;
			case 'L':
				Lflag = 1;
				break;
			case 'e':
				eflag = 1;	/* command_list is a local script */
				break;
			case 'E':
				free(Eflag);
				Eflag = strdup(optarg);	/* local env file */
				break;
			case OPT_LOG:
				free(logflag);
				logflag = strdup(optarg);
				break;
			case 'l':
				free(lflag);
				lflag = strdup(optarg);
				break;
			case 'o':
				/* Accumulate repeated -o (last-wins used to drop
				 * earlier ones); the combined value is split on
				 * whitespace below. */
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
			case 'C':
				free(Cflag);
				Cflag = strdup(optarg);
				break;
			case 'q':
				qflag = 1;
				break;
			case 'X':
				ignore_env = 1;
				/* optarg is set only as -Xlist (optional arg). */
				if (optarg != NULL)
				{
					free(env_keep);
					env_keep = strdup(optarg);
				}
				break;
			case 'V':
				printf("dsh.dsm (yadsh) %s\n", VERSION);
				exit(0);
			case 'h':
				exit(usage(argv[0]));
			default:
				exit(!usage(argv[0]));
		}
	}

	if (Sflag != NULL && !valid_syntax(Sflag))
	{
		print_error("-S %s: expected csh, tcsh, sh or ksh\n", Sflag);
		exit(1);
	}

	/*
	 * Context selection: the default context for an unprefixed target is -C,
	 * else $DSH_CONTEXT, else the built-in DSH.  -C names a context, not a
	 * target, so a colon in it is the common -n/-N grammar mistake -- catch
	 * that with a tailored hint.  A non-DSH name selects a loadable helper
	 * context; whether that helper exists and is trustworthy is checked, fail
	 * loud, when it is actually run (context_resolve).  A per-target "<ctx>:"
	 * prefix still overrides this default per target.
	 */
	if (Cflag != NULL)
	{
		char	*colon = strchr(Cflag, ':');

		if (colon != NULL)
		{
			/* A "context:selector" value is the -n/-N target
			 * grammar, not a -C context name.  Point the user at
			 * the two forms that do what they meant. */
			print_error("-C %s: -C names a context, not a "
			    "context:selector target; did you mean "
			    "-C %.*s -N %s, or -N %s?\n",
			    Cflag, (int)(colon - Cflag), Cflag, colon + 1,
			    Cflag);
			exit(1);
		}
		if (Cflag[0] == '\0')
		{
			print_error("-C: empty context name\n");
			exit(1);
		}
		g_def_ctx = Cflag;
	}
	else if ((envp = env_get("DSH_CONTEXT")) != NULL && *envp != '\0')
		g_def_ctx = envp;
	g_def_ctxlen = strlen(g_def_ctx);

	/* -i (DSM notify): prompt instead of dropping a node that fails -v
	 * verification or killing one that exceeds the -t timeout.  It needs one
	 * of those to have anything to prompt about. */
	if (iflag && !inv->verify && tflag < 0)
	{
		print_error("-i requires -v and/or -t\n");
		exit(1);
	}
	inv->notify = iflag;

	/* DSH_DEBUG is itself a DSH_* variable, so honor -X: check it through
	 * env_get() after option parsing rather than reading getenv() up front. */
	if (env_get("DSH_DEBUG") != NULL)
		set_debug(1);
	debug_msg("DSH_DEBUG\n");

	/* -f overrides DSH_FANOUT; an unused (overridden) env value is not
	 * validated.  Flag and env must both be a positive integer. */
	if (fflag >= 0)
		inv->fanout = fflag;
	else if ((envp = env_get("DSH_FANOUT")) != NULL)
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

	/* -t overrides DSH_TIMEOUT, so when -t is given the environment value is
	 * not used -- and an unused env value is not validated or rejected. */
	if (tflag >= 0)
		inv->timeout = tflag;
	else if ((envp = env_get("DSH_TIMEOUT")) != NULL)
	{
		if (parse_nonneg_int(envp, &inv->timeout) != 0)
		{
			print_error("DSH_TIMEOUT=%s: expected a non-negative "
			    "integer (timeout in seconds)\n", envp);
			exit(1);
		}
	}
	else
		inv->timeout = DSM_TIMEOUT;

	/* -F / DSH_OUTPUT: directory for per-target output copies.
	 * --log / DSH_LOG: run log file.  Flag wins over env (env honors -X). */
	if (Fflag != NULL)
	{
		inv->output_path = Fflag;	/* transfer ownership */
		Fflag = NULL;
	}
	else if ((envp = env_get("DSH_OUTPUT")) != NULL)
		inv->output_path = strdup(envp);
	if (logflag != NULL)
	{
		inv->log_path = logflag;	/* transfer ownership */
		logflag = NULL;
	}
	else if ((envp = env_get("DSH_LOG")) != NULL)
		inv->log_path = strdup(envp);

	/* -S overrides DSH_SYNTAX; an unused (overridden) env value is not
	 * validated.  Sflag was already checked at the -S validation above. */
	if (Sflag != NULL)
		syntax = Sflag;
	else if ((envp = env_get("DSH_SYNTAX")) != NULL)
	{
		if (!valid_syntax(envp))
		{
			print_error("DSH_SYNTAX=%s: expected csh, tcsh, sh or "
			    "ksh\n", envp);
			exit(1);
		}
		syntax = envp;
	}
	else
		syntax = "ksh";
	csh = (strcmp(syntax, "csh") == 0 || strcmp(syntax, "tcsh") == 0);

	rsh = rflag ? rflag : (envp = env_get("DSH_NODE_RSH")) ? envp : NULL;
	if (rsh == NULL)
		rsh = (RSH_DFLT[0] != '\0') ? RSH_DFLT : SSH_DFLT;

	/*
	 * T15: the DSM dialect resolves targets as [user@]host[:port] (context
	 * resolution may attach a per-target login/port).  A :port needs the
	 * remote shell's port flag; ssh spells it "-p".  A non-ssh remote shell
	 * (e.g. rsh) has no port option, so rsh_port_opt stays NULL and a target
	 * that carries a :port is refused, fail-loud, rather than silently using
	 * the default port.  The *_opt values are static literals (not freed).
	 */
	inv->addr_fields = 1;
	inv->rsh_port_opt = (strstr(rsh, "ssh") != (char *)NULL)
	    ? (char *)"-p" : (char *)NULL;

	node_opts = oflag ? oflag :
	    ((envp = env_get("DSH_NODE_OPTS")) ? envp : NULL);
	dsh_path = (envp = env_get("DSH_PATH")) ? envp : DSHPATH_DFLT;
	ngpath = env_get("DSH_NODEGROUP_PATH");
	/* When DSH_NODEGROUP_PATH is truly unset (or -X filtered it out), the
	 * built-in DSH context falls back to its default search path: the user's
	 * XDG config dir, then the compiled-in system default.  An explicitly EMPTY
	 * value is left as-is (not defaulted), so it still fails loud in
	 * resolve_group()/resolve_all_groups() -- a deliberate "no path" must not
	 * silently resolve against the defaults. */
	if (ngpath == NULL)
		ngpath = ngpath_default = default_nodegroup_path();
	node_list_env = env_get("DSH_NODE_LIST");

	/*
	 * T16 device transport.  Resolved only when a device target is wanted:
	 * an explicit -d/-D/-A, or DSH_DEVICE_LIST set (the device analog of the
	 * DSH_NODE_LIST fallback).  A device is reached by --device-rsh /
	 * DSH_DEVICE_RSH (default the same remote shell as nodes), with -O /
	 * DSH_DEVICE_OPTS options; a :port needs an ssh-style port flag as for
	 * nodes.  Device groups come from DSH_DEVICEGROUP_PATH (a yadsh
	 * extension) else the built-in device default.
	 */
	explicit_dev = (dflag != NULL || Dflag != NULL || Aflag);
	device_list_env = env_get("DSH_DEVICE_LIST");
	want_dev = explicit_dev || (device_list_env != (char *)NULL);
	if (want_dev)
	{
		/* Default the device remote shell to the already-resolved node
		 * shell (-r / DSH_NODE_RSH, else the compiled default), so -r
		 * carries to devices unless --device-rsh / DSH_DEVICE_RSH overrides
		 * it; the port-option choice follows the shell actually used. */
		device_rsh = drflag ? drflag
		    : ((envp = env_get("DSH_DEVICE_RSH")) ? envp : rsh);
		inv->device_rsh_port_opt = (strstr(device_rsh, "ssh") != (char *)NULL)
		    ? (char *)"-p" : (char *)NULL;
		device_opts = Oflag ? Oflag
		    : ((envp = env_get("DSH_DEVICE_OPTS")) ? envp : (char *)NULL);
		dgpath = env_get("DSH_DEVICEGROUP_PATH");
		if (dgpath == (char *)NULL)
			dgpath = dgpath_default = default_devicegroup_path();
	}

	/* -s streaming disables per-target buffering; DSM buffers by default. */
	inv->collate = sflag ? 0 : 1;
	inv->hn_method = "initial_hostname";	/* resolver default; see resolv.c */

	if (qflag)
	{
		show_config(rsh, inv->fanout, inv->timeout, syntax, ngpath,
		    node_list_env);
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

	/* Assemble the target set: -n list, -N groups, -a all.  DSH_NODE_LIST is
	 * a fallback only when the user named no explicit source, so an empty
	 * explicit selection never silently runs against the node-list file. */
	explicit_sel = (nflag != NULL || Nflag != NULL || aflag);

	g_ngpath = ngpath;		/* add_tokens(TOK_GROUPS) resolves against it */
	if (nflag != NULL)
		add_list(&targets, nflag);
	if (Nflag != NULL)
		add_tokens(&targets, Nflag, 0, TOK_GROUPS);
	if (aflag)
		resolve_all_groups(&targets, ngpath);
	if (!explicit_sel && node_list_env != NULL)
		read_node_list_file(&targets, node_list_env);

	/* T16: assemble device targets into their own set (-d list, -D groups,
	 * -A all; DSH_DEVICE_LIST the fallback).  Resolved against the device
	 * group path; tagged as the device class when loaded into the collective. */
	if (want_dev)
	{
		g_ngpath = dgpath;	/* TOK_DEVICEGROUPS resolves against it */
		if (dflag != NULL)
			add_tokens(&dtargets, dflag, 0, TOK_DEVICES);
		if (Dflag != NULL)
			add_tokens(&dtargets, Dflag, 0, TOK_DEVICEGROUPS);
		if (Aflag)
			resolve_all_groups(&dtargets, dgpath);
		if (!explicit_dev && device_list_env != NULL)
			read_node_list_file(&dtargets, device_list_env);
	}

	/* An introspection target (CONTEXT:help / :version / :capabilities) is
	 * terminal: run that op on the helper and exit, before resolving any
	 * other targets or requiring a command. */
	if (context_introspect_pending())
		exit(context_run_introspect());

	/* Resolve any loadable-context selectors (helper programs), appending
	 * their [user@]host[:port] output to the target set, before the empty
	 * check -- a run whose only targets come from a helper is not "no
	 * targets".  context_resolve fails loud on any helper error. */
	if (context_pending())
		context_resolve(inv, emit_target, &targets);

	if (targets.len == 0 && dtargets.len == 0)
	{
		print_error("no targets specified "
		    "(use -n, -N, -a, -d, -D, -A, or set "
		    "DSH_NODE_LIST/DSH_DEVICE_LIST)\n");
		exit(1);
	}

	/* -e ships and execs a local script, which is meaningless for a device
	 * (the "command" is a vendor CLI line, not a shell); reject the mix. */
	if (eflag && dtargets.len > 0)
	{
		print_error("-e (local script) does not apply to device targets "
		    "(-d/-D/-A)\n");
		exit(1);
	}

	/*
	 * The node reach template is built even for a devices-only run: with no
	 * node members in the collective the engine never dispatches it, so it is
	 * simply unused (remote_argv is not reused for device members, which have
	 * their own template below).
	 *
	 * Build the remote command vector: <rsh> [opts] [-l user] HOST [path] cmd
	 */
	push_remote_argv(inv, rsh);
	if (node_opts != NULL && *node_opts != '\0')
	{
		/* Split on whitespace so e.g. -o '-p 2222' reaches the remote
		 * shell as two arguments, not one.  (Options with embedded
		 * spaces in a value are not supported, matching the simple
		 * word-splitting dsh has always used.) */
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
	/*
	 * T15: do NOT bake "-l user" into the template.  A per-target user from
	 * context resolution must override this global -l, but ssh honors the
	 * FIRST user it is given, so a later per-member -l could not win.  Record
	 * the login here; the engine emits the effective user (per-target, else
	 * this) once, at the host slot (see build_argv).
	 */
	if (lflag != NULL && (inv->login_user = strdup(lflag)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	push_remote_argv(inv, NULL);		/* host slot: engine fills it */

	/* Unless -L, export the local locale to each target (DSM exports locale
	 * definitions by default).  These are not DSH_* variables, so -X does not
	 * touch them: read with plain getenv().  Each becomes a setup word run
	 * before the command on the remote shell. */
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

			/* Export only variables actually set locally.  A set but
			 * empty value is still exported (as VAR='') so it overrides
			 * a non-empty value the remote shell would otherwise keep;
			 * only a truly unset (NULL) variable is skipped. */
			if (val == NULL)
				continue;
			/* A newline cannot be single-quoted for csh; a locale
			 * value never legitimately contains one, so skip it
			 * rather than emit an unterminated quote. */
			if (strpbrk(val, "\r\n") != NULL)
				continue;
			qval = shell_squote(val);	/* guard against injection */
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
		char	*tmp;
		size_t	 n;

		if (csh)
		{
			n = strlen("setenv PATH ;") + strlen(dsh_path) + 1;
			if ((tmp = (char *)malloc(n)) == NULL)
			{
				perror("malloc");
				exit(1);
			}
			snprintf(tmp, n, "setenv PATH %s;", dsh_path);
		}
		else
		{
			n = strlen("PATH=; export PATH;") + strlen(dsh_path) + 1;
			if ((tmp = (char *)malloc(n)) == NULL)
			{
				perror("malloc");
				exit(1);
			}
			snprintf(tmp, n, "PATH=%s; export PATH;", dsh_path);
		}
		push_remote_argv(inv, tmp);
		free(tmp);
	}

	/*
	 * T5 file distribution (-e local script, -E environment file).  Resolve
	 * the copy program, generate the random remote paths, and build the
	 * copy-command prefix the engine runs per target.  Done before argv is
	 * advanced, so argv[optind] is still the -e script name.
	 */
	/* -E names the environment file; absent it, DSH_ENVIRONMENT is the default
	 * (honoring -X, which filters DSH_* variables). */
	if (Eflag != NULL)
		env_file = Eflag;
	else if ((envp = env_get("DSH_ENVIRONMENT")) != NULL && *envp != '\0')
		env_file = envp;

	/* File distribution is node-only: resolve the copy program and validate
	 * the environment file only when there are node targets.  A devices-only
	 * run must not fail here on a missing env file or absent copy program
	 * (devices never ship files), and -e with devices was already rejected. */
	if ((eflag || env_file != NULL) && targets.len > 0)
	{
		char	*rcp_env = env_get("DSH_NODE_RCP");
		char	*copy_prog;
		int	 copy_rsync;

		/* -e names a local script, so a command is mandatory.  -E and
		 * DSH_ENVIRONMENT may instead accompany an interactive session. */
		if (eflag && optind >= argc)
		{
			print_error("-e requires a command (the script name)\n");
			exit(1);
		}

		/*
		 * Copy program: an explicit DSH_NODE_RCP wins (full path or a bare
		 * name -- execvp resolves either at copy time); else prefer rsync
		 * on the user's PATH; else the [rs]cp that pairs with the shell
		 * (ssh -> scp, otherwise rcp), then the other.  None found is a
		 * hard error rather than a silent skip.
		 */
		if (rcp_env != NULL && *rcp_env != '\0')
		{
			if ((copy_prog = strdup(rcp_env)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
		}
		else if ((copy_prog = find_on_path("rsync")) == (char *)NULL)
		{
			const char	*first = (strstr(rsh, "ssh") != NULL)
					       ? "scp" : "rcp";
			const char	*second = (strcmp(first, "scp") == 0)
					        ? "rcp" : "scp";

			if ((copy_prog = find_on_path(first)) == (char *)NULL)
				copy_prog = find_on_path(second);
			if (copy_prog == (char *)NULL)
			{
				print_error("%s: no remote copy program found; set "
				    "DSH_NODE_RCP or install rsync/scp/rcp\n",
				    eflag ? "-e" : "-E");
				exit(1);
			}
		}
		/* "path contains rsync" (IBM): true for /usr/bin/rsync or a bare
		 * rsync; selects the perms-preserving, -e-carrying invocation. */
		copy_rsync = (strstr(copy_prog, "rsync") != NULL);

		/*
		 * T15: a per-target :port must also reach the copy.  scp spells
		 * the port "-P"; rcp has none and rsync would need the port
		 * folded into its -e shell (deferred), so for those copy_port_opt
		 * stays NULL and a :port with -e/-E active is refused, fail-loud
		 * (see collective_add_member).  Static literal; not freed.
		 */
		inv->copy_port_opt = (!copy_rsync
		    && strstr(copy_prog, "scp") != NULL) ? (char *)"-P"
							 : (char *)NULL;

		push_copy_argv(inv, copy_prog);
		if (copy_rsync)
		{
			/* rsync -p (preserve mode) -e "<shell> <opts>": the remote
			 * shell and its node options ride inside rsync's own -e. */
			push_copy_argv(inv, "-p");
			push_copy_argv(inv, "-e");
			if (node_opts != NULL && *node_opts != '\0')
			{
				char	*e = join_space(rsh, node_opts);

				push_copy_argv(inv, e);
				free(e);
			}
			else
				push_copy_argv(inv, rsh);
		}
		else if (node_opts != NULL && *node_opts != '\0')
		{
			/* scp/rcp: node options become the copy program's own args
			 * (the user ensures they suit it; a differing port flag,
			 * scp -P vs ssh -p, is the known wrinkle). */
			char	*copy, *t, *save;

			if ((copy = strdup(node_opts)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			for (t = strtok_r(copy, " \t", &save); t != (char *)NULL;
			     t = strtok_r((char *)NULL, " \t", &save))
				push_copy_argv(inv, t);
			free(copy);
		}
		free(copy_prog);

		if (lflag != NULL
		    && (inv->copy_user = strdup(lflag)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}

		if (eflag)
		{
			struct stat	 st;
			const char	*script = argv[optind];

			if (stat(script, &st) != 0 || !S_ISREG(st.st_mode))
			{
				print_error("-e %s: not a readable regular file: "
				    "%s\n", script, strerror(errno));
				exit(1);
			}
			inv->copy[inv->ncopy].local = local_src_path(script);
			inv->copy[inv->ncopy].remote = mk_remote_tmp();
			remote_script = inv->copy[inv->ncopy].remote;
			inv->ncopy++;
		}
		if (env_file != NULL)
		{
			struct stat	 st;
			const char	*lbl = (Eflag != NULL)
					     ? "-E" : "DSH_ENVIRONMENT";

			if (stat(env_file, &st) != 0 || !S_ISREG(st.st_mode))
			{
				print_error("%s %s: not a readable regular file: "
				    "%s\n", lbl, env_file, strerror(errno));
				exit(1);
			}
			inv->copy[inv->ncopy].local = local_src_path(env_file);
			inv->copy[inv->ncopy].remote = mk_remote_tmp();
			remote_env = inv->copy[inv->ncopy].remote;
			inv->ncopy++;
		}
	}

	argc -= optind;
	argv += optind;

	/*
	 * -E: source the shipped environment file as the last setup word, so its
	 * definitions override the locale and PATH words above (and, per IBM, the
	 * DSH_ENVIRONMENT file).  csh/tcsh use `source', the Bourne family `.'.
	 */
	if (env_file != NULL && targets.len > 0)
	{
		const char	*dot = csh ? "source " : ". ";
		char		*q = shell_squote(remote_env);
		char		*w;
		size_t		 n;

		n = strlen(dot) + strlen(q) + 2;	/* trailing ';' + NUL */
		if ((w = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(w, n, "%s%s;", dot, q);
		push_remote_argv(inv, w);
		free(w);
		free(q);
	}

	/*
	 * Command words.  With -e the local script name (argv[0]) is not sent:
	 * the remote command becomes `chmod +x <tmp> && exec <tmp> [args]' so the
	 * copied file runs honoring its own shebang (or executes as a binary),
	 * with its mode made executable regardless of what the copy preserved --
	 * all in one remote shell line, no extra round trip.  Without -e the words
	 * are the command as given.
	 */
	{
		int	cmd_start = inv->remote_argc;

		if (eflag)
		{
			char	*q = shell_squote(remote_script);

			push_remote_argv(inv, "chmod");
			push_remote_argv(inv, "+x");
			push_remote_argv(inv, q);
			push_remote_argv(inv, "&&");
			push_remote_argv(inv, "exec");
			push_remote_argv(inv, q);
			free(q);
			for (i = 1; i < argc; i++)	/* skip argv[0] = script */
				push_remote_argv(inv, argv[i]);
		}
		else
		{
			for (i = 0; i < argc; i++)
				push_remote_argv(inv, argv[i]);
		}
		inv->remote_cmdv = &inv->remote_argv[cmd_start];
		inv->cmd_argc = inv->remote_argc - cmd_start;
	}

	/*
	 * T16 device reach template: <device_rsh> [device_opts] HOST <command>.
	 * No shell setup -- no locale/PATH export, no -e/-E -- a device runs the
	 * command as a raw CLI line.  The engine fills the host slot with the
	 * effective [-l user] [port] host (build_argv), as for the node template.
	 * Built only when there are device targets; interactive mode (no command)
	 * is node-only in v1, so a devices-with-no-command run fails loud.
	 */
	if (dtargets.len > 0)
	{
		if (argc == 0)
		{
			print_error("device targets (-d/-D/-A) require a command; "
			    "interactive mode is node-only\n");
			exit(1);
		}
		push_device_argv(inv, device_rsh);
		if (device_opts != NULL && *device_opts != '\0')
		{
			char	*copy, *t, *save;

			if ((copy = strdup(device_opts)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			for (t = strtok_r(copy, " \t", &save); t != NULL;
			     t = strtok_r(NULL, " \t", &save))
				push_device_argv(inv, t);
			free(copy);
		}
		push_device_argv(inv, NULL);		/* host slot: engine fills it */
		for (i = 0; i < argc; i++)
			push_device_argv(inv, argv[i]);
	}

	debug_msg("remote_argv = ");
	for (i = 0; i < inv->remote_argc; i++)
		debug_msg("%s ",
		    (inv->remote_argv[i] ? inv->remote_argv[i] : "(NULL)"));
	debug_msg("\nremote_argc = %d\n", inv->remote_argc);

	/* Hand the assembled target lists to the engine's collective loader:
	 * node targets as collective_arg, device targets as device_collective_arg
	 * (loaded with the device class).  Either may be NULL (empty). */
	inv->collective_arg = targets.buf;
	inv->device_collective_arg = dtargets.buf;

	free(nflag);
	free(Nflag);
	free(dflag);
	free(Dflag);
	free(Oflag);
	free(drflag);
	free(dgpath_default);	/* NULL unless the device default path was built */
	free(ngpath_default);	/* NULL unless the default path was built */
	free(lflag);
	free(oflag);
	free(rflag);
	free(Sflag);
	free(Cflag);
	free(Fflag);		/* NULL once transferred to inv->output_path */
	free(logflag);		/* NULL once transferred to inv->log_path */
	free(Eflag);
	free(env_keep);
	env_keep = NULL;
}
