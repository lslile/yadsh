#!/bin/sh
#
#  Copyright (c) 2005-2026, Larry Lile <lile@users.sourceforge.net>
#  All rights reserved.
#
#  Redistribution and use in source and binary forms, with or without
#  modification, are permitted provided that the following conditions
#  are met:
#  1. Redistributions of source code must retain the above copyright
#     notice unmodified, this list of conditions, and the following
#     disclaimer.
#  2. Redistributions in binary form must reproduce the above copyright
#     notice, this list of conditions and the following disclaimer in the
#     documentation and/or other materials provided with the distribution.
#
#  THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
#  ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
#  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
#  ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
#  FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
#  DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
#  OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
#  HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
#  LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
#  OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
#  SUCH DAMAGE.
#
# dsh-personality.sh -- detect the running yadsh dsh dialect and normalise the
# dialect-specific knobs so a contrib wrapper can stay dialect-blind.
#
# yadsh ships three coinstallable dsh dialects (dsh.pssp, dsh.dsm, dsh.csm)
# that diverge exactly where wrappers reach: which env var/flag selects the
# remote shell, which flag sets the remote syntax, which flag names the working
# collective, and the names of the fanout/path/timeout env vars.  This helper
# hides all of that behind a small, stable interface.
#
# Usage: source this file, then call dsh_personality_detect.  On success it
# sets, for the caller to use:
#
#     DSH_BIN        the dsh binary to run (honours $DSH, else "dsh")
#     DSH_FLAVOR     pssp | dsm | csm
#     DSH_SYNTAX     option(s) requesting a Bourne-ish remote syntax
#                    (pssp: "-t sh"; dsm/csm: "-S ksh") -- splice UNQUOTED
#     DSH_WCOLL_OPT  the working-collective flag (pssp: "-w"; dsm/csm: "-n")
#     DSH_NO_LOCALE  option(s) that suppress the dialect's automatic locale
#                    export (dsm/csm: "-L"; pssp: "", it exports no locale) --
#                    needed when the remote command is not a shell (e.g. a
#                    wrapper that runs ipmitool), so the "LANG=...; export LANG"
#                    prefix does not get prepended to its argument list.  Splice
#                    UNQUOTED.
#
# and defines helper functions that set the right dialect-specific env var:
#
#     dsh_set_rcmd  PROG   select the remote-shell program (ssh, sshpass, ...)
#     dsh_set_timeout  N   per-target timeout, seconds
#     dsh_set_fanout   N   parallel fanout
#     dsh_set_path  VALUE  remote command search PATH
#
# Detection uses `dsh -V', which every yadsh dsh prints as
# "dsh.<dialect> (yadsh) <version>" before it validates its environment, so it
# works even under a broken DSH_* environment.  Override detection with
# DSH_PERSONALITY=pssp|dsm|csm (e.g. for a plain "dsh" too old to carry -V).

dsh_personality_detect() {
	DSH_BIN=${DSH:-dsh}

	if [ -n "${DSH_PERSONALITY}" ]; then
		DSH_FLAVOR=${DSH_PERSONALITY}
	else
		# Field 1 of `dsh -V' is "dsh.<dialect>".
		_dsh_id=`"${DSH_BIN}" -V 2>/dev/null | awk 'NR==1 { print $1 }'`
		case ${_dsh_id} in
		dsh.pssp)	DSH_FLAVOR=pssp ;;
		dsh.dsm)	DSH_FLAVOR=dsm ;;
		dsh.csm)	DSH_FLAVOR=csm ;;
		*)		DSH_FLAVOR= ;;
		esac
	fi

	case ${DSH_FLAVOR} in
	pssp)
		DSH_SYNTAX="-t sh"
		DSH_WCOLL_OPT="-w"
		DSH_NO_LOCALE=""
		;;
	dsm|csm)
		DSH_SYNTAX="-S ksh"
		DSH_WCOLL_OPT="-n"
		DSH_NO_LOCALE="-L"
		;;
	*)
		echo "${0##*/}: cannot determine dsh personality from '${DSH_BIN} -V'" >&2
		echo "${0##*/}: set DSH_PERSONALITY=pssp|dsm|csm, or put a yadsh dsh on PATH" >&2
		return 1
		;;
	esac
	return 0
}

# dsh_set_rcmd PROG -- make dsh use PROG as the remote-shell program, with
# ssh-style (secure) argument handling.  PSSP selects that handling via
# RCMD_PGM=secrshell and names the binary in DSH_REMOTE_CMD; DSM uses
# DSH_NODE_RSH; CSM uses DSH_REMOTE_CMD.
dsh_set_rcmd() {
	case ${DSH_FLAVOR} in
	pssp)	RCMD_PGM=secrshell; DSH_REMOTE_CMD=$1; export RCMD_PGM DSH_REMOTE_CMD ;;
	dsm)	DSH_NODE_RSH=$1; export DSH_NODE_RSH ;;
	csm)	DSH_REMOTE_CMD=$1; export DSH_REMOTE_CMD ;;
	esac
}

# dsh_set_timeout N -- all three dialects read DSH_TIMEOUT.
dsh_set_timeout() {
	DSH_TIMEOUT=$1; export DSH_TIMEOUT
}

# dsh_set_fanout N -- PSSP reads FANOUT; DSM/CSM read DSH_FANOUT.
dsh_set_fanout() {
	case ${DSH_FLAVOR} in
	pssp)		FANOUT=$1; export FANOUT ;;
	dsm|csm)	DSH_FANOUT=$1; export DSH_FANOUT ;;
	esac
}

# dsh_set_path VALUE -- PSSP reads DSHPATH; DSM/CSM read DSH_PATH.
dsh_set_path() {
	case ${DSH_FLAVOR} in
	pssp)		DSHPATH=$1; export DSHPATH ;;
	dsm|csm)	DSH_PATH=$1; export DSH_PATH ;;
	esac
}

# dsh_personality_source -- locate and source this helper from a wrapper.
# Not used here (we are the helper); wrappers inline an equivalent lookup.
