# dshbak - format and collate dsh output

`dsh` prefixes every output line with `host: `. `dshbak` reads that stream on
standard input and reformats it **grouped by host**, each host's output under a
header naming it. It is a filter - always used on the right of a pipe from `dsh`.

```sh
dsh -w host1,host2,host3 CMD | dshbak        # per-host blocks, sorted
```

Header rules are drawn to the terminal width when stdout is a terminal, and to a
fixed 78 columns when stdout is a pipe or file (so redirected output is stable).

## Options

| Option | Meaning |
|--------|---------|
| (none) | one block per host, in sorted order |
| `-c` | **collapse** identical output: hosts with the same output share one block |
| `-x` | **compact**: no headers; each line prefixed `host: `, hosts sorted (may not be combined with `-c`) |

## Examples

Collapse identical output (great for "are these all the same?" checks):

```
$ dsh -w grainger,peacock,grace,slocombe -- uname -srm | dshbak -c
HOSTS ------------------------------------------------------------
grace     slocombe
------------------------------------------------------------------
Linux 2.4.21-27.0.2.ELsmp i686
HOSTS ------------------------------------------------------------
grainger
------------------------------------------------------------------
Linux 2.4.9-e.24enterprise i686
HOSTS ------------------------------------------------------------
peacock
------------------------------------------------------------------
Linux 2.4.9-e.40smp i686
```

Default (one block per host, nothing collapsed):

```
$ dsh -w grainger,peacock -- uname -srm | dshbak
HOSTS ------------------------------------------------------------
grainger
------------------------------------------------------------------
Linux 2.4.9-e.24enterprise i686
HOSTS ------------------------------------------------------------
peacock
------------------------------------------------------------------
Linux 2.4.9-e.40smp i686
```

Compact, one line per host:

```
$ dsh -w grainger,peacock -- uname -s | dshbak -x
grainger: Linux
peacock: Linux
```

## Notes

- `dshbak` is dialect-agnostic - pipe `dsh.pssp`, `dsh.dsm`, or `dsh.csm` into it
  the same way.
- It is a C reimplementation; no Perl or `Digest::MD5` dependency. `-c` matches
  IBM PSSP `dshbak`; `-x` matches the later IBM DSM `dshbak`.

## See also

- **[[dsh.pssp]]**, **[[dsh.dsm]]**, **[[dsh.csm]]**, **[[Choosing a Dialect]]**
