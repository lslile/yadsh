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

struct member	*collective = (struct member *)NULL;

int		 collective_count = 0;

struct member *
collective_get_next(struct member *ptr)
{
	if (ptr == (struct member *)NULL)
		return collective;
	if (ptr)
		return ptr->next;
	return (struct member *)NULL;
}

void
free_collective(void)
{
	struct member	*ptr = collective,
			*next = (struct member *)NULL;

	while (ptr)
	{
		next = ptr->next;

		if (ptr->name)
		{
			free(ptr->name);
			ptr->name = (char *)NULL;
		}
		if (ptr->reliable)
		{
			free(ptr->reliable);
			ptr->reliable = (char *)NULL;
		}
		free(ptr->user);
		ptr->user = (char *)NULL;
		free(ptr->port);
		ptr->port = (char *)NULL;
		free(ptr);
		ptr = next;
	}
	collective = (struct member *)NULL;
}

int
collective_drop_member(struct member *ptr)
{
	struct member	*prev,
			*next;

	prev = ptr->prev;
	next = ptr->next;

	if (collective == ptr)
		collective = next;

	if (next)
		next->prev = prev;
	if (prev)
		prev->next = next;

	if (ptr->name)
	{
		free(ptr->name);
		ptr->name = (char *)NULL;
	}
	if (ptr->reliable)
	{
		free(ptr->reliable);
		ptr->reliable = (char *)NULL;
	}
	free(ptr->user);
	ptr->user = (char *)NULL;
	free(ptr->port);
	ptr->port = (char *)NULL;
	free(ptr);
	return 0;
}

/* True if a host string carries whitespace or a control character -- never
 * valid in a hostname, and a sign the name (possibly from a context helper's
 * untrusted inventory) could smuggle extra argv words or protocol lines. */
static int
host_has_ctl(const char *h)
{
	for (; *h != '\0'; h++)
		if ((unsigned char)*h <= ' ' || (unsigned char)*h == 0x7f)
			return 1;
	return 0;
}

/* Compare two possibly-NULL strings for equality (both NULL == equal). */
static int
streq_null(const char *a, const char *b)
{
	if (a == (const char *)NULL || b == (const char *)NULL)
		return a == b;
	return strcmp(a, b) == 0;
}

/*
 * T16: the class of the members being added now (0 = node, 1 = device).  The
 * collective is built single-threaded in one pass per class, so the parser
 * driver sets this around a device parse rather than thread it through every
 * collective_parse/add_member/netgroup call.  Defaults to node.
 */
static int	g_adding_device;

void
collective_set_class(int is_device)
{
	g_adding_device = is_device ? 1 : 0;
}

int
collective_add_member(const struct invocation *inv, char *name)
{
	char 		*reliable;
	struct member	*member;

	debug_msg("collective_add_member(%s)\n", (name ? name : "NULL"));

	if (!name || *name == '\0')
		return 1;

	if (*name == '@' )
	{
		char **netgroup;
		if ((netgroup = resolv_netgroup(name)) != (char **)NULL)
		{
			char **ptr = netgroup;
			while (*ptr)
			{
				collective_add_member(inv, *ptr);
				ptr++;
			}
		}
		return 0;
	} else {
		char	*work = (char *)NULL;
		char	*host = name, *user = (char *)NULL, *port = (char *)NULL;

		/*
		 * T15/T23: with addr_fields a target is [user@]host[:port] (DSM
		 * context resolution).  Split off an optional leading user (the
		 * remote-shell login) and a trailing numeric :port on a private
		 * copy, leaving host bare for resolution and the output tag.  A
		 * leading '@' is a netgroup, handled above, so any '@' here
		 * separates a user.  An IPv6 literal holds colons of its own, so a
		 * :port on a literal uses the standard [addr]:port bracket form;
		 * the brackets are stripped here.  Only an all-digit suffix is a
		 * port, so a stray colon in a name is left alone.
		 */
		if (inv->addr_fields)
		{
			char	*at;

			if ((work = strdup(name)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			host = work;
			if ((at = strchr(work, '@')) != (char *)NULL)
			{
				*at = '\0';
				user = work;
				host = at + 1;
			}
			if (*host == '[')
			{
				/*
				 * Bracketed literal: [addr] or [addr]:port.  The
				 * brackets exist only to separate a trailing :port
				 * from the colons inside the literal; strip them so
				 * the bare address reaches the resolver and tag.
				 */
				char	*rb = strchr(host, ']');

				if (rb == (char *)NULL)
				{
					if (!inv->quiet)
						print_host_error(name,
						    "unterminated '[' in target\n");
					free(work);
					return 1;
				}
				host++;		/* past '[' */
				*rb = '\0';	/* drop ']' */
				if (rb[1] == ':' && rb[2] != '\0')
				{
					char	*d;
					int	 alldig = 1;

					for (d = rb + 2; *d != '\0'; d++)
						if (*d < '0' || *d > '9')
						{
							alldig = 0;
							break;
						}
					if (!alldig)
					{
						if (!inv->quiet)
							print_host_error(name,
							    "non-numeric port after ']'\n");
						free(work);
						return 1;
					}
					port = rb + 2;
				}
				else if (rb[1] != '\0')
				{
					if (!inv->quiet)
						print_host_error(name,
						    "junk after ']' in target\n");
					free(work);
					return 1;
				}
			}
			else
			{
				/*
				 * Unbracketed.  Exactly one colon with an all-digit
				 * suffix is host:port (host / IPv4).  More than one
				 * colon is a bare IPv6 literal with no port -- a port
				 * on a literal must use the [addr]:port form above.
				 */
				char	*first = strchr(host, ':');
				char	*last  = strrchr(host, ':');

				if (first != (char *)NULL && first == last
				    && last[1] != '\0')
				{
					char	*d;
					int	 alldig = 1;

					for (d = last + 1; *d != '\0'; d++)
						if (*d < '0' || *d > '9')
						{
							alldig = 0;
							break;
						}
					if (alldig)
					{
						*last = '\0';
						port = last + 1;
					}
				}
			}
			if (user != (char *)NULL && *user == '\0')
				user = (char *)NULL;	/* "@host": no user */
			if (*host == '\0')
			{
				if (!inv->quiet)
					print_host_error(name,
					    "empty host in target\n");
				free(work);
				return 1;
			}
			/*
			 * A :port the chosen transport cannot express must fail
			 * loud, never silently fall back to the default port.
			 */
			if (port != (char *)NULL)
			{
				/* A port the chosen transport cannot express is a
				 * hard configuration error: fail loud and abort,
				 * never skip quietly (an all-skipped collective
				 * would otherwise exit 0) or use the default port.
				 * Always printed, regardless of -q.  A device uses
				 * the device remote shell's port flag; -e/-E file
				 * distribution never applies to a device, so the
				 * copy-program check is node-only. */
				const char	*po = g_adding_device
						    ? inv->device_rsh_port_opt
						    : inv->rsh_port_opt;

				if (po == (char *)NULL)
				{
					print_error("%s: a port was given but "
					    "the remote shell has no port "
					    "option\n", name);
					free(work);
					exit(1);
				}
				if (!g_adding_device && inv->ncopy > 0
				    && inv->copy_port_opt == (char *)NULL)
				{
					print_error("%s: a port was given but "
					    "the file-copy program has no port "
					    "option\n", name);
					free(work);
					exit(1);
				}
			}
		}

		/*
		 * A resolved host becomes an argv word for the remote shell, so
		 * reject one that could be read as an option (leading '-'); under
		 * addr_fields (where a host may come from a context helper that
		 * resolved untrusted inventory data) also reject whitespace and
		 * control characters.  This is the single choke point for every
		 * target source -- -n/-w, DSH group files and helper output.
		 */
		if (host[0] == '-' || (inv->addr_fields && host_has_ctl(host)))
		{
			print_error("%s: unsafe target name\n", host);
			free(work);
			return 1;
		}

		if ((reliable = resolv_host(host, inv->addr_family)) != (char *)NULL)
		{
			if ((member = malloc(sizeof(struct member)))
			    == (struct member *)NULL)
			{
				perror("malloc");
				exit(1);
			}
			memset(member, '\0', sizeof(struct member));
			member->name = strdup(host);
			member->reliable = strdup(reliable);
			if (member->name == (char *)NULL
			    || member->reliable == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			if (user != (char *)NULL
			    && (member->user = strdup(user)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			if (port != (char *)NULL
			    && (member->port = strdup(port)) == (char *)NULL)
			{
				perror("strdup");
				exit(1);
			}
			member->responding = 1;
			member->is_device = g_adding_device;	/* T16 class tag */
		} else {
			if (!inv->quiet)
				print_host_error(host, "unknown host\n");
			free(work);
			return 1;
		}
		free(work);
	}

	if (collective)
	{
		struct member	*ptr,
				*prev;
		ptr = collective;
		do
		{
			/*
			 * Same resolved address is a duplicate -- but under
			 * addr_fields a different login or port is a distinct
			 * endpoint (alice@h:22 vs bob@h:2200), so the user and
			 * port join the key and are not collapsed away.
			 */
			if (!strcmp(member->reliable, ptr->reliable)
			    && (!inv->addr_fields
				|| (streq_null(member->user, ptr->user)
				    && streq_null(member->port, ptr->port))))
			{
				debug_msg("collective_add_member - dropping duplicate\n");
				free(member->name);
				free(member->reliable);
				free(member->user);
				free(member->port);
				free(member);
				member = (struct member *)NULL;
				return 0;
			}
			prev = ptr;
			ptr = ptr->next;
		} while (ptr);
		prev->next = member;
		member->prev = prev;
	} else {
		collective = member;
	}
	collective_count++;

	return 0;
}

int
collective_parse(const struct invocation *inv, char *buffer, char separator)
{
	char	*tmp,
		*ptr,
		*s;

	if (!buffer)
		return 0;

	tmp = strdup(buffer);
	ptr = tmp;

	while (ptr)
	{
		char *sep;
		if ((sep = strchr(ptr, separator)))
			*sep++ = '\0';
		if ((s = clean_string(ptr)) != NULL && *s != '#' && strlen(s))
			collective_add_member(inv, s);
		ptr = sep;
	}
	free(tmp);
	tmp = (char *)NULL;
	return 0;
}

int
collective_display(const struct invocation *inv)
{
	struct member	*ptr = collective;
	int		 count = 0;

	while (ptr)
	{
		if (inv->all || ptr->responding)
			count++;
		ptr = ptr->next;
	}

	ptr = collective;
	printf("working collective (%d):", count);
	while (ptr)
	{
		if (inv->all || ptr->responding)
			printf("%s%s", (ptr == collective ? " " : ", "), ptr->name);
		ptr = ptr->next;
	}
	if (inv->quiet)
		printf("\nfanout: %d", inv->fanout);
	printf("\n");

	return 0;
}

int
collective_add_file(const struct invocation *inv, FILE *file)
{
	int		 fd = fileno(file);
	char		*baddr;
	struct stat	 sb;

	if (fstat(fd, &sb) != 0)
	{
		perror("stat");
		exit(1);
	}

	if ((baddr = (char *)mmap(0, sb.st_size, PROT_READ | PROT_WRITE, MAP_PRIVATE,
	    fd, 0)) == MAP_FAILED)
	{
		perror("mmap");
		exit(1);
	}

	collective_parse(inv, baddr, '\n');

	if (munmap(baddr, sb.st_size) == -1)
	{
		perror("munmap");
		exit(1);
	}

	return 0;
}

int
collective_add_stdin(const struct invocation *inv, FILE *file)
{
	char	 *wcoll = (char *)NULL;
	int	 fd = fileno(file),
		 count = 0,
		 tmp;

	do {
		char	 readbuffer[1024],
			*tmpbuffer;

		if ((tmp = read(fd, &readbuffer, sizeof(readbuffer))) > 0)
		{
			tmpbuffer = (char *)malloc(sizeof(char) * (count + tmp + 1));
			memset(tmpbuffer, '\0', sizeof(char) * (count + tmp + 1));
			if (wcoll)
			{
				memcpy(tmpbuffer, wcoll, sizeof(char) * count);
				free(wcoll);
				wcoll = (char *)NULL;
			}
			wcoll = tmpbuffer;
			memcpy(wcoll + count, readbuffer, sizeof(char) * tmp);
			count += tmp;
			
		}
	} while (tmp > 0);

	collective_parse(inv, wcoll, '\n');

	free(wcoll);
	wcoll = (char *)NULL;

	return 0;
}
