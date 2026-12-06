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
 * Threaded execution engine (T4).  A bounded pool of worker threads (one per
 * fanout slot) pulls targets from the collective; each worker runs one target
 * to completion with its own fork+exec and a private poll() loop, then takes
 * the next.  This replaces the single-threaded select()/SIGCHLD reactor: no
 * central multiplexer, no hot-spin (poll blocks), and the per-command timeout
 * is a per-worker poll() deadline rather than a shared watchdog.
 *
 * Output is serialized by one mutex: a worker holds it only while emitting
 * (through proc_output, which already handles the console, -Q, -F files, --log,
 * -z and -m/-T), so lines from different targets never interleave.  With
 * collation on (the default) a worker buffers its target's output and emits the
 * whole block at completion; with -s it emits each line as it arrives.
 */

#include "includes.h"

#include <pthread.h>
#include <poll.h>

/* Longest a worker's poll() ever blocks, so it rechecks `signaled` and the
 * per-target deadline promptly (and the poll timeout stays a small constant,
 * immune to int overflow) even when a child produces no output. */
#define POLL_TICK_MS	200

/* Set by dsh.c's SIGINT/SIGQUIT handler; workers stop dispatching and kill
 * their current child.  sigcount escalates a repeated Ctrl-C to a hard exit. */
extern volatile sig_atomic_t signaled;
extern volatile sig_atomic_t sigcount;

static pthread_mutex_t	out_mtx = PTHREAD_MUTEX_INITIALIZER;	/* output + rc */
static pthread_mutex_t	cur_mtx = PTHREAD_MUTEX_INITIALIZER;	/* work cursor */
static pthread_mutex_t	prompt_mtx = PTHREAD_MUTEX_INITIALIZER;	/* -i prompts */

/* Per-run shared state (execute_command runs one at a time, never nested). */
static const struct invocation	*g_inv;
static struct member		*g_cur;		/* next target to dispatch */
static int			 g_quiet;
static int			 g_timeout;	/* seconds, 0 = wait forever */
static int			 g_argc;
static char			**g_argv;	/* node template; NULL slot = hostname */
static int			 g_dev_argc;	/* T16 device reach template (-d/-D) */
static char			**g_dev_argv;	/* NULL when the run has no devices */
static int			 g_rc;		/* failed-target count */
static int			 g_notify_tty;	/* -i given and stdin is a tty */

/*
 * Hand out the next dispatchable target, skipping ones already known not to
 * respond (unless -c/--continue keeps them).  Returns NULL when the collective
 * is drained or a signal has asked us to stop.
 */
static struct member *
next_target(void)
{
	struct member	*m = (struct member *)NULL;

	pthread_mutex_lock(&cur_mtx);
	while (!signaled && g_cur != (struct member *)NULL)
	{
		m = g_cur;
		g_cur = collective_get_next(g_cur);
		if (g_inv->all || m->responding)
			break;
		m = (struct member *)NULL;	/* not responding: skip */
	}
	if (signaled)
		m = (struct member *)NULL;
	pthread_mutex_unlock(&cur_mtx);
	return m;
}

/*
 * T5 file distribution: copy one local file to this target before the command
 * runs, using the resolved copy program (inv->copy_argv prefix) and the
 * destination [user@]host:remote.  Returns 0 on success, -1 on any failure (the
 * caller then skips the command for this target).  Runs concurrently in a
 * worker thread, so the argv is built before fork() and the child uses only
 * async-signal-safe calls before execvp (mirroring proc_spawn).  The copy's
 * stdout is discarded; up to errsz-1 bytes of its stderr are captured into
 * errbuf for the caller's diagnostic, and the rest is drained so the child
 * never blocks on a full pipe.  execvp resolves copy_argv[0] whether it is an
 * absolute path or a bare name on the running user's PATH.
 */
static int
run_one_copy(const struct invocation *inv, const struct member *m,
    const char *host, const char *local, const char *remote, char *errbuf,
    size_t errsz)
{
	char	**av;
	char	 *dest;
	size_t	  dn, i;
	pid_t	  pid;
	int	  status = 0, perr[2], j;
	/*
	 * T15: the copy must reach the same login and port the command does.
	 * The effective user is the per-target override (member->user) else the
	 * global -l (copy_user); it goes in the user@host dest, which scp/rcp/
	 * rsync all accept.  A per-target port adds the copy program's port flag
	 * (copy_port_opt, e.g. scp -P); collective_add_member already refused a
	 * :port when no copy_port_opt was available, so popt is set whenever a
	 * port survived to here.
	 */
	const char	*euser = (m->user != (char *)NULL) ? m->user
			       : inv->copy_user;
	const char	*popt  = (m->port != (char *)NULL) ? inv->copy_port_opt
			       : (char *)NULL;
	int		 pextra = popt ? 2 : 0;
	/*
	 * T23: scp/rsync split the dest on the FIRST colon of host:remote, so an
	 * IPv6 literal host (the only host form that itself contains a colon) must
	 * be bracketed -- user@[2001:db8::5]:/path -- or its address colons would
	 * be read as the host:path separator.  A hostname/IPv4 literal is left
	 * bare.  The remote-shell argv needs no brackets (the host is a bare word
	 * there, not colon-joined), so this is copy-dest only.
	 */
	int		 hbr = (strchr(host, ':') != (char *)NULL);
	const char	*ob = hbr ? "[" : "";
	const char	*cb = hbr ? "]" : "";

	errbuf[0] = '\0';

	/* dest = [user@][host]:remote (host bracketed when an IPv6 literal) */
	dn = (euser ? strlen(euser) + 1 : 0)
	    + (hbr ? 2 : 0) + strlen(host) + 1 + strlen(remote) + 1;
	if ((dest = (char *)malloc(dn)) == (char *)NULL)
		return -1;
	if (euser)
		snprintf(dest, dn, "%s@%s%s%s:%s", euser, ob, host, cb, remote);
	else
		snprintf(dest, dn, "%s%s%s:%s", ob, host, cb, remote);

	/* av = copy prefix [+ port flag] + local file + destination + NULL */
	if ((av = (char **)malloc((inv->copy_argc + pextra + 3) * sizeof(*av)))
	    == (char **)NULL)
	{
		free(dest);
		return -1;
	}
	for (i = 0; i < (size_t)inv->copy_argc; i++)
		av[i] = inv->copy_argv[i];
	j = inv->copy_argc;
	if (popt)
	{
		av[j++] = (char *)popt;
		av[j++] = (char *)m->port;
	}
	av[j++] = (char *)local;
	av[j++] = dest;
	av[j]   = (char *)NULL;

	if (pipe2(perr, O_CLOEXEC) != 0)
		perr[0] = perr[1] = -1;		/* no capture; run anyway */

	if ((pid = fork()) < 0)
	{
		if (perr[0] >= 0)
			close(perr[0]);
		if (perr[1] >= 0)
			close(perr[1]);
		free(av);
		free(dest);
		return -1;
	}
	if (pid == 0)
	{
		/* Child: async-signal-safe only, as in proc_spawn.  stdin/stdout to
		 * /dev/null; stderr to the capture pipe (perr[1] is O_CLOEXEC, so the
		 * dup2'd copy -- not close-on-exec -- is what survives).  As elsewhere
		 * in dsh (see proc_spawn), this assumes the standard fds are open at
		 * startup; it does not re-plumb a process launched with 0/1/2 closed. */
		int	dn2 = open("/dev/null", O_RDWR);

		if (dn2 >= 0)
		{
			dup2(dn2, STDIN_FILENO);
			dup2(dn2, STDOUT_FILENO);
		}
		if (perr[1] >= 0)
			dup2(perr[1], STDERR_FILENO);
		else if (dn2 >= 0)
			dup2(dn2, STDERR_FILENO);
		if (dn2 > STDERR_FILENO)
			close(dn2);
		execvp(av[0], av);
		_exit(127);
	}

	/* Parent.  Drain the copy's stderr on POLL_TICK_MS ticks while honoring the
	 * per-command deadline (g_timeout) and a SIGINT/SIGQUIT, so a stalled copy
	 * (e.g. ssh waiting on a prompt) cannot hang -t or block Ctrl-C the way a
	 * bare blocking read/waitpid would.  Only the first errsz-1 stderr bytes are
	 * kept; the rest are drained so the child never blocks on a full pipe. */
	if (perr[1] >= 0)
		close(perr[1]);
	{
		size_t	off = 0;
		time_t	deadline = (g_timeout > 0) ? time(NULL) + g_timeout : 0;
		time_t	drain_deadline = 0;	/* set once the copy program is reaped */
		int	killed = 0;

		/* One loop drains stderr and reaps, always on POLL_TICK_MS ticks and
		 * never a bare blocking wait.  The copy PROGRAM is reaped as soon as it
		 * exits; a descendant that inherits stderr and keeps writing cannot hold
		 * the worker, because once the program is reaped the trailing drain is
		 * bounded (drain_deadline).  A copy that closes stderr then hangs, or a
		 * pipe2() that failed so there is nothing to drain, still honors the
		 * deadline and `signaled`. */
		for (;;)
		{
			struct pollfd	p;
			int		pr;
			ssize_t		n;
			char		tmp[256];

			if (signaled)
			{
				killed = 1;	/* user abort */
				break;
			}
			if (deadline && time(NULL) >= deadline)
			{
				killed = 2;	/* timed out */
				break;
			}

			/* Reap the copy program itself (never a descendant). */
			if (pid != 0)
			{
				pid_t	w = waitpid(pid, &status, WNOHANG);

				if (w == pid)
				{
					pid = 0;
					drain_deadline = time(NULL) + 1;
				}
				else if (w < 0 && errno != EINTR)
					break;		/* cannot reap: fail (pid != 0) */
			}

			/* Finished: program reaped and either stderr is closed or the brief
			 * post-exit drain window has elapsed (so a still-writing descendant
			 * cannot keep us here). */
			if (pid == 0 && (perr[0] < 0 ||
			    (drain_deadline && time(NULL) >= drain_deadline)))
				break;

			if (perr[0] < 0)
			{
				/* Nothing to drain and the program still running: tick. */
				poll((struct pollfd *)NULL, (nfds_t)0, POLL_TICK_MS);
				continue;
			}

			p.fd = perr[0];
			p.events = POLLIN;
			pr = poll(&p, (nfds_t)1, POLL_TICK_MS);
			if (pr < 0)
			{
				if (errno == EINTR)
					continue;
				close(perr[0]);	/* poll error: stop draining */
				perr[0] = -1;
				continue;
			}
			if (pr == 0)
				continue;	/* tick: recheck signal/deadline/exit above */
			n = read(perr[0], tmp, sizeof(tmp));
			if (n > 0)
			{
				if (off < errsz - 1)
				{
					size_t	room = errsz - 1 - off;
					size_t	cp = ((size_t)n < room) ? (size_t)n : room;

					memcpy(errbuf + off, tmp, cp);
					off += cp;
				}
				/* else keep draining */
			}
			else if (n < 0 && errno == EINTR)
				continue;
			else
			{
				close(perr[0]);	/* EOF or read error */
				perr[0] = -1;
			}
		}

		errbuf[off] = '\0';
		while (off > 0 && (errbuf[off - 1] == '\n' || errbuf[off - 1] == '\r'))
			errbuf[--off] = '\0';
		if (perr[0] >= 0)
		{
			close(perr[0]);
			perr[0] = -1;
		}

		/* A copy program still running here was killed (signal/timeout) or
		 * could not be reaped: stop it if still alive and fail the target.
		 * kill() is guarded by pid != 0 so it can never hit the process group;
		 * if pid == 0 the program was reaped and `status` is judged below. */
		if (pid != 0)
		{
			if (killed)
			{
				int	g;

				kill(pid, SIGTERM);
				for (g = 0; g < 40 && pid != 0; g++)
				{
					if (waitpid(pid, &status, WNOHANG) == pid)
					{
						pid = 0;
						break;
					}
					poll((struct pollfd *)NULL, (nfds_t)0, 50);
				}
				if (pid != 0)
				{
					kill(pid, SIGKILL);
					while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
						;
				}
			}
			free(av);
			free(dest);
			return -1;
		}
	}

	free(av);
	free(dest);
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

/*
 * Build this target's argv from the shared template, filling the single NULL
 * slot with the host (and, for the DSM context resolver, the effective login
 * and port it resolved to).  Each worker needs its own copy because the runs
 * are concurrent; the strings themselves are shared read-only.
 *
 * ssh honors the FIRST user it is given, so the DSM parser does not bake
 * "-l user" into the template; the effective user -- a per-target override
 * (member->user), else the global -l recorded in inv->login_user -- is emitted
 * here, once, right before the host, so a context's user@ wins over -l.  A
 * per-target port adds the remote shell's port flag (inv->rsh_port_opt).  For
 * the PSSP dialect member->user/port and login_user are NULL, so the slot gets
 * just the hostname, exactly as before.  Every inserted word is borrowed (the
 * template, the member, or name); the caller frees only the array.
 */
static char **
build_argv(const struct member *m, const char *name)
{
	const struct invocation	*inv = g_inv;
	/* A device member reaches through the device template and the device
	 * remote-shell port flag; a node member through the node template.  Both
	 * carry one NULL host slot the loop fills with the effective user/port/host. */
	int		  tmpl_argc = m->is_device ? g_dev_argc : g_argc;
	char		**tmpl_argv = m->is_device ? g_dev_argv : g_argv;
	const char	*euser = (m->user != (char *)NULL) ? m->user
			       : inv->login_user;
	const char	*popt  = (m->port != (char *)NULL)
			       ? (m->is_device ? inv->device_rsh_port_opt
					       : inv->rsh_port_opt)
			       : (char *)NULL;
	int		 extra = (euser ? 2 : 0) + (popt ? 2 : 0);
	char		**av;
	int		  i, j;

	if ((av = (char **)malloc((tmpl_argc + extra + 1) * sizeof(*av)))
	    == (char **)NULL)
		return (char **)NULL;
	for (i = 0, j = 0; i < tmpl_argc; i++)
	{
		if (tmpl_argv[i] != (char *)NULL)
		{
			av[j++] = tmpl_argv[i];
			continue;
		}
		if (euser)
		{
			av[j++] = (char *)"-l";
			av[j++] = (char *)euser;
		}
		if (popt)
		{
			av[j++] = (char *)popt;
			av[j++] = (char *)m->port;
		}
		av[j++] = (char *)name;
	}
	av[j] = (char *)NULL;
	return av;
}

/*
 * -i notify on a timeout: ask the operator how many more seconds to wait for
 * this target (0, a non-number, or EOF means give up).  The caller holds
 * prompt_mtx, so concurrent workers never prompt or read stdin at once, and
 * calls this only when stdin is a tty (g_notify_tty) and the child is still
 * running.  The read is interruptible: it polls stdin on POLL_TICK_MS ticks and
 * rechecks `signaled`, so a Ctrl-C (which the SA_RESTART handler would not let
 * fgets see) still unwinds the prompt promptly and the worker handles the stop.
 */
static int
notify_extend_locked(const char *name)
{
	char	buf[64];
	int	secs = 0;
	ssize_t	n;

	if (signaled)
		return 0;
	fprintf(stderr, "dsh: %s: timed out. seconds to keep waiting "
	    "(0 = give up)? ", name);
	fflush(stderr);
	for (;;)
	{
		struct pollfd	p;
		int		r;

		p.fd = STDIN_FILENO;
		p.events = POLLIN;
		r = poll(&p, (nfds_t)1, POLL_TICK_MS);
		if (signaled)
			return 0;		/* give up; worker handles the stop */
		if (r < 0)
		{
			if (errno == EINTR)
				continue;
			return 0;
		}
		if (r == 0)
			continue;		/* tick: recheck signaled */
		/* Raw read(), not fgets(): poll() watches the kernel fd, but stdio
		 * could buffer-ahead extra lines (hiding a later answer) or block in
		 * a second read after a newline-less partial line. */
		n = read(STDIN_FILENO, buf, sizeof(buf) - 1);
		if (n > 0)
		{
			buf[n] = '\0';
			secs = atoi(buf);
		}
		return (secs > 0) ? secs : 0;
	}
}

/* Run one target to completion: fork+exec, drain its pipes, emit, reap. */
static void
run_target(struct member *m)
{
	const struct invocation	*inv = g_inv;
	const char		*name;
	struct process		 proc;
	time_t			 deadline;
	int			 killed = 0, io_fail = 0;

	name = (strcmp(inv->hn_method, "reliable") == 0) ? m->reliable : m->name;

	/*
	 * T5: ship the -e/-E local files to this target before the command runs.
	 * Only on the real run -- the quiet -v probe runs ping, not the command,
	 * so g_quiet gates the copy off it.  A failed copy counts the target as
	 * failed and skips the command (never a silent partial distribution); an
	 * interrupt mid-copy just abandons the target without marking it down.
	 */
	if (!g_quiet && inv->ncopy > 0 && !m->is_device)
	{
		char	cerr[256];
		int	ci;

		for (ci = 0; ci < inv->ncopy; ci++)
		{
			if (signaled)
				return;		/* run aborting: leave this target */
			if (run_one_copy(inv, m, name, inv->copy[ci].local,
			    inv->copy[ci].remote, cerr, sizeof(cerr)) != 0)
			{
				/* A copy killed by a user abort is not a target
				 * failure: leave it uncounted and unmarked, as the
				 * command path does for a signaled run. */
				if (signaled)
					return;
				pthread_mutex_lock(&out_mtx);
				fprintf(stderr, "dsh: %s: file copy failed%s%s\n",
				    name, cerr[0] ? ": " : "", cerr);
				g_rc++;
				pthread_mutex_unlock(&out_mtx);
				if (m->responding)
					m->responding = 0;
				return;
			}
		}
	}

	memset(&proc, 0, sizeof(proc));
	proc.member = m;
	proc.name = (char *)name;
	proc.status = 0;
	proc.pstdin = proc.pstdout = proc.pstderr = -1;
	proc.show_rc = inv->show_rc;
	if ((proc.argv = build_argv(m, name)) == (char **)NULL)
	{
		/* Out of memory: count this target as failed rather than skip it
		 * silently, so the exit status still reflects it. */
		pthread_mutex_lock(&out_mtx);
		if (!g_quiet)
			fprintf(stderr, "dsh: %s: out of memory\n", name);
		g_rc++;
		pthread_mutex_unlock(&out_mtx);
		/* A probe we could not even run has not verified the target, so
		 * do not leave it marked up (-v would then send it the command). */
		if (m->responding)
			m->responding = 0;
		return;
	}

	pthread_mutex_lock(&out_mtx);
	if (!g_quiet && inv->monitor)
		printf("dsh> %s: started\n", name);
	if (!g_quiet && inv->trace)
	{
		int	ti;

		/* Print the argv actually exec'd (proc.argv), so any per-target
		 * -l/-p the context resolved to shows, not just the template. */
		printf("dsh> %s: exec", name);
		for (ti = 0; proc.argv[ti] != (char *)NULL; ti++)
			printf(" %s", proc.argv[ti]);
		printf("\n");
	}
	pthread_mutex_unlock(&out_mtx);

	proc.pid = proc_spawn(&proc);		/* returns pid; sets pstdin/out/err */
	if (proc.pid < 0)
	{
		/* Pipe/fork failure (e.g. the fd limit under a high fanout): fail
		 * this one target rather than abort the whole run.  proc_spawn left
		 * the fds closed and errno set, and stays silent so a quiet -v probe
		 * does not leak this diagnostic. */
		int	e = errno;

		pthread_mutex_lock(&out_mtx);
		if (!g_quiet)
			fprintf(stderr, "dsh: %s: cannot start remote command: "
			    "%s\n", name, strerror(e));
		g_rc++;
		pthread_mutex_unlock(&out_mtx);
		if (m->responding)
			m->responding = 0;
		free(proc.argv);
		return;
	}
	if (proc.pstdin >= 0)			/* EOF the child's stdin */
	{
		close(proc.pstdin);
		proc.pstdin = -1;
	}

	deadline = (g_timeout > 0) ? time(NULL) + g_timeout : 0;

	/* Drain the child's output while honoring the per-target timeout and a
	 * SIGINT/SIGQUIT.  poll() waits at most POLL_TICK_MS, so every worker
	 * rechecks `signaled` and the deadline even when it would otherwise block
	 * forever (timeout 0 and a child that produces nothing).  That also closes
	 * the check-then-poll window and keeps the poll timeout a small constant,
	 * so no (deadline - now) millisecond value can overflow an int. */
	for (;;)
	{
		struct pollfd	pfd[2];
		int		nfd = 0, oi = -1, ei = -1, pr, r;

		if (signaled)
		{
			killed = 1;
			break;
		}
		if (deadline && time(NULL) >= deadline)
		{
			int	extra = 0;

			/* -i notify: offer to extend the wait instead of killing. */
			if (g_notify_tty)
			{
				pthread_mutex_lock(&prompt_mtx);
				if (signaled)
				{
					pthread_mutex_unlock(&prompt_mtx);
					killed = 1;
					break;
				}
				extra = notify_extend_locked(name);
				pthread_mutex_unlock(&prompt_mtx);
			}
			if (extra > 0)
			{
				deadline = time(NULL) + extra;	/* keep waiting */
				continue;
			}
			killed = 2;		/* timeout */
			break;
		}

		if (proc.pstdout < 0 && proc.pstderr < 0)
		{
			/* Output drained, but the child may still be running (it can
			 * close its pipes and linger); reap without blocking so the
			 * deadline and signal checks above keep applying. */
			if (waitpid(proc.pid, &proc.status, WNOHANG) == proc.pid)
			{
				proc.pid = 0;
				break;
			}
			poll((struct pollfd *)NULL, (nfds_t)0, POLL_TICK_MS);
			continue;
		}

		if (proc.pstdout >= 0)
		{
			pfd[nfd].fd = proc.pstdout;
			pfd[nfd].events = POLLIN;
			oi = nfd++;
		}
		if (proc.pstderr >= 0)
		{
			pfd[nfd].fd = proc.pstderr;
			pfd[nfd].events = POLLIN;
			ei = nfd++;
		}

		pr = poll(pfd, (nfds_t)nfd, POLL_TICK_MS);
		if (pr < 0)
		{
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			continue;		/* tick: recheck signal/deadline */

		if (oi >= 0 && (pfd[oi].revents & (POLLIN | POLLHUP | POLLERR)))
		{
			r = proc_read(proc.pstdout, &proc.outbuffer,
			    &proc.outcount);
			if (r == PROC_READ_OOM)
			{
				/* We lost a chunk we cannot buffer: the target's
				 * output is now truncated, so fail it rather than
				 * close quietly and maybe report success. */
				io_fail = 1;
				close(proc.pstdout);
				proc.pstdout = -1;
			}
			else if (r <= 0)
			{
				close(proc.pstdout);
				proc.pstdout = -1;
			}
			else if (g_quiet)
			{
				/* verify probe: the output is never emitted, so
				 * drop it now rather than let it grow unbounded. */
				free(proc.outbuffer);
				proc.outbuffer = (char *)NULL;
				proc.outcount = 0;
			}
			else if (!inv->collate)
			{
				pthread_mutex_lock(&out_mtx);
				if (proc_output(stdout, &proc, &proc.outbuffer,
				    &proc.outcount, 0, inv) < 0)
					io_fail = 1;
				pthread_mutex_unlock(&out_mtx);
			}
		}
		if (ei >= 0 && (pfd[ei].revents & (POLLIN | POLLHUP | POLLERR)))
		{
			r = proc_read(proc.pstderr, &proc.errbuffer,
			    &proc.errcount);
			if (r == PROC_READ_OOM)
			{
				io_fail = 1;
				close(proc.pstderr);
				proc.pstderr = -1;
			}
			else if (r <= 0)
			{
				close(proc.pstderr);
				proc.pstderr = -1;
			}
			else if (g_quiet)
			{
				free(proc.errbuffer);
				proc.errbuffer = (char *)NULL;
				proc.errcount = 0;
			}
			else if (!inv->collate)
			{
				pthread_mutex_lock(&out_mtx);
				if (proc_output(stderr, &proc, &proc.errbuffer,
				    &proc.errcount, 0, inv) < 0)
					io_fail = 1;
				pthread_mutex_unlock(&out_mtx);
			}
		}
	}

	/* A timed-out target may actually have exited while we were prompting (-i)
	 * or in the instant between the deadline check and here; if so, reap it and
	 * treat it as a normal completion rather than killing/mis-marking it. */
	if (killed == 2 && waitpid(proc.pid, &proc.status, WNOHANG) == proc.pid)
	{
		time_t	ddl;

		proc.pid = 0;
		killed = 0;
		/* It completed, so show its buffered output instead of discarding
		 * it as a kill would.  Drain with poll (so EOF is real, never an
		 * EAGAIN misread) and bound it, in case a descendant still holds a
		 * pipe open after the child exited. */
		ddl = time(NULL) + 2;
		while ((proc.pstdout >= 0 || proc.pstderr >= 0) &&
		    time(NULL) < ddl)
		{
			struct pollfd	pfd[2];
			int		nfd = 0, oi = -1, ei = -1, rr;

			if (proc.pstdout >= 0)
			{
				pfd[nfd].fd = proc.pstdout;
				pfd[nfd].events = POLLIN;
				oi = nfd++;
			}
			if (proc.pstderr >= 0)
			{
				pfd[nfd].fd = proc.pstderr;
				pfd[nfd].events = POLLIN;
				ei = nfd++;
			}
			if (poll(pfd, (nfds_t)nfd, 200) <= 0)
				continue;
			if (oi >= 0 && (pfd[oi].revents &
			    (POLLIN | POLLHUP | POLLERR)))
			{
				rr = proc_read(proc.pstdout, &proc.outbuffer,
				    &proc.outcount);
				if (rr == PROC_READ_OOM)
					io_fail = 1;	/* truncated: fail it */
				if (rr <= 0)
				{
					close(proc.pstdout);
					proc.pstdout = -1;
				}
			}
			if (ei >= 0 && (pfd[ei].revents &
			    (POLLIN | POLLHUP | POLLERR)))
			{
				rr = proc_read(proc.pstderr, &proc.errbuffer,
				    &proc.errcount);
				if (rr == PROC_READ_OOM)
					io_fail = 1;
				if (rr <= 0)
				{
					close(proc.pstderr);
					proc.pstderr = -1;
				}
			}
		}
	}

	if (killed)
	{
		int	g;

		kill(proc.pid, SIGTERM);
		if (killed == 2)
			proc.watchdog = -1;	/* proc_output: "killed by watchdog" */
		for (g = 0; g < 40 && proc.pid != 0; g++)	/* ~2s SIGTERM grace */
		{
			if (waitpid(proc.pid, &proc.status, WNOHANG) == proc.pid)
			{
				proc.pid = 0;
				break;
			}
			poll((struct pollfd *)NULL, (nfds_t)0, 50);
		}
		if (proc.pid != 0)
		{
			kill(proc.pid, SIGKILL);
			waitpid(proc.pid, &proc.status, 0);
			proc.pid = 0;
		}
	}
	if (proc.pstdout >= 0)
	{
		close(proc.pstdout);
		proc.pstdout = -1;
	}
	if (proc.pstderr >= 0)
	{
		close(proc.pstderr);
		proc.pstderr = -1;
	}
	if (proc.pid != 0)
		waitpid(proc.pid, &proc.status, 0);

	/* Final flush and the exit-status line, serialized.  A quiet run (the -v
	 * reachability probe) emits nothing to the console. */
	pthread_mutex_lock(&out_mtx);
	if (!g_quiet)
	{
		if (proc_output(stdout, &proc, &proc.outbuffer,
		    &proc.outcount, 1, inv) < 0)
			io_fail = 1;
		if (proc_output(stderr, &proc, &proc.errbuffer,
		    &proc.errcount, 2, inv) < 0)
			io_fail = 1;
		if (io_fail)
			fprintf(stderr, "dsh: %s: output truncated (out of "
			    "memory)\n", name);
		if (inv->monitor)
			printf("dsh> %s: completed\n", name);
	}
	/* Failure = non-zero exit, a timeout kill, or output we could not buffer. */
	if (proc.status || killed == 2 || io_fail)
		g_rc++;
	pthread_mutex_unlock(&out_mtx);

	/* "responding" drives -v verify and the documented interactive drop: a
	 * target is marked down when its command exits non-zero or we timed it out
	 * (unreachable).  A user SIGINT/SIGQUIT leaves the flag untouched.  Only
	 * this worker touches this member. */
	if (m->responding)
	{
		if (killed != 1)	/* 1 = user abort: leave as-is */
			m->responding =
			    (proc.status || killed == 2 || io_fail) ? 0 : 1;
	}

	if (proc.out_fp != (FILE *)NULL)
		fclose(proc.out_fp);
	if (proc.err_fp != (FILE *)NULL)
		fclose(proc.err_fp);
	free(proc.outbuffer);
	free(proc.errbuffer);
	free(proc.argv);
}

static void *
worker(void *arg)
{
	struct member	*m;

	(void)arg;
	while ((m = next_target()) != (struct member *)NULL)
		run_target(m);
	return (void *)NULL;
}

/*
 * Run argv on every responding target, up to inv->fanout at a time.  quiet
 * suppresses per-target output (used for the -v ping probe); timeout is the
 * per-command deadline in seconds (0 = wait forever).  Returns the number of
 * targets whose command did not succeed (>= 0), or -1 if no worker could be
 * started (nothing ran) -- which the -v probe uses to refuse to proceed.
 */
int
execute_command(const struct invocation *inv, int quiet, int timeout,
    int argc, char **argv)
{
	pthread_t	*tids;
	struct member	*m;
	int		 nthreads, hosts = 0, i, started = 0;

	signaled = 0;		/* fresh run: do not inherit a prior signal */
	sigcount = 0;

	g_inv = inv;
	g_quiet = quiet;
	g_timeout = timeout;
	g_argc = argc;
	g_argv = argv;
	g_dev_argc = inv->device_remote_argc;	/* device reach template (T16) */
	g_dev_argv = inv->device_remote_argv;
	g_rc = 0;
	g_cur = collective_get_next((struct member *)NULL);
	/* -i timeout prompting applies to the real command only (not the quiet
	 * -v probe, whose timeouts just mark a node non-responding) and only with
	 * a terminal to prompt on. */
	g_notify_tty = (!quiet && inv->notify && isatty(STDIN_FILENO));

	if (!quiet && inv->echo)
	{
		char	**cmdp = inv->remote_cmdv;

		collective_display(inv);
		printf("command: ");
		while (*cmdp)
			printf("%s ", *cmdp++);
		printf("\n");
	}
	if (!quiet && inv->trace)
		printf("dsh> trace: fanout=%d timeout=%d collate=%d hn_method=%s\n",
		    inv->fanout, timeout, inv->collate, inv->hn_method);

	for (m = g_cur; m != (struct member *)NULL; m = collective_get_next(m))
		hosts++;
	if (hosts == 0)
		return 0;

	nthreads = (inv->fanout > 0) ? inv->fanout : 1;
	if (nthreads > hosts)
		nthreads = hosts;		/* no idle workers */

	if ((tids = (pthread_t *)malloc(nthreads * sizeof(*tids))) == NULL)
	{
		print_error("out of memory starting worker threads\n");
		return -1;		/* could not run: nothing was dispatched */
	}
	for (i = 0; i < nthreads; i++)
	{
		if (pthread_create(&tids[i], NULL, worker, NULL) != 0)
		{
			print_error("pthread_create failed\n");
			break;
		}
		started++;
	}
	for (i = 0; i < started; i++)
		pthread_join(tids[i], NULL);
	free(tids);

	/* One live worker drains the whole queue, so a partial create failure
	 * still runs every target.  If not one started, nothing ran at all:
	 * return -1 (could not run), distinct from a >= 0 failed-target count, so
	 * a caller -- notably the -v probe -- can tell "no target verified" from
	 * "all targets failed" and refuse to proceed. */
	if (started == 0)
		return -1;

	return g_rc;
}
