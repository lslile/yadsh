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
 * Dialect-neutral target-list helpers shared by the dsh parsers.  See
 * targetlist.h for the contract.  These were factored out of parse_dsm.c and
 * parse_csm.c (originally duplicated); keeping one copy means a fix such as the
 * noderange overflow guard below reaches every dialect at once.
 */

#include "includes.h"
#include "targetlist.h"

#include <dirent.h>

#define NODERANGE_CAP	100000		/* guard against runaway [1-N] blowups */

/*
 * Return the basename (final path component) of prog: a pointer into prog just
 * past its last '/', or prog itself if it has none.  A reentrant, non-mutating
 * stand-in for libgen basename(3) (which may rewrite its argument).  prog must
 * be non-NULL.
 */
static const char *
prog_base(const char *prog)
{
	const char	*slash = strrchr(prog, '/');

	return (slash != (const char *)NULL) ? slash + 1 : prog;
}

int
prog_is_ssh(const char *prog)
{
	return (prog != (const char *)NULL
	    && strcmp(prog_base(prog), "ssh") == 0);
}

int
prog_is_scp(const char *prog)
{
	return (prog != (const char *)NULL
	    && strcmp(prog_base(prog), "scp") == 0);
}

int
prog_is_rsync(const char *prog)
{
	return (prog != (const char *)NULL
	    && strstr(prog_base(prog), "rsync") != (const char *)NULL);
}

void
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

char *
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

int
valid_syntax(const char *s)
{
	return strcmp(s, "csh") == 0 || strcmp(s, "tcsh") == 0 ||
	    strcmp(s, "ksh") == 0 || strcmp(s, "sh") == 0;
}

void
expand_token(struct strbuf *sb, const char *token)
{
	const char	*lb = strchr(token, '[');
	const char	*rb = lb ? strchr(lb, ']') : NULL;
	size_t		 prelen;
	const char	*suffix;
	char		*spec, *item, *save;
	char		 name[1024];

	/*
	 * T23: a bracketed span whose content holds a ':' is an IPv6 literal
	 * ([addr], [addr]:port, or user@[addr]:port), not a prefix[lo-hi] node
	 * range (range content is digits, dashes and commas, never a colon).  Add
	 * the whole token verbatim; collective_add_member strips the brackets and
	 * splits any user/port.  A bracket without a colon inside is a node range
	 * and falls through to the expansion below, unchanged.
	 */
	if (lb != NULL && rb != NULL && rb > lb
	    && memchr(lb + 1, ':', (size_t)(rb - lb - 1)) != (void *)NULL)
	{
		sb_add(sb, token);
		return;
	}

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

void
add_plain_tokens(struct strbuf *sb, const char *str, int stop_at_comment)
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

int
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
		add_plain_tokens(sb, line, 1);		/* '#' ends the line */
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

void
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

void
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

void
read_list_file(struct strbuf *sb, const char *path, const char *what)
{
	if (read_group_file(sb, path) != 0)
	{
		print_error("cannot open %s file %s: %s\n", what, path,
		    strerror(errno));
		exit(1);
	}
}

char *
default_group_path(const char *subdir, const char *compiled_default)
{
	const char	*xdg = getenv("XDG_CONFIG_HOME");
	const char	*home = getenv("HOME");
	char		*user = (char *)NULL;
	char		*path;
	size_t		 n;

	if (xdg != (const char *)NULL && xdg[0] == '/')
	{
		n = strlen(xdg) + strlen("/yadsh/") + strlen(subdir) + 1;
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/yadsh/%s", xdg, subdir);
	}
	else if (home != (const char *)NULL && home[0] == '/')
	{
		n = strlen(home) + strlen("/.config/yadsh/") + strlen(subdir) + 1;
		if ((user = (char *)malloc(n)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(user, n, "%s/.config/yadsh/%s", home, subdir);
	}

	if (user == (char *)NULL)
	{
		if ((path = strdup(compiled_default)) == (char *)NULL)
		{
			perror("strdup");
			exit(1);
		}
		return path;
	}

	n = strlen(user) + 1 + strlen(compiled_default) + 1;
	if ((path = (char *)malloc(n)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(path, n, "%s:%s", user, compiled_default);
	free(user);
	return path;
}
