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

#include <poll.h>

#include "context.h"
#include "invocation.h"
#include "print.h"

/*
 * The compiled-in directory helper programs live in.  Injected at make time
 * via AM_CPPFLAGS (-DYADSH_CONTEXT_PATH_DEFAULT='"$(libexecdir)/yadsh/context"')
 * so $(libexecdir) expands under the configured --prefix/--libexecdir rather
 * than freezing at configure time.  The fallback matters only for an ad hoc
 * compile that does not define it.
 */
#ifndef YADSH_CONTEXT_PATH_DEFAULT
#define YADSH_CONTEXT_PATH_DEFAULT "/usr/local/libexec/yadsh/context"
#endif

/* Protocol version this dsh speaks to helpers. */
#define CONTEXT_API		1

/* Default helper resolution timeout (seconds); DSH_CONTEXT_TIMEOUT overrides.
 * This bounds a wedged helper and is independent of -t (the remote command). */
#define CONTEXT_TIMEOUT_DFLT	60

/* One accumulated (context, op) batch of selectors. */
struct ctx_batch {
	char		 *name;
	int		  op;
	char		**sel;
	size_t		  nsel;
	struct ctx_batch *next;
};

static struct ctx_batch	*batches;

/* Names whose api= has been negotiated this run (resolve once, reuse). */
static char		**negotiated;
static size_t		  nnegotiated;

/* A single introspection request (a CONTEXT:help / :version / :capabilities
 * target), recorded by the parser and run in place of resolving targets. */
static char		 *intro_name;
static char		 *intro_verb;
static char		 *intro_cluster;

static const char *
context_path(void)
{
	const char	*p = getenv("YADSH_CONTEXT_PATH");

	/*
	 * An env override lets a non-root user point dsh at their own helper
	 * directory (and lets the test suite use a fixture dir).  It is IGNORED
	 * when dsh runs as root: a root dsh must only ever exec from the compiled
	 * trusted path, so no environment can redirect a privileged run.  Either
	 * way the per-run trust checks (root- or owner-owned, not writable by
	 * others) still gate whatever directory is used.
	 */
	if (p != (const char *)NULL && *p != '\0' && geteuid() != 0)
		return p;
	return YADSH_CONTEXT_PATH_DEFAULT;
}

static int
context_timeout(void)
{
	const char	*e = getenv("DSH_CONTEXT_TIMEOUT");
	int		 v;

	if (e != (const char *)NULL && parse_nonneg_int(e, &v) == 0)
		return v;
	return CONTEXT_TIMEOUT_DFLT;
}

void
context_add(const char *name, size_t namelen, int op, const char *selector)
{
	struct ctx_batch	*b;
	char			**grown;

	for (b = batches; b != (struct ctx_batch *)NULL; b = b->next)
		if (b->op == op && strncmp(b->name, name, namelen) == 0
		    && b->name[namelen] == '\0')
			break;

	if (b == (struct ctx_batch *)NULL)
	{
		if ((b = (struct ctx_batch *)malloc(sizeof(*b)))
		    == (struct ctx_batch *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		if ((b->name = (char *)malloc(namelen + 1)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		memcpy(b->name, name, namelen);
		b->name[namelen] = '\0';
		b->op = op;
		b->sel = (char **)NULL;
		b->nsel = 0;
		b->next = batches;
		batches = b;
	}

	if ((grown = (char **)realloc(b->sel, (b->nsel + 1) * sizeof(*grown)))
	    == (char **)NULL)
	{
		perror("realloc");
		exit(1);
	}
	b->sel = grown;
	if ((b->sel[b->nsel] = strdup(selector)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	b->nsel++;
}

int
context_pending(void)
{
	return batches != (struct ctx_batch *)NULL;
}

void
context_free(void)
{
	struct ctx_batch	*b, *nb;
	size_t			 i;

	for (b = batches; b != (struct ctx_batch *)NULL; b = nb)
	{
		nb = b->next;
		for (i = 0; i < b->nsel; i++)
			free(b->sel[i]);
		free(b->sel);
		free(b->name);
		free(b);
	}
	batches = (struct ctx_batch *)NULL;
	for (i = 0; i < nnegotiated; i++)
		free(negotiated[i]);
	free(negotiated);
	negotiated = (char **)NULL;
	nnegotiated = 0;
	free(intro_name);
	free(intro_verb);
	free(intro_cluster);
	intro_name = intro_verb = intro_cluster = (char *)NULL;
}

/*
 * A context name becomes a path element, so restrict it hard: a non-empty run
 * of [A-Za-z0-9._-] that is not "." or "..".  This blocks "/", "..", NUL and
 * anything else that could escape the trusted directory.
 */
static int
name_ok(const char *name)
{
	const char	*c;

	if (name[0] == '\0')
		return 0;
	if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return 0;
	for (c = name; *c != '\0'; c++)
		if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z')
		    || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_'
		    || *c == '-'))
			return 0;
	return 1;
}

/*
 * A helper is executed only from the trusted directory, and only if that
 * directory and the helper file cannot be tampered with by a third party: each
 * must be owned by root or by the user running dsh, and not group/world-
 * writable, and the helper must be a regular, executable file.  dsh is
 * frequently run as root on a management node, so a root run requires root
 * ownership (geteuid() is 0, so the "root or self" test is root-only) -- exec'ing
 * anything a non-root user could replace would be an escalation.  A non-root run
 * also accepts a helper the invoking user owns, which is safe (they could run it
 * directly anyway).  Any failure is fatal (fail-loud), never a quiet skip.
 */
static int
owner_ok(uid_t owner)
{
	return owner == 0 || owner == geteuid();
}

static void
trust_or_die(const char *dir, const char *path, const char *name)
{
	struct stat	st;

	if (lstat(dir, &st) != 0)
	{
		print_error("context %s: cannot stat helper directory %s: %s\n",
		    name, dir, strerror(errno));
		exit(1);
	}
	if (!S_ISDIR(st.st_mode) || !owner_ok(st.st_uid)
	    || (st.st_mode & (S_IWGRP | S_IWOTH)) != 0)
	{
		print_error("context %s: helper directory %s must be a "
		    "directory owned by root or you and not group- or "
		    "world-writable\n", name, dir);
		exit(1);
	}
	if (lstat(path, &st) != 0)
	{
		print_error("context %s: no helper %s: %s\n",
		    name, path, strerror(errno));
		exit(1);
	}
	if (!S_ISREG(st.st_mode))
	{
		print_error("context %s: helper %s is not a regular file\n",
		    name, path);
		exit(1);
	}
	if (!owner_ok(st.st_uid) || (st.st_mode & (S_IWGRP | S_IWOTH)) != 0)
	{
		print_error("context %s: helper %s must be owned by root or you "
		    "and not group- or world-writable\n", name, path);
		exit(1);
	}
	if ((st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0)
	{
		print_error("context %s: helper %s is not executable\n",
		    name, path);
		exit(1);
	}
}

/*
 * Build the sanitized environment the helper runs with.  dsh may run as root,
 * so the helper gets a known-safe PATH and only the few variables it needs:
 * HOME and XDG_CONFIG_HOME so it can find the user's own config/credentials,
 * LANG for message locale, and YADSH_CONTEXT_API so it can refuse a dsh whose
 * protocol it does not speak.  Everything else is dropped.  Returns a malloc'd,
 * NULL-terminated envp whose strings are malloc'd too (freed after the exec in
 * the parent; the child replaces its image).
 */
static char **
build_env(const char *name)
{
	static const char *const pass[] = { "HOME", "XDG_CONFIG_HOME", "LANG" };
	char		**envp;
	size_t		  n = 0, i;
	char		  api[32];

	/* worst case: PATH + api + name + one per passed var + NULL */
	if ((envp = (char **)malloc((3 + (sizeof(pass) / sizeof(pass[0])) + 1)
	    * sizeof(*envp))) == (char **)NULL)
	{
		perror("malloc");
		exit(1);
	}
	if ((envp[n++] = strdup("PATH=/usr/local/bin:/usr/bin:/bin"))
	    == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	snprintf(api, sizeof(api), "YADSH_CONTEXT_API=%d", CONTEXT_API);
	if ((envp[n++] = strdup(api)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	/* The helper's self-name: dsh execs it via fexecve, so the kernel makes
	 * the script's argv[0] /proc/self/fd/N (a bare fd number) -- useless for
	 * the helper's own messages.  Hand it the real context name instead. */
	if (name != (const char *)NULL && *name != '\0')
	{
		size_t	 len = strlen("YADSH_CONTEXT_NAME=") + strlen(name) + 1;
		char	*kv;

		if ((kv = (char *)malloc(len)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(kv, len, "YADSH_CONTEXT_NAME=%s", name);
		envp[n++] = kv;
	}
	for (i = 0; i < sizeof(pass) / sizeof(pass[0]); i++)
	{
		const char	*v = getenv(pass[i]);
		size_t		 len;
		char		*kv;

		if (v == (const char *)NULL)
			continue;
		len = strlen(pass[i]) + 1 + strlen(v) + 1;
		if ((kv = (char *)malloc(len)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(kv, len, "%s=%s", pass[i], v);
		envp[n++] = kv;
	}
	envp[n] = (char *)NULL;
	return envp;
}

static void
free_env(char **envp)
{
	size_t	i;

	for (i = 0; envp[i] != (char *)NULL; i++)
		free(envp[i]);
	free(envp);
}

/*
 * Run `path op`, feeding `input` (may be empty) on its stdin and capturing its
 * stdout into a malloc'd, NUL-terminated buffer returned through *out.  stdin
 * comes from a temp file, never a pipe, so however much the helper writes to
 * stdout it can never deadlock against an unread stdin.  stderr is inherited so
 * a helper's own diagnostics reach the user live.  Reading is bounded by the
 * resolution timeout; a helper that overruns it is killed.  Returns the exit
 * status (0 on clean exit), or -1 if it could not be run / was killed, with a
 * diagnostic already printed.  name is for messages only.
 */
static int
run_helper(const char *name, const char *path, const char *op,
    const char *input, char **out)
{
	char		**envp;
	char		 *buf = (char *)NULL, *argv[3];
	size_t		  cap = 0, len = 0;
	FILE		 *in;
	struct stat	  est;
	int		  pfd[2], infd, execfd, status = 0, killed = 0, timeout;
	int		  io_failed = 0, io_errno = 0, reap_failed = 0;
	pid_t		  pid;
	time_t		  deadline;

	*out = (char *)NULL;

	/* stdin from a temp file (auto-removed on close): no stdin deadlock. */
	if ((in = tmpfile()) == (FILE *)NULL)
	{
		print_error("context %s: cannot create a temp file: %s\n",
		    name, strerror(errno));
		return -1;
	}
	if (input != (const char *)NULL && *input != '\0'
	    && fwrite(input, 1, strlen(input), in) != strlen(input))
	{
		print_error("context %s: cannot stage selectors: %s\n",
		    name, strerror(errno));
		fclose(in);
		return -1;
	}
	fflush(in);
	rewind(in);
	infd = fileno(in);

	if (pipe(pfd) != 0)
	{
		print_error("context %s: pipe: %s\n", name, strerror(errno));
		fclose(in);
		return -1;
	}

	/*
	 * Open the helper itself and verify the opened inode, not just a path
	 * that could be swapped between the check and the exec.  O_NOFOLLOW
	 * refuses a symlink at the final component, and fstat re-checks owner and
	 * mode on the exact descriptor the child execs via fexecve -- so the file
	 * dsh runs is provably the one it trusted.  (The directory was checked by
	 * trust_or_die; an ancestor-rename race needs a writable ancestor, which
	 * the trusted install does not have.)
	 */
	/* Not O_CLOEXEC: fexecve() of a #! script runs the interpreter, which on a
	 * kernel without execveat() (so glibc uses /proc/self/fd/N) must still be
	 * able to read this descriptor -- close-on-exec would pull it out from
	 * under the interpreter.  The parent closes it right after fork; the leak
	 * is one read-only handle to the helper's own file in the helper. */
	if ((execfd = open(path, O_RDONLY | O_NOFOLLOW)) < 0)
	{
		print_error("context %s: cannot open helper %s: %s\n",
		    name, path, strerror(errno));
		fclose(in);
		return -1;
	}
	if (fstat(execfd, &est) != 0 || !S_ISREG(est.st_mode)
	    || !owner_ok(est.st_uid) || (est.st_mode & (S_IWGRP | S_IWOTH)) != 0
	    || (est.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0)
	{
		print_error("context %s: helper %s failed its trust re-check\n",
		    name, path);
		close(execfd);
		fclose(in);
		return -1;
	}

	envp = build_env(name);
	argv[0] = (char *)path;
	argv[1] = (char *)op;
	argv[2] = (char *)NULL;

	if ((pid = fork()) < 0)
	{
		print_error("context %s: fork: %s\n", name, strerror(errno));
		close(execfd);
		close(pfd[0]);
		close(pfd[1]);
		fclose(in);
		free_env(envp);
		return -1;
	}
	if (pid == 0)
	{
		/* Child: async-signal-safe calls only before exec. */
		dup2(infd, STDIN_FILENO);
		dup2(pfd[1], STDOUT_FILENO);
		if (pfd[0] > STDERR_FILENO)
			close(pfd[0]);
		if (pfd[1] > STDERR_FILENO)
			close(pfd[1]);
		if (infd > STDERR_FILENO)
			close(infd);
		/*
		 * Exec the verified descriptor.  Where fexecve exists (every
		 * supported platform) there is NO execve(path) fallback: falling
		 * back to the path would run whatever the name resolves to now,
		 * undoing the inode check.  Only a platform that lacks fexecve
		 * uses execve(path), where it is the sole option.
		 */
#ifdef HAVE_FEXECVE
		fexecve(execfd, argv, envp);
#else
		(void)execfd;
		execve(path, argv, envp);
#endif
		_exit(127);
	}
	close(execfd);				/* parent does not need it */

	/* Parent: read stdout to EOF while honoring the resolution deadline. */
	close(pfd[1]);
	fclose(in);			/* child holds its own dup of infd */
	free_env(envp);
	timeout = context_timeout();
	deadline = (timeout > 0) ? time(NULL) + timeout : 0;

	for (;;)
	{
		struct pollfd	p;
		int		pr;
		ssize_t		r;
		char		tmp[4096];

		if (deadline && time(NULL) >= deadline)
		{
			killed = 1;
			break;
		}
		p.fd = pfd[0];
		p.events = POLLIN;
		pr = poll(&p, (nfds_t)1, 200);
		if (pr < 0)
		{
			if (errno == EINTR)
				continue;
			io_failed = 1;		/* a real poll error, not EOF */
			io_errno = errno;
			break;
		}
		if (pr == 0)
			continue;		/* tick: recheck deadline */
		r = read(pfd[0], tmp, sizeof(tmp));
		if (r < 0)
		{
			if (errno == EINTR)
				continue;
			io_failed = 1;		/* a real read error, not EOF */
			io_errno = errno;
			break;
		}
		if (r == 0)
			break;			/* EOF */
		if (len + (size_t)r + 1 > cap)
		{
			size_t	 ncap = (cap ? cap * 2 : 8192);
			char	*ng;

			while (ncap < len + (size_t)r + 1)
				ncap *= 2;
			if ((ng = (char *)realloc(buf, ncap)) == (char *)NULL)
			{
				print_error("context %s: out of memory reading "
				    "helper output\n", name);
				free(buf);
				close(pfd[0]);
				kill(pid, SIGKILL);
				waitpid(pid, &status, 0);
				return -1;
			}
			buf = ng;
			cap = ncap;
		}
		memcpy(buf + len, tmp, (size_t)r);
		len += (size_t)r;
	}
	close(pfd[0]);

	/*
	 * Reap the child, still honoring the deadline: a helper that closes
	 * stdout but then hangs must not block waitpid forever (F6).  Only a
	 * clean WNOHANG reap of our pid is success; a non-EINTR waitpid error is
	 * a failure, not a stale status=0 "clean exit" (F10).
	 */
	if (!killed && !io_failed)
	{
		for (;;)
		{
			pid_t	w = waitpid(pid, &status, WNOHANG);

			if (w == pid)
				break;			/* reaped */
			if (w < 0 && errno != EINTR)
			{
				reap_failed = 1;
				break;
			}
			if (deadline && time(NULL) >= deadline)
			{
				killed = 1;
				break;
			}
			poll((struct pollfd *)NULL, (nfds_t)0, 100);
		}
	}

	if (killed || io_failed || reap_failed)
	{
		/* Terminate if still running, then reap, and report the cause. */
		kill(pid, SIGKILL);
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		if (killed)
			print_error("context %s: helper timed out after %d "
			    "seconds\n", name, timeout);
		else if (io_failed)
			print_error("context %s: error reading helper output: "
			    "%s\n", name, strerror(io_errno));
		else
			print_error("context %s: cannot reap helper\n", name);
		free(buf);
		return -1;
	}

	if (buf == (char *)NULL)		/* no output at all */
	{
		if ((buf = (char *)malloc(1)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
	}
	buf[len] = '\0';
	*out = buf;

	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
	{
		if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
			print_error("context %s: could not execute %s\n",
			    name, path);
		else if (WIFEXITED(status))
			print_error("context %s: helper failed (exit %d)\n",
			    name, WEXITSTATUS(status));
		else
			print_error("context %s: helper killed (signal %d)\n",
			    name, WIFSIGNALED(status) ? WTERMSIG(status) : 0);
		free(buf);
		*out = (char *)NULL;
		return -1;
	}
	return 0;
}

/* Parse the helper's `capabilities` output for `api=N`; -1 if absent. */
static int
parse_api(const char *caps)
{
	const char	*p = caps;

	while (p != (const char *)NULL && *p != '\0')
	{
		if (strncmp(p, "api=", 4) == 0)
		{
			int	v;

			if (parse_nonneg_int(p + 4, &v) == 0)
				return v;
			/* value runs to end of line */
			{
				char	num[32];
				size_t	i = 0;

				for (p += 4; *p != '\0' && *p != '\n'
				    && i < sizeof(num) - 1; p++)
					num[i++] = *p;
				num[i] = '\0';
				if (parse_nonneg_int(num, &v) == 0)
					return v;
			}
			return -1;
		}
		if ((p = strchr(p, '\n')) != (const char *)NULL)
			p++;
	}
	return -1;
}

/* Negotiate `name`'s protocol version once per run; fail-loud on mismatch. */
static void
negotiate(const char *name, const char *path)
{
	char	*caps = (char *)NULL;
	char	**grown;
	int	 api;
	size_t	 i;

	for (i = 0; i < nnegotiated; i++)
		if (strcmp(negotiated[i], name) == 0)
			return;			/* already negotiated this run */

	if (run_helper(name, path, "capabilities", "", &caps) != 0)
	{
		print_error("context %s: cannot read capabilities\n", name);
		exit(1);
	}
	api = parse_api(caps);
	free(caps);
	if (api < 0)
	{
		print_error("context %s: helper did not report its api version\n",
		    name);
		exit(1);
	}
	if (api != CONTEXT_API)
	{
		print_error("context %s: helper speaks api %d, this dsh supports "
		    "api %d\n", name, api, CONTEXT_API);
		exit(1);
	}

	if ((grown = (char **)realloc(negotiated,
	    (nnegotiated + 1) * sizeof(*grown))) == (char **)NULL)
	{
		perror("realloc");
		exit(1);
	}
	negotiated = grown;
	if ((negotiated[nnegotiated] = strdup(name)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	nnegotiated++;
}

void
context_resolve(const struct invocation *inv,
    void (*emit)(void *arg, const char *line), void *emit_arg)
{
	const char		*dir = context_path();
	struct ctx_batch	*b;

	(void)inv;

	for (b = batches; b != (struct ctx_batch *)NULL; b = b->next)
	{
		char	*path, *input, *out, *line, *save;
		size_t	 plen, ilen, i;

		if (!name_ok(b->name))
		{
			print_error("context '%s' is not a valid context name\n",
			    b->name);
			exit(1);
		}
		plen = strlen(dir) + 1 + strlen(b->name) + 1;
		if ((path = (char *)malloc(plen)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(path, plen, "%s/%s", dir, b->name);

		trust_or_die(dir, path, b->name);
		negotiate(b->name, path);

		/* selectors, one per line, as the helper's stdin */
		ilen = 1;
		for (i = 0; i < b->nsel; i++)
			ilen += strlen(b->sel[i]) + 1;
		if ((input = (char *)malloc(ilen)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		input[0] = '\0';
		for (i = 0; i < b->nsel; i++)
		{
			strcat(input, b->sel[i]);
			strcat(input, "\n");
		}

		if (run_helper(b->name, path,
		    (b->op == CONTEXT_OP_GROUPS) ? "groups" : "nodes",
		    input, &out) != 0)
			exit(1);		/* run_helper already explained */
		free(input);
		free(path);

		/* Each non-blank, non-comment stdout line is a resolved target. */
		for (line = strtok_r(out, "\n", &save); line != (char *)NULL;
		     line = strtok_r((char *)NULL, "\n", &save))
		{
			while (*line == ' ' || *line == '\t' || *line == '\r')
				line++;
			if (*line == '\0' || *line == '#')
				continue;
			emit(emit_arg, line);
		}
		free(out);
	}

	context_free();
}

/*
 * Introspection: a CONTEXT:VERB (or CONTEXT:CLUSTER:VERB) target, where VERB is
 * help, version, or capabilities, runs that op on the helper instead of
 * resolving targets.  The parser records one with context_add_introspect() and,
 * if context_introspect_pending(), runs context_run_introspect() in place of
 * the whole resolve/execute path, then exits.
 */
void
context_add_introspect(const char *name, size_t namelen, const char *verb,
    const char *cluster, size_t clusterlen)
{
	if (intro_name != (char *)NULL)
		return;			/* first wins; introspection is terminal */
	if ((intro_name = (char *)malloc(namelen + 1)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	memcpy(intro_name, name, namelen);
	intro_name[namelen] = '\0';
	if ((intro_verb = strdup(verb)) == (char *)NULL)
	{
		perror("strdup");
		exit(1);
	}
	if (cluster != (const char *)NULL && clusterlen > 0)
	{
		if ((intro_cluster = (char *)malloc(clusterlen + 1))
		    == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		memcpy(intro_cluster, cluster, clusterlen);
		intro_cluster[clusterlen] = '\0';
	}
}

int
context_introspect_pending(void)
{
	return intro_name != (char *)NULL;
}

int
context_run_introspect(void)
{
	const char	*dir = context_path();
	char		*path, *out, *input = (char *)NULL;
	size_t		 plen;
	int		 rc;

	if (!name_ok(intro_name))
	{
		print_error("context '%s' is not a valid context name\n",
		    intro_name);
		exit(1);
	}
	plen = strlen(dir) + 1 + strlen(intro_name) + 1;
	if ((path = (char *)malloc(plen)) == (char *)NULL)
	{
		perror("malloc");
		exit(1);
	}
	snprintf(path, plen, "%s/%s", dir, intro_name);

	trust_or_die(dir, path, intro_name);

	/* A cluster-scoped verb (CONTEXT:CLUSTER:help) hands the cluster to the
	 * helper on stdin; the bare form sends nothing. */
	if (intro_cluster != (char *)NULL)
	{
		size_t	 ilen = strlen(intro_cluster) + 2;

		if ((input = (char *)malloc(ilen)) == (char *)NULL)
		{
			perror("malloc");
			exit(1);
		}
		snprintf(input, ilen, "%s\n", intro_cluster);
	}

	rc = run_helper(intro_name, path, intro_verb,
	    (input != (char *)NULL) ? input : "", &out);
	free(input);
	free(path);
	if (rc != 0)
	{
		context_free();
		return 1;		/* run_helper already surfaced the error */
	}
	if (out != (char *)NULL)
	{
		fputs(out, stdout);
		free(out);
	}
	context_free();
	return 0;
}
