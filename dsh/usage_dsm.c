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

int
usage(char *program)
{
	char	*prog = strdup(program),
		*name = basename(prog);

	printf("Usage: %s [-h] [-V] [-q]\n", name);
	printf("       %s [-n node_list] [-N nodegroups] [-a] [-C context]\n", name);
	printf("           [-f fanout] [-t timeout] [-s] [-v] [-z] [-c]\n");
	printf("           [-Q] [-F output_dir] [--log file] [-m] [-T] [-L]\n");
	printf("           [-l user] [-o \"node_options\"] [-r node_remote_shell]\n");
	printf("           [-S csh|tcsh|sh|ksh] [-X [env_list]] [-4|-6]\n");
	printf("           [-e] [-E environment_file] [command]\n");
	printf("  -4/-6: force IPv4/IPv6; otherwise the system default is used.\n");
	printf("         An IPv6 literal target uses [addr] or [addr]:port.\n");

	free(prog);
	prog = (char *)NULL;

	return 0;
}
