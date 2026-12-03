# Changelog

Historical change log of the original `dsh` codebase, kept for the record.
User-visible changes for the modern reimplementation are summarized in
[`NEWS.md`](NEWS.md); the complete history is in the git log.

## 1.23
- Clean up the automake dependency for dshbak.
- Fix the contrib `Makefile.am`.
- Allow RPM builds on RHEL 5 (`dsh.spec.in`).
- Add a `string.h` header check in `configure`.

## 1.22
- Finish the 1.21 fix for the resolver coredump.

## 1.21
- Remove small memory leaks found with valgrind.
- Fix a core dump related to `-v` and removing members from the collective on
  the fly.
- Update the dshbak man page.

## 1.20
- Make `remote_argv` dynamic, allowing multiple `-o` arguments on the command
  line.
- Compile cleanly under a strict warning set (`-Wall -pedantic -Wshadow`
  `-Wpointer-arith -Wcast-align -Wmissing-prototypes -Wmissing-declarations`
  `-Wnested-externs -Winline -W`).
- Finalize the `rcmd_pgm` / remote-command handling.
- Add the dsh man page.
- Propagate configure variables into the man pages.
- Add this change log, an INSTALL file, and update the README.
