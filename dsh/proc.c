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

#include "includes.h"

/* --log destination, shared across targets for one dsh run (set by dsh.c). */
static FILE	*proc_log = (FILE *)NULL;

void
proc_set_log(FILE *fp)
{
	proc_log = fp;
}

/*
 * Emit one output line for a target: to the console unless -Q (silent), to the
 * --log file (tagged with the target name), and, under -F, appended raw to the
 * per-target file (<output_path>/<target>.output or .error), opened lazily.
 */
static void
emit_line(FILE *file, struct process *proc, const char *line,
    const struct invocation *inv)
{
	if (!inv->silent)
		print_host(file, "%-16s: %s\n", proc->name, line);
	if (proc_log != (FILE *)NULL)
		fprintf(proc_log, "%-16s: %s\n", proc->name, line);
	if (inv->output_path != (char *)NULL)
	{
		FILE	**slot = (file == stderr) ? &proc->err_fp : &proc->out_fp;

		if (*slot == (FILE *)NULL)
		{
			const char	*ext = (file == stderr) ? "error" : "output";
			size_t		 n = strlen(inv->output_path) + 1
					 + strlen(proc->name) + 1 + strlen(ext) + 1;
			char		*path = (char *)malloc(n);

			if (path != (char *)NULL)
			{
				snprintf(path, n, "%s/%s.%s",
				    inv->output_path, proc->name, ext);
				if ((*slot = fopen(path, "a")) == (FILE *)NULL)
					print_error("cannot open %s: %s\n",
					    path, strerror(errno));
				free(path);
			}
		}
		if (*slot != (FILE *)NULL)
			fprintf(*slot, "%s\n", line);
	}
}

/* Emit one per-target status line (exit code / killed): console unless silent,
 * plus the --log file.  Not copied to the -F per-target files, which hold only
 * the command's own output. */
static void
emit_status(FILE *file, struct process *proc, const struct invocation *inv,
    const char *msg)
{
	if (!inv->silent)
		print_host(file, "%-16s: %s\n", proc->name, msg);
	if (proc_log != (FILE *)NULL)
		fprintf(proc_log, "%-16s: %s\n", proc->name, msg);
}

int
proc_output(FILE *file, struct process *proc, char **buffer, int *length,
    int flush, const struct invocation *inv)
{
	char	*tmp = (char *)NULL,
		*out = (char *)NULL;
	int	count = 0,
		oom = 0;

	debug_msg("proc_output(%s, %s, %p, %d, flush=%d)\n",
			(file == stdout ? "stdout" : "stderr"),
			proc->name, buffer, *length, flush);

	if (*length && (out = malloc(sizeof(char) * (*length + 1))) == (char *)NULL)
	{
		/* Under memory pressure we cannot format this chunk.  Drop it and
		 * free the buffer here (proc_read only frees the old buffer when
		 * *length is non-zero, so clearing length without freeing would
		 * leak it on the next successful read), then fall through to
		 * report the exit status and return < 0 so the caller counts the
		 * target as failed. */
		free(*buffer);
		*buffer = (char *)NULL;
		*length = 0;
		oom = 1;
	}
	else if (*length)
	{
		memset(out, '\0', sizeof(char) * (*length + 1));
		memcpy(out, *buffer, *length);
		tmp = out;
		do
		{
			char *sep;
			if ((sep = memchr(tmp, '\n', sizeof(char) * (*length - count))))
			{
				*sep++ = '\0';
				count = sep - out;
				if (strlen(tmp) != 1 || *tmp != '\r')
					emit_line(file, proc, tmp, inv);
			} else {
				if (flush && count < *length)
				{
					emit_line(file, proc, tmp, inv);
					count += strlen(tmp);
				}
				*length -= count;
				free(*buffer);
				*buffer = (char *)NULL;
				if (*length)
				{
					*buffer = malloc(sizeof(char) * *length);
					if (*buffer == (char *)NULL)
					{
						*length = 0;	/* drop remainder */
						oom = 1;
					}
					else
						memcpy(*buffer, tmp, *length);
				}
			}
			tmp = sep;
		} while (tmp);
	}

	/*
	 * Report the target's exit status, once, on the final flush (flush == 2,
	 * emitted only when the process is done and all output has drained - an
	 * intermediate flush uses 1, so a descendant holding the pipe open cannot
	 * make this print twice).  A non-zero status is always reported; with -z
	 * (show_rc) a zero status is reported too, so every target shows its code.
	 */
	if (flush >= 2 && file == stderr && (proc->status || proc->show_rc))
	{
		char	msg[32];

		if (proc->watchdog == -1)
			emit_status(file, proc, inv, "killed by watchdog timer");
		if (WIFEXITED(proc->status))
		{
			snprintf(msg, sizeof(msg), "exit %d",
			    WEXITSTATUS(proc->status));
			emit_status(file, proc, inv, msg);
		}
		if (WIFSIGNALED(proc->status))
		{
			snprintf(msg, sizeof(msg), "killed (%d)",
			    WTERMSIG(proc->status));
			emit_status(file, proc, inv, msg);
		}
		if (WIFSTOPPED(proc->status))
		{
			snprintf(msg, sizeof(msg), "killed (%d)",
			    WSTOPSIG(proc->status));
			emit_status(file, proc, inv, msg);
		}
	}

	free(out);
	out = (char *)NULL;

	return oom ? -1 : count;
}

int
proc_read(int fd, char **buffer, int *length)
{
	char	 readbuf[TMPBUFSIZE];
	int	 count;

	memset(&readbuf, '\0', sizeof(readbuf));

	if ((count = read(fd, &readbuf, sizeof(readbuf))) > 0)
	{
		char *tmp;

		debug_msg("proc_read() got %d bytes\n", count);

		tmp = (char *)malloc(sizeof(char) * (*length + count));
		if (tmp == (char *)NULL)
			return PROC_READ_OOM;	/* data already consumed from pipe */
		memset(tmp, '\0', sizeof(char) * (*length + count));
		if (*length)
		{
			memcpy(tmp, *buffer, *length);
			free(*buffer);
			*buffer = (char *)NULL;
		}
		*buffer = tmp;
		memcpy(*buffer + (*length), readbuf, sizeof(char) * count);
		*length += count;
	} else if (count < 0) {
		perror("proc_read() read");
	}

	return count;
}

/*
 * Create a pipe whose two ends are close-on-exec, so a pipe this worker makes
 * is not inherited across another worker's concurrent fork+exec (which would
 * wedge this worker -- it would never see EOF on its own child's pipe).  This
 * must be atomic: a plain pipe()+fcntl() leaves a window in which a peer's fork
 * inherits the fd, so configure requires pipe2().  The child's own stdio comes
 * from dup2(), which clears close-on-exec.
 */
static int
open_pipe(int fds[2])
{
	return pipe2(fds, O_CLOEXEC);
}

static void
close_pipe(int fds[2])
{
	if (fds[0] >= 0)
		close(fds[0]);
	if (fds[1] >= 0)
		close(fds[1]);
}

/*
 * Fork a child running proc->argv with its stdio on fresh pipes; the parent
 * keeps the far ends in proc->pstdin/pstdout/pstderr and returns the child pid.
 * Returns (pid_t)-1 on a pipe or fork failure WITHOUT exiting: a worker thread
 * runs this concurrently with its peers, so exit() here would tear down the
 * whole process (and abandon the other workers' running children).  The caller
 * records the target as failed instead.
 */
pid_t
proc_spawn(struct process *proc)
{
	pid_t	 pid;
	int	 stdinpipe[2]  = { -1, -1 },
		 stdoutpipe[2] = { -1, -1 },
		 stderrpipe[2] = { -1, -1 };

	/* The engine reaps each child with waitpid(); no SIGCHLD handler. */

	/* On failure leave errno set and stay silent: the caller (run_target)
	 * prints the diagnostic, so it alone decides whether a quiet -v probe
	 * reports it.  perror() here would leak during the quiet pass. */
	if ((open_pipe(stdinpipe) != 0) ||
	    (open_pipe(stdoutpipe) != 0) ||
	    (open_pipe(stderrpipe) != 0))
	{
		int e = errno;			/* close() may clobber errno */
		close_pipe(stdinpipe);
		close_pipe(stdoutpipe);
		close_pipe(stderrpipe);
		errno = e;
		return (pid_t)-1;
	}

	if ((pid = fork()) < 0)
	{
		int e = errno;
		close_pipe(stdinpipe);
		close_pipe(stdoutpipe);
		close_pipe(stderrpipe);
		errno = e;
		return (pid_t)-1;
	}

	if (pid > 0)
	{
		int fdflags;
		char **tmp = proc->argv;
		/* Parent */
		proc->pstdin = stdinpipe[1];
		close(stdinpipe[0]);
		proc->pstdout = stdoutpipe[0];
		close(stdoutpipe[1]);
		proc->pstderr = stderrpipe[0];
		close(stderrpipe[1]);

		/* set descriptors to non-blocking XXX */
		if (!((fdflags = fcntl(proc->pstdout, F_GETFL, 0)) < 0))
		{
			if ((fcntl(proc->pstdout, F_SETFL, fdflags | O_NONBLOCK)) < 0)
				perror("proc_spawn() fcntl stdout");
		} else {
			perror("proc_spawn() fcntl stdout");
		}
		if (!((fdflags = fcntl(proc->pstderr, F_GETFL, 0)) < 0))
		{
			if ((fcntl(proc->pstderr, F_SETFL, fdflags | O_NONBLOCK)) < 0)
				perror("proc_spawn() fcntl stderr");
		} else {
			perror("proc_spawn() fcntl stderr");
		}
		debug_msg("proc_spawn(): ");
		while (*tmp)
			debug_msg("%s ", *tmp++);
		debug_msg("\n");

		return pid;
	} else {
		/*
		 * Child.  The engine fork()s from worker threads, so between here
		 * and exec we use only async-signal-safe calls: no stdio (the
		 * STD*_FILENO constants, not fileno()), no malloc, no environ
		 * changes (DISPLAY is cleared once in the parent at startup
		 * instead), and _exit rather than exit.  setsid(), dup2(), close()
		 * and write() are all async-signal-safe.
		 */
		static const char dup2err[] = "dsh: proc_spawn dup2 failed\n";
		static const char execerr[] = "dsh: subprocess failed to exec\n";

		setsid();

		if ((dup2(stdinpipe[0], STDIN_FILENO) == -1) ||
		    (dup2(stdoutpipe[1], STDOUT_FILENO) == -1) ||
		    (dup2(stderrpipe[1], STDERR_FILENO) == -1))
		{
			write(STDERR_FILENO, dup2err, sizeof(dup2err) - 1);
			_exit(127);
		}
		proc->pstdin = -1;
		close(stdinpipe[0]);
		close(stdinpipe[1]);
		close(stdoutpipe[0]);
		close(stdoutpipe[1]);
		close(stderrpipe[0]);
		close(stderrpipe[1]);

		/* exec sub process XXX */
		execvp(proc->argv[0], proc->argv);

		write(STDERR_FILENO, execerr, sizeof(execerr) - 1);
		_exit(127); /* Failed to exec ! */
	}
}
