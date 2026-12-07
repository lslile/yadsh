# dsh.pssp - the PSSP dialect

`dsh.pssp` follows the grammar of the IBM PSSP `dsh` command (Command and
Technical Reference, Volume 1, **SA22-7351**). It is the default build, so
`dsh` is `dsh.pssp` unless another dialect was selected at configure time.

> **Watch out:** in this dialect `-t` sets the remote-shell *syntax*
> (`csh|tcsh|sh|ksh`), **not** a timeout. For a deadline, set `DSH_TIMEOUT` in
> the environment. See **[[Choosing a Dialect]]**.

## Selecting the working collective

The *working collective* is the set of hosts. Three ways to name it:

```sh
dsh -w host1,host2,host3 CMD      # comma-separated, no whitespace
echo -e "host1\nhost2" | dsh -w - CMD   # one per line on stdin, end with Ctrl-D
WCOLL=~/nodes dsh CMD             # a file, one host/netgroup per line
```

A `WCOLL` file ignores blank lines and lines starting with `#`. Netgroups are
named with a leading `@` (resolved via NIS).

## Options

| Option | Meaning |
|--------|---------|
| `-w {host\|@netgroup},...` \| `-w -` | working collective (list, or `-` to read stdin) |
| `-f fanout` | max hosts contacted in parallel (default 64; `-f 1` = serial) |
| `-l login_name` | remote user name (default: local user) |
| `-t csh\|tcsh\|sh\|ksh` | remote-shell **syntax** for exported variables (default `csh`) |
| `-o "flags"` | extra args for the remote-shell program; repeatable |
| `-Y domain` | resolve `@netgroup` in a named NIS domain (see below) |
| `-4` / `-6` | force IPv4 / IPv6 address family |
| `-v` | ping-verify each host before adding it |
| `-c` | continue: keep sending to hosts that fail or exit non-zero (default drops them) |
| `-i` | show the collective and fanout before each command |
| `-q` | print the resolved collective and fanout, then exit |
| `-d` / `-D` | set `rsh`'s `-f` / `-F` flag (rsh only) |
| `-h` / `-V` | usage / version |

`-V` prints `dsh.pssp (yadsh) VERSION` - the leading token lets a wrapper detect
the dialect. (`-V` is a yadsh extension; IBM PSSP `dsh` has none.)

## Key environment variables

| Variable | Meaning |
|----------|---------|
| `WCOLL` | working-collective file |
| `FANOUT` | default fanout (overridden by `-f`) |
| `DSH_TIMEOUT` | per-command deadline in seconds (default 180) |
| `DSHPATH` | `PATH` to set on the remote side; set-but-empty means set none |
| `DSH_REMOTE_CMD` | remote-exec program (e.g. `rsh`, `ssh`) |
| `RCMD_PGM` | remote-exec type: `rsh` or `secrshell` (ssh family) |
| `HN_METHOD` | `initial` (as typed, default) or `reliable` (canonical FQDN) |

## NIS netgroups and foreign domains (`-Y`)

`-Y <domain>` resolves `@netgroup` collectives in a named NIS domain instead of
the host's bound domain, following nested netgroups via `yp_match`. Only one
`-Y` is allowed. This needs NIS/yp client support at build time; where that is
unavailable (e.g. EL9+), `-Y` to a non-default domain fails with an error.

```sh
dsh -Y corp -w @admins uptime
```

## Examples

```sh
# Run on three hosts named on the command line
dsh -w host1,host2,host3 uptime

# Expand a netgroup and collate identical output
dsh -w @infra uname -srm | dshbak -c

# Just show the collective and fanout, run nothing
dsh -q -w @infra

# Run serially (fanout 1) against a collective from a file
WCOLL=~/nodes dsh -f 1 ./patch.sh

# Use ssh instead of rsh
RCMD_PGM=secrshell dsh -w host1,host2 hostname
```

## Compatibility

Follows IBM PSSP `dsh` (SA22-7351); that page is authoritative (see
**[[IBM Documentation]]**). `-a`, `-G`, and `-N` are not implemented - they are
specific to the PSSP System Data Repository. `dsh.pssp` has no `-z`; exit-status
display is a DSM/CSM feature.

## See also

- **[[dshbak]]** - collate and format output.
- **[[Choosing a Dialect]]**, **[[dsh.dsm]]**, **[[dsh.csm]]**.
- **[[IBM Documentation]]** - the SA22-7351 `dsh` page.
