/*
 * Regression test for the netgroup null-host segfault.
 *
 * resolv_netgroup() collects the host field of each (host, user, domain)
 * netgroup triple.  Any field may be NULL (a wildcard): a user netgroup such
 * as `(,lile,)' yields host == NULL, and the old code called strdup(NULL) on
 * it and crashed (SIGSEGV).  getnetgrent() reads from nsswitch (NIS/LDAP), so
 * it cannot be driven from a shell test; instead we stub the three netgroup
 * libc calls here (strong definitions in the executable override glibc's) and
 * feed resolv_netgroup() a scripted mix of null-, empty- and real-host
 * triples.
 *
 * Built against the fixed resolv.c this exits 0; built against the old,
 * unguarded resolv.c it segfaults on the first null-host triple -- so it is a
 * true regression guard, not a restatement of the fix.
 */
#include <stdio.h>
#include <string.h>
#include <netdb.h>

extern char **resolv_netgroup(char *name);

/* Scripted triples for the stubbed getnetgrent(). */
static const char *t_host[]   = { NULL, "",   "realhost1", "realhost2" };
static const char *t_user[]   = { "u1", "u2", NULL,        "u4"        };
static const char *t_domain[] = { NULL, NULL, NULL,        NULL        };
static int t_idx;
static int t_count;

int setnetgrent(const char *netgroup) { (void)netgroup; t_idx = 0; return 1; }
void endnetgrent(void) { }

int getnetgrent(char **restrict hostp, char **restrict userp,
		char **restrict domainp)
{
	if (t_idx >= t_count)
		return 0;
	*hostp   = (char *)t_host[t_idx];
	*userp   = (char *)t_user[t_idx];
	*domainp = (char *)t_domain[t_idx];
	t_idx++;
	return 1;
}

int
main(void)
{
	char   mixed[]  = "@mixed";
	char   allnull[] = "@allnull";
	char **r;
	int    n;

	/*
	 * Scenario A: null- and empty-host triples interleaved with two real
	 * hosts.  Expect exactly the two real hosts, in order; the user-only
	 * triples contribute nothing (and must not crash).
	 */
	t_count = 4;
	r = resolv_netgroup(mixed);
	if (r == NULL) {
		fprintf(stderr, "FAIL: expected 2 hosts, got NULL\n");
		return 1;
	}
	for (n = 0; r[n] != NULL; n++)
		;
	if (n != 2 ||
	    strcmp(r[0], "realhost1") != 0 ||
	    strcmp(r[1], "realhost2") != 0) {
		fprintf(stderr, "FAIL: got %d host(s): [%s] [%s]\n",
			n, n > 0 ? r[0] : "-", n > 1 ? r[1] : "-");
		return 1;
	}

	/*
	 * Scenario B: every triple has a null or empty host (a pure user
	 * netgroup, like the real `@users' = (,lile,)).  Expect an empty
	 * result (NULL), no crash -- the user field is never used as a host.
	 */
	t_count = 2;
	r = resolv_netgroup(allnull);
	if (r != NULL) {
		fprintf(stderr, "FAIL: expected NULL for an all-null-host "
			"netgroup, got a non-empty collective\n");
		return 1;
	}

	printf("PASS: resolv_netgroup skips null/empty-host triples\n");
	return 0;
}
