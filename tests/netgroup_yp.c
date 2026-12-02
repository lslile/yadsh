/*
 * Behaviour test for `dsh.pssp -Y domain' netgroup routing in resolv.c.
 *
 * resolv_netgroup() picks its resolver from __ypdomain (set by -Y):
 *   - no -Y, or -Y naming the host's bound domain -> the default path
 *     (setnetgrent/getnetgrent, the host's bound domain);
 *   - -Y naming a different (foreign) domain -> an explicit yp_match() walk of
 *     the `netgroup' map in that domain, following nested netgroups.
 *
 * Neither real NIS nor a real bound domain is available (or wanted) in a unit
 * test, so we stub yp_match(), getdomainname() and the netgroup calls with
 * strong definitions that glibc's ELF interposition lets override libc/libnsl,
 * then drive resolv_netgroup() and check which path ran and what it returned.
 * Built only where glibc and the yp path both apply (NETGROUP_YP_TEST).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netdb.h>
#include <rpcsvc/ypclnt.h>

extern char  *__ypdomain;
extern char **resolv_netgroup(char *name);

/* ---- controllable bound domain (stub for getdomainname) ---- */
static const char *test_bound = "bound.example";

int
getdomainname(char *name, size_t len)
{
	if (name == NULL || len == 0)
		return -1;
	strncpy(name, test_bound, len - 1);
	name[len - 1] = '\0';
	return 0;
}

/* ---- yp_match() stub: a tiny netgroup map; records that it was reached ---- */
static int yp_called;

static const struct { const char *key; const char *val; } ngmap[] = {
	{ "grp",    "(hostA,user1,dom) (,useronly,) nested" },
	/* 'grp' back-reference exercises the cycle guard; must not loop. */
	{ "nested", "(hostB,,) grp" },
	{ NULL, NULL }
};

int
yp_match(const char *indomain, const char *inmap, const char *inkey,
	 int inkeylen, char **outval, int *outvallen)
{
	int	i;

	(void)indomain;
	yp_called = 1;
	if (strcmp(inmap, "netgroup") != 0)
		return YPERR_MAP;
	for (i = 0; ngmap[i].key != NULL; i++) {
		if ((int)strlen(ngmap[i].key) == inkeylen &&
		    strncmp(ngmap[i].key, inkey, (size_t)inkeylen) == 0) {
			size_t	n = strlen(ngmap[i].val);
			char	*v = malloc(n + 1);

			if (v == NULL)
				return YPERR_RESRC;
			memcpy(v, ngmap[i].val, n + 1);
			*outval = v;
			*outvallen = (int)n;
			return 0;
		}
	}
	return YPERR_KEY;
}

/* ---- getnetgrent() stub for the default/cross-check path ---- */
static int ng_idx;

int setnetgrent(const char *ng) { (void)ng; ng_idx = 0; return 1; }
void endnetgrent(void) { }

int
getnetgrent(char **hostp, char **userp, char **domainp)
{
	static const char *hosts[] = { "defaulthost" };

	if (ng_idx >= (int)(sizeof(hosts) / sizeof(hosts[0])))
		return 0;
	*hostp   = (char *)hosts[ng_idx];
	*userp   = NULL;
	*domainp = NULL;
	ng_idx++;
	return 1;
}

static int
count(char **v)
{
	int	n = 0;

	if (v == NULL)
		return 0;
	while (v[n] != NULL)
		n++;
	return n;
}

int
main(void)
{
	char	 grp[] = "@grp";
	char	**r;

	/*
	 * Scenario 1: a foreign -Y domain -> the yp_match() walk.  Expect the
	 * two real hosts (hostA, hostB) in order; the user-only triple is
	 * skipped and the nested 'grp' back-reference does not loop.
	 */
	__ypdomain = (char *)"other.example";
	yp_called = 0;
	r = resolv_netgroup(grp);
	if (!yp_called) {
		fprintf(stderr, "FAIL: foreign -Y did not use yp_match\n");
		return 1;
	}
	if (count(r) != 2 ||
	    strcmp(r[0], "hostA") != 0 || strcmp(r[1], "hostB") != 0) {
		fprintf(stderr, "FAIL: foreign expand got %d host(s): [%s] [%s]\n",
			count(r), count(r) > 0 ? r[0] : "-",
			count(r) > 1 ? r[1] : "-");
		return 1;
	}

	/*
	 * Scenario 2: -Y naming the bound domain -> cross-check -> default path
	 * (getnetgrent), never yp_match().
	 */
	__ypdomain = (char *)"bound.example";
	yp_called = 0;
	r = resolv_netgroup(grp);
	if (yp_called) {
		fprintf(stderr, "FAIL: -Y naming the bound domain used yp_match\n");
		return 1;
	}
	if (count(r) != 1 || strcmp(r[0], "defaulthost") != 0) {
		fprintf(stderr, "FAIL: cross-check path got %d host(s)\n", count(r));
		return 1;
	}

	/* Scenario 3: no -Y -> default path, never yp_match(). */
	__ypdomain = NULL;
	yp_called = 0;
	r = resolv_netgroup(grp);
	if (yp_called) {
		fprintf(stderr, "FAIL: absent -Y used yp_match\n");
		return 1;
	}
	if (count(r) != 1 || strcmp(r[0], "defaulthost") != 0) {
		fprintf(stderr, "FAIL: default path got %d host(s)\n", count(r));
		return 1;
	}

	printf("PASS: -Y routes foreign via yp_match, bound/absent via getnetgrent\n");
	return 0;
}
