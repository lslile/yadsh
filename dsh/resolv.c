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

#include "includes.h"

/*
 * The NIS (yp) domain requested with the PSSP `-Y domain' flag, or NULL when
 * -Y was not given.  Defined here, not in the parser, so it links into every
 * dialect: only the PSSP parser ever sets it, which is what keeps the
 * foreign-domain path below inert for dialects (DSM) that never do.
 */
char *__ypdomain = (char *)NULL;

/*
 * True when `dom' is a NIS domain other than the host's bound default.  A -Y
 * that names the bound domain is a no-op -- the default resolver already uses
 * it -- so we fall back to getnetgrent() rather than an explicit (and possibly
 * unbound) foreign lookup.  A host with no bound domain treats any -Y as
 * foreign.
 */
static int
ypdomain_is_foreign(const char *dom)
{
	char	bound[256];

	if (dom == (char *)NULL || *dom == '\0')
		return 0;
	if (getdomainname(bound, sizeof(bound)) != 0)
		return 1;
	bound[sizeof(bound) - 1] = '\0';
	if (bound[0] == '\0' || strcmp(bound, "(none)") == 0)
		return 1;
	return strcmp(dom, bound) != 0;
}

#if defined(HAVE_YP)
#include <rpcsvc/ypclnt.h>

/* Grow *listp (a NULL-terminated vector) by one host; 0 on success, -1 OOM. */
static int
yp_append_host(char ***listp, int *np, const char *host)
{
	char	**tmp,
		 *dup;

	if ((dup = strdup(host)) == (char *)NULL)
		return -1;
	tmp = (char **)realloc(*listp, sizeof(char *) * (*np + 2));
	if (tmp == (char **)NULL)
	{
		free(dup);
		return -1;
	}
	*listp = tmp;
	tmp[*np] = dup;
	(*np)++;
	tmp[*np] = (char *)NULL;
	return 0;
}

/* Cycle guard: the netgroup names already expanded on this resolution. */
struct yp_seen {
	char	**names;
	int	  n;
};

static int
yp_seen_has(struct yp_seen *s, const char *name)
{
	int	i;

	for (i = 0; i < s->n; i++)
		if (strcmp(s->names[i], name) == 0)
			return 1;
	return 0;
}

static int
yp_seen_add(struct yp_seen *s, const char *name)
{
	char	**tmp,
		 *dup;

	if ((dup = strdup(name)) == (char *)NULL)
		return -1;
	tmp = (char **)realloc(s->names, sizeof(char *) * (s->n + 1));
	if (tmp == (char **)NULL)
	{
		free(dup);
		return -1;
	}
	s->names = tmp;
	tmp[s->n] = dup;
	s->n++;
	return 0;
}

static void
yp_seen_free(struct yp_seen *s)
{
	int	i;

	for (i = 0; i < s->n; i++)
		free(s->names[i]);
	free(s->names);
	s->names = (char **)NULL;
	s->n = 0;
}

/* Trim leading/trailing blanks in place; return the (possibly advanced) start. */
static char *
yp_trim(char *s)
{
	char	*end;

	while (*s != '\0' && isspace((unsigned char)*s))
		s++;
	if (*s == '\0')
		return s;
	end = s + strlen(s) - 1;
	while (end > s && isspace((unsigned char)*end))
		*end-- = '\0';
	return s;
}

/*
 * Expand netgroup `group' in NIS domain `domain' via yp_match() on the
 * `netgroup' map, collecting the host field of each (host, user, domain) triple
 * and recursing into nested netgroup references.  getnetgrent() cannot do this:
 * it resolves only the host's bound domain.  Cycles and repeats are guarded by
 * `seen'.  Returns 0, or -1 on allocation failure.
 */
static int
yp_expand(const char *domain, const char *group,
	  char ***listp, int *np, struct yp_seen *seen)
{
	char	*val = (char *)NULL,
		*buf,
		*p;
	int	 vlen = 0,
		 rc;

	if (yp_seen_has(seen, group))
		return 0;
	if (yp_seen_add(seen, group) != 0)
		return -1;

	rc = yp_match(domain, "netgroup", group, (int)strlen(group),
	    &val, &vlen);
	if (rc == YPERR_KEY)
		return 0;	/* no such netgroup in this domain: no hosts */
	if (rc != 0)
	{
		/*
		 * An operational failure (unbound or unknown domain, no
		 * server, missing map, RPC error) must NOT masquerade as an
		 * empty netgroup: that would silently run the command on only
		 * part of the intended collective.  Fail the whole invocation,
		 * including when the failure is in a nested netgroup.
		 */
		fprintf(stderr, "dsh: -Y %s: NIS lookup of netgroup @%s "
		    "failed: %s\n", domain, group, yperr_string(rc));
		exit(1);
	}
	if (val == (char *)NULL)
		return 0;	/* no value: nothing to add */

	/*
	 * Copy the map value into a NUL-terminated working buffer: yp_match()'s
	 * value may carry a trailing newline and is not guaranteed NUL-safe for
	 * the string parsing below.
	 */
	if (vlen < 0)
		vlen = 0;
	if ((buf = (char *)malloc((size_t)vlen + 1)) == (char *)NULL)
	{
		free(val);
		return -1;
	}
	memcpy(buf, val, (size_t)vlen);
	buf[vlen] = '\0';
	free(val);

	for (p = buf; *p != '\0'; )
	{
		while (*p != '\0' && isspace((unsigned char)*p))
			p++;
		if (*p == '\0')
			break;

		if (*p == '(')
		{
			char	*end,
				*host,
				*comma;

			if ((end = strchr(p, ')')) == (char *)NULL)
				break;			/* malformed line */
			*end = '\0';
			host = p + 1;
			if ((comma = strchr(host, ',')) != (char *)NULL)
				*comma = '\0';		/* host is field 1 only */
			host = yp_trim(host);
			if (*host != '\0' &&
			    yp_append_host(listp, np, host) != 0)
			{
				free(buf);
				return -1;
			}
			p = end + 1;
		}
		else
		{
			/* A bare token is a nested netgroup reference. */
			char	*start = p,
				 save;

			while (*p != '\0' && *p != '(' &&
			    !isspace((unsigned char)*p))
				p++;
			save = *p;
			*p = '\0';
			rc = yp_expand(domain, start, listp, np, seen);
			*p = save;
			if (rc != 0)
			{
				free(buf);
				return -1;
			}
		}
	}

	free(buf);
	return 0;
}
#endif /* HAVE_YP */

char *
resolv_host(char *name, int family)
{
	static char		 canon[NI_MAXHOST];
	struct addrinfo		 hints,
				*res;
	int			 rc;

	if (!name || *name == '\0' || *name == '@')
		return (char *)NULL;

	/*
	 * T23: resolve with getaddrinfo() so IPv4 and IPv6 literals and A/AAAA
	 * names all work, and so -4/-6 can force a family.  family is AF_UNSPEC
	 * (accept whichever address exists -- the system's own preference, via
	 * gai.conf, still orders what ssh later picks), AF_INET (-4), or
	 * AF_INET6 (-6).  A forced family with no matching address makes
	 * getaddrinfo fail, so this returns NULL and the caller reports it
	 * fail-loud as an unknown host, exactly as before.  AI_CANONNAME keeps
	 * the old gethostbyname() behaviour of connecting by the canonical name;
	 * a numeric literal is returned unchanged with no DNS query.
	 */
	memset((char *)&hints, '\0', sizeof(hints));
	hints.ai_family = family;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_CANONNAME;

	if ((rc = getaddrinfo(name, (const char *)NULL, &hints, &res)) != 0)
		return (char *)NULL;

	if (res->ai_canonname != (char *)NULL)
		snprintf(canon, sizeof(canon), "%s", res->ai_canonname);
	else
		snprintf(canon, sizeof(canon), "%s", name);

	freeaddrinfo(res);
	return canon;
}

char **
resolv_netgroup(char *name)
{
	static char **netgroup = (char **)NULL;
	char	 *group = (char *)NULL,
		 *host,
		 *user,
		 *domain;
	int	  i = 0;

	if (!name || *name == '\0')
		return (char **)NULL;

	if (netgroup) {
		char **ptr = netgroup;
		while(*ptr)
		{
			free(*ptr);
			*ptr = NULL;
			ptr++;
		}
		free(netgroup);
		netgroup = (char **)NULL;
	}

	if (*name == '@')
		group = strdup((name + 1));
	else
		group = strdup(name);
	if (group == (char *)NULL)
		return (char **)NULL;

	/*
	 * -Y: when a foreign NIS domain is requested (one other than the host's
	 * bound default), resolve the netgroup directly in that domain via the
	 * yp client.  getnetgrent() only ever reads the bound domain, so it
	 * cannot reach a foreign one.  A -Y that names the bound domain is not
	 * foreign and falls through to the default path below.
	 */
	if (ypdomain_is_foreign(__ypdomain))
	{
#if defined(HAVE_YP)
		struct yp_seen	seen = { (char **)NULL, 0 };
		int		np = 0,
				rc;

		rc = yp_expand(__ypdomain, group, &netgroup, &np, &seen);
		yp_seen_free(&seen);
		free(group);
		if (rc != 0)
		{
			/*
			 * Allocation failure mid-expansion: do not return a
			 * partial collective (operational NIS errors already
			 * exited inside yp_expand()).  Drop the partial and
			 * fail the invocation.
			 */
			if (netgroup != (char **)NULL)
			{
				char **ptr = netgroup;
				while (*ptr)
				{
					free(*ptr);
					ptr++;
				}
				free(netgroup);
				netgroup = (char **)NULL;
			}
			fprintf(stderr, "dsh: out of memory resolving a "
			    "foreign-domain netgroup\n");
			exit(1);
		}
		return netgroup;
#else
		/*
		 * Keep resolv.c dependent on libc only (it is linked straight
		 * into the netgroup unit tests), so report via fprintf rather
		 * than the print_error() helper.
		 */
		fprintf(stderr, "dsh: -Y %s: NIS/yp client support was not "
		    "built into this dsh; cannot resolve @%s in a foreign NIS "
		    "domain\n", __ypdomain, group);
		free(group);
		/* Do not run on a partial collective: fail the invocation. */
		exit(1);
#endif /* HAVE_YP */
	}

	setnetgrent(group);
	while (getnetgrent(&host, &user, &domain))
	{
		char **tmp;

		/*
		 * A netgroup triple is (host, user, domain) and any field
		 * may be NULL (a wildcard) or empty.  We collect the host
		 * only -- the user field is an access-control predicate, not
		 * a hostname -- so skip any triple that carries no host.
		 * strdup(NULL) would otherwise crash (SIGSEGV).
		 */
		if (host == NULL || *host == '\0')
			continue;

		tmp = (char **)malloc(sizeof(char *) * (i + 2));
		if (netgroup)
		{
			memcpy(tmp, netgroup, sizeof(char *) * i);
			free(netgroup);
			netgroup = (char **)NULL;
		}
		netgroup = tmp;
		netgroup[i++] = strdup(host);
		netgroup[i] = (char *)NULL;
	}
	endnetgrent();

	free(group);
	group = (char *)NULL;

	return netgroup;

}
