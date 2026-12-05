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

#ifndef _collective_h
#define _collective_h

struct invocation;

typedef struct member
{
        char            *name,
                        *reliable;
	/*
	 * Per-target transport overrides parsed from a [user@]host[:port]
	 * target (DSM context resolution; enabled by inv->addr_fields).  NULL
	 * when the target named only a host, which is always the case for the
	 * PSSP dialect -- so a member with both NULL behaves exactly as before.
	 * user overrides the global -l login; port selects the remote-shell /
	 * copy port.  name/reliable hold the bare host (user/port stripped).
	 */
	char		*user,
			*port;
	/*
	 * Target class (T16).  A device target (dsh.dsm -d/-D/-A) is reached by
	 * its own remote shell with the command as a raw CLI line, so the engine
	 * selects the device reach template and skips the node shell setup for it.
	 * 0 = node (always, for the PSSP dialect and every -n/-N/-a target).
	 */
	int		 is_device;
	int		 responding;
        struct member   *prev,
                        *next;
} member_t;

int collective_parse(const struct invocation *, char *, char);
int collective_add_member(const struct invocation *, char *);
void collective_set_class(int is_device);	/* T16: class of subsequent adds */
int collective_drop_member(struct member *);
int collective_display(const struct invocation *);
int collective_add_file(const struct invocation *, FILE *);
int collective_add_stdin(const struct invocation *, FILE *);
struct member *collective_get_next(struct member *);
void free_collective(void);

#endif /* _collective_h */
