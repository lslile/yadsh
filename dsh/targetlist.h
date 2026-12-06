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

#ifndef _targetlist_h
#define _targetlist_h

#include <stddef.h>

/*
 * Dialect-neutral target-list helpers shared by the dsh parsers (parse_pssp.c,
 * parse_dsm.c, parse_csm.c).  These turn group-file and command-line target
 * text into a comma-separated target buffer (struct strbuf) and provide the
 * remote-shell quoting and syntax validation every dialect needs.  Each dialect
 * still owns its own option grammar and its command-line token routing (the DSM
 * parser's colon/context-aware add_tokens, for instance); only these leaf
 * primitives are common, so a fix here (e.g. the noderange overflow guard, or
 * shell_squote) reaches every dialect at once.
 *
 * Every routine here exits the process on allocation failure or on a fatal
 * target error (an unknown group, an unreadable list file), matching the
 * parsers' own fail-loud convention; the ones that return int report a
 * recoverable "not found" so the caller can try the next path element.
 */

/*
 * A growable comma-separated string of target names.  Zero-initialise before
 * use ({ NULL, 0, 0 }); sb_add() appends one name, inserting the separating
 * comma as needed.  The buffer is a plain malloc'd C string the caller may hand
 * to the collective loader and then free().
 */
struct strbuf
{
	char	*buf;
	size_t	 len;	/* strlen(buf) */
	size_t	 cap;
};

/* Append one already-literal target name to the buffer. */
void	 sb_add(struct strbuf *sb, const char *name);

/*
 * Single-quote a string for safe interpolation into a Bourne or csh setup word,
 * so a value (a locale, a PATH) cannot inject shell code into the remote
 * command.  Each embedded ' becomes '\'' (close, escaped quote, reopen).
 * Returns a malloc'd string including the surrounding quotes; the caller frees.
 */
char	*shell_squote(const char *s);

/*
 * The remote shell syntaxes dsh knows how to export variables for: the csh
 * family (csh, tcsh) uses `setenv', the Bourne family (sh, ksh) uses `export'.
 * Returns non-zero for one of those four, zero otherwise.
 */
int	 valid_syntax(const char *s);

/*
 * Expand one target token that may contain a single bracketed range/list, e.g.
 * "node[1-4,7]" -> node1 node2 node3 node4 node7, preserving the zero-pad width
 * of the low bound.  A token with no '[' is added verbatim.  Bounds that are
 * negative, non-numeric, reversed, or out of a long's range are skipped; a span
 * past the internal cap is a fatal error.
 */
void	 expand_token(struct strbuf *sb, const char *token);

/*
 * Split a string into target tokens on comma/space/newline separators, treating
 * a bracketed [...] span as part of its surrounding token so a range like
 * node[1-4,7] survives the comma inside the brackets, and expanding each token
 * (expand_token).  When stop_at_comment is set, a token beginning with '#' ends
 * the string (group-file comments).  A colon is an ordinary character here, so
 * a [user@]host[:port] token is preserved whole.
 */
void	 add_plain_tokens(struct strbuf *sb, const char *str, int stop_at_comment);

/*
 * Read a node-group / collective file, adding each whitespace- or
 * comma-separated name (via add_plain_tokens; '#' ends a line).  Returns 0 on
 * success, -1 if the file could not be opened, is not a regular file, or could
 * not be read in full (errno is left meaningful).  A partial read is rolled
 * back so a failed file never shadows a complete copy later on the search path.
 */
int	 read_group_file(struct strbuf *sb, const char *path);

/*
 * Resolve one named group by searching each ':'-separated directory in ngpath
 * for a file of that name; the first match wins.  Fatal if ngpath is empty or
 * the group is not found.
 */
void	 resolve_group(struct strbuf *sb, const char *ngpath, const char *group);

/*
 * Add the union of every node in every group file under ngpath (the "-a" set).
 * The first directory with a given group-file name wins, so a user group
 * shadows a system group of the same name.  Fatal if ngpath is empty.
 */
void	 resolve_all_groups(struct strbuf *sb, const char *ngpath);

/*
 * Read a node-list / working-collective file into the target set, exiting with
 * a diagnostic (naming it with what, e.g. "DSH_LIST") if it cannot be read.
 */
void	 read_list_file(struct strbuf *sb, const char *path, const char *what);

/*
 * Build the default group search path for subdir (e.g. "DSH" or "devices"),
 * used when the dialect's group-path environment variable is unset: the user's
 * XDG config dir ($XDG_CONFIG_HOME/yadsh/<subdir>, else
 * $HOME/.config/yadsh/<subdir>) first, then compiled_default.  Returns a
 * malloc'd string the caller frees; exits on OOM.
 */
char	*default_group_path(const char *subdir, const char *compiled_default);

/*
 * Classify a remote-shell or remote-copy program by its BASENAME (the final
 * path component), so a directory component can never decide the match -- e.g.
 * /home/sshuser/bin/rsh is rsh, not ssh.  These back the dialect parsers'
 * transport decisions: the ssh-only "-p" port flag and "-4"/"-6" family flag,
 * the scp "-P"/"-4"/"-6" copy flags, and the rsync copy mode.
 *
 * ssh and scp are matched EXACTLY (basename == "ssh" / "scp").  The port- and
 * family-flag handling is a yadsh extension with no IBM dsh precedent, so an
 * unrecognised program is treated as non-enforcing -- as rsh/rcp are -- rather
 * than guessed at from a loose match.  rsync is matched by the basename
 * CONTAINING "rsync", honouring the one name rule the AIX DSM dsh spec defines
 * ("if path contains rsync ...") while still ignoring directory components.
 * A NULL program is none of them.
 */
int	 prog_is_ssh(const char *prog);
int	 prog_is_scp(const char *prog);
int	 prog_is_rsync(const char *prog);

#endif /* _targetlist_h */
