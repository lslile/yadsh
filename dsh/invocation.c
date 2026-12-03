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
 * Operations on struct invocation shared by every dialect parser.  Keeping
 * the remote-argv builder and the destructor here (rather than copied into
 * parse_pssp.c and parse_dsm.c) means the two dialects cannot drift in how
 * they grow or free the canonical invocation.  This file is compiled into
 * every dialect binary, like queue.c and print.c.
 */

#include "includes.h"

#include <limits.h>

/*
 * Parse a non-negative base-10 integer (a timeout or similar count) from a
 * command-line option argument or an environment variable.  Returns 0 and
 * stores the value in *out on success; returns -1 (leaving *out untouched)
 * when the string is empty, is not a base-10 integer, carries trailing
 * non-space junk, is negative, or overflows int.  Callers report the error
 * with the option or variable name, so a value like `-t sh' (atoi() would
 * silently yield 0, i.e. "wait indefinitely") fails loudly instead.
 */
int
parse_nonneg_int(const char *s, int *out)
{
	char	*end;
	long	 v;

	if (s == NULL || *s == '\0')
		return -1;

	errno = 0;
	v = strtol(s, &end, 10);
	if (end == s)		/* no digits converted: "", "sh", all-whitespace */
		return -1;
	while (isspace((unsigned char)*end))
		end++;
	if (errno != 0 || *end != '\0' || v < 0 || v > INT_MAX)
		return -1;

	*out = (int)v;
	return 0;
}

void
push_remote_argv(struct invocation *inv, char *argument)
{
	char **tmp;

	/* +2 because we keep remote_argv NULL terminated. */
	if ((tmp = (char **)malloc(sizeof(char *) * (inv->remote_argc + 2))) == NULL)
	{
		perror("Unable to allocate remote arguments - malloc");
		exit(1);
	}
	memset(tmp, '\0', sizeof(char *) * (inv->remote_argc + 2));

	if (inv->remote_argv)
	{
		memcpy(tmp, inv->remote_argv, inv->remote_argc * sizeof(char *));
		free(inv->remote_argv);
	}
	inv->remote_argv = tmp;

	if (argument)
		inv->remote_argv[inv->remote_argc] = strdup(argument);

	inv->remote_argc++;
}

/*
 * Append one argument to inv->device_remote_argv (T16 device reach template),
 * keeping it NULL-terminated.  Mirrors push_remote_argv exactly, including the
 * NULL-argument reserved host slot the engine fills per device member.
 */
void
push_device_argv(struct invocation *inv, char *argument)
{
	char **tmp;

	if ((tmp = (char **)malloc(sizeof(char *) * (inv->device_remote_argc + 2)))
	    == NULL)
	{
		perror("Unable to allocate device arguments - malloc");
		exit(1);
	}
	memset(tmp, '\0', sizeof(char *) * (inv->device_remote_argc + 2));

	if (inv->device_remote_argv)
	{
		memcpy(tmp, inv->device_remote_argv,
		    inv->device_remote_argc * sizeof(char *));
		free(inv->device_remote_argv);
	}
	inv->device_remote_argv = tmp;

	if (argument)
		inv->device_remote_argv[inv->device_remote_argc] = strdup(argument);

	inv->device_remote_argc++;
}

/*
 * Append one word to inv->copy_argv (the -e/-E copy-command prefix), keeping it
 * NULL-terminated.  Mirrors push_remote_argv; shared so a dialect parser never
 * reimplements the grow.  A NULL word is not stored (there is no reserved slot
 * in the copy prefix: the engine appends the local file and the per-target
 * destination after this prefix itself).
 */
void
push_copy_argv(struct invocation *inv, char *word)
{
	char **tmp;

	if ((tmp = (char **)malloc(sizeof(char *) * (inv->copy_argc + 2))) == NULL)
	{
		perror("Unable to allocate copy arguments - malloc");
		exit(1);
	}
	memset(tmp, '\0', sizeof(char *) * (inv->copy_argc + 2));

	if (inv->copy_argv)
	{
		memcpy(tmp, inv->copy_argv, inv->copy_argc * sizeof(char *));
		free(inv->copy_argv);
	}
	inv->copy_argv = tmp;

	if (word)
	{
		if ((inv->copy_argv[inv->copy_argc] = strdup(word)) == NULL)
		{
			perror("strdup");
			exit(1);
		}
	}
	inv->copy_argc++;
}

void
invocation_free(struct invocation *inv)
{
	int	i;

	if (inv->remote_argv)
	{
		for (i = 0; i < inv->remote_argc; i++)
		{
			if (inv->remote_argv[i])
			{
				free(inv->remote_argv[i]);
				inv->remote_argv[i] = (char *)NULL;
			}
		}
		free(inv->remote_argv);
		inv->remote_argv = (char **)NULL;
	}
	inv->remote_cmdv = (char **)NULL;

	if (inv->collective_arg)
	{
		free(inv->collective_arg);
		inv->collective_arg = (char *)NULL;
	}
	if (inv->output_path)
	{
		free(inv->output_path);
		inv->output_path = (char *)NULL;
	}
	if (inv->log_path)
	{
		free(inv->log_path);
		inv->log_path = (char *)NULL;
	}

	/* T5 file distribution: copy-command prefix and per-file paths. */
	if (inv->copy_argv)
	{
		for (i = 0; i < inv->copy_argc; i++)
		{
			if (inv->copy_argv[i])
			{
				free(inv->copy_argv[i]);
				inv->copy_argv[i] = (char *)NULL;
			}
		}
		free(inv->copy_argv);
		inv->copy_argv = (char **)NULL;
	}
	inv->copy_argc = 0;
	for (i = 0; i < inv->ncopy; i++)
	{
		free(inv->copy[i].local);
		free(inv->copy[i].remote);
		inv->copy[i].local = inv->copy[i].remote = (char *)NULL;
	}
	inv->ncopy = 0;
	if (inv->copy_user)
	{
		free(inv->copy_user);
		inv->copy_user = (char *)NULL;
	}
	/* T15: login_user is owned (strdup of -l); rsh_port_opt/copy_port_opt
	 * are static string literals set by the parser and must not be freed. */
	if (inv->login_user)
	{
		free(inv->login_user);
		inv->login_user = (char *)NULL;
	}

	/* T16 device reach template + device target list.  device_rsh_port_opt
	 * is a static literal (like rsh_port_opt) and must not be freed. */
	if (inv->device_remote_argv)
	{
		for (i = 0; i < inv->device_remote_argc; i++)
		{
			if (inv->device_remote_argv[i])
			{
				free(inv->device_remote_argv[i]);
				inv->device_remote_argv[i] = (char *)NULL;
			}
		}
		free(inv->device_remote_argv);
		inv->device_remote_argv = (char **)NULL;
	}
	inv->device_remote_argc = 0;
	if (inv->device_collective_arg)
	{
		free(inv->device_collective_arg);
		inv->device_collective_arg = (char *)NULL;
	}
}
