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

#ifndef _context_h
#define _context_h

#include <stddef.h>

/*
 * T15 loadable contexts (DSM dialect).  A non-DSH context NAME is resolved by a
 * helper program $(libexecdir)/yadsh/context/NAME, executed as `NAME <op>` with
 * the selectors fed on stdin (one per line) and the resolved endpoints read
 * back on stdout as [user@]host[:port] lines.  The parser records the targets
 * it could not resolve itself (any NAME: prefix other than the built-in DSH)
 * and then calls context_resolve() once, which batches by context and op, runs
 * each helper exactly once per op, and hands every output line to a callback.
 *
 * The model is deliberately process-based (exec + read stdout), not dlopen:
 * no ABI, language-agnostic, and a helper that wedges or misbehaves cannot
 * corrupt dsh.  Every failure is loud -- a bad context name, an untrusted
 * helper, an API-version mismatch, a non-zero exit, or a timeout aborts the
 * run rather than resolve to an empty or partial collective.
 */

#define CONTEXT_OP_NODES	0	/* -n/-d direct selectors */
#define CONTEXT_OP_GROUPS	1	/* -N/-D group selectors */

/*
 * Record that context `name` (the first namelen bytes of a token) must resolve
 * `selector` (the remainder after the context colon) through op.  Both are
 * copied.  The built-in DSH context is handled by the parser and never recorded
 * here.
 */
void context_add(const char *name, size_t namelen, int op, const char *selector);

/* Non-zero if any helper-context selectors have been recorded. */
int context_pending(void);

/*
 * Resolve every recorded batch.  For each context, negotiate the protocol
 * version once (the static `capabilities` op, offline, no credentials), then
 * run `name nodes` and/or `name groups` feeding that op's selectors on stdin;
 * every non-blank, non-comment stdout line is passed to emit(emit_arg, line).
 * Fail-loud: any error prints to stderr and exits.  Frees the recorded batches
 * (so it is a no-op if called again).
 */
void context_resolve(const struct invocation *inv,
    void (*emit)(void *arg, const char *line), void *emit_arg);

/* Release any recorded-but-unresolved batches (cleanup on an early exit path). */
void context_free(void);

/*
 * Introspection passthrough.  A target CONTEXT:VERB or CONTEXT:CLUSTER:VERB,
 * where VERB is help, version, or capabilities, asks the helper to describe
 * itself rather than resolve targets.  context_add_introspect() records it (the
 * verb is a static string; cluster is the first clusterlen bytes, 0 for the
 * bare form); context_introspect_pending() reports whether one was seen; and
 * context_run_introspect() trust-checks and execs the helper with that op (the
 * cluster, if any, on stdin), copies its stdout to dsh's stdout, and returns
 * the helper's exit status (0 on success).  It is terminal: dsh runs it in
 * place of resolving targets and exits with that status.
 */
void context_add_introspect(const char *name, size_t namelen, const char *verb,
    const char *cluster, size_t clusterlen);
int context_introspect_pending(void);
int context_run_introspect(void);

#endif /* _context_h */
