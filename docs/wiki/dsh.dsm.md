# dsh.dsm - the DSM dialect

`dsh.dsm` follows the grammar of the IBM AIX **Distributed Systems Management**
(DSM) `dsh` command. It is the richest dialect: it adds loadable contexts,
file distribution, environment export control, and a separate *device* target
class.

> **Watch out:** here `-t` is the per-host **timeout** in seconds, and `-S`
> selects the remote-shell syntax - the reverse of PSSP. See
> **[[Choosing a Dialect]]**.

## Selecting targets

The target list is the union of:

- `-n node_list` - comma/space-separated nodes (repeatable), with bracket ranges;
- `-N nodegroups` - node groups resolved on `DSH_NODEGROUP_PATH`;
- `-a` - every node in every group on the path.

If no targets are given on the command line, the file named by `DSH_NODE_LIST`
is read (one per line; blank lines and `#` comments ignored).

### Bracket ranges

A token may contain one bracketed numeric range or list. The low bound sets the
zero-pad width:

```sh
dsh.dsm -n 'node[1-4,7]' uptime   # node1 node2 node3 node4 node7
dsh.dsm -n 'n[08-10]' uptime      # n08 n09 n10
```

### Node groups and contexts

`-N` group names resolve through a **context**. The default built-in `DSH`
context reads flat group files from a search path; other contexts are loadable
helper programs (e.g. Proxmox VE). A per-target `context:selector` prefix picks a
context for that target. This is a big topic - see **[[Contexts and Node Groups]]**
and **[[Proxmox Context]]**.

## Options

| Option | Meaning |
|--------|---------|
| `-n node_list` | node targets (repeatable, bracket ranges) |
| `-N nodegroups` | node groups (via a context) |
| `-a` | every node in every group on the path |
| `-C context` | default context for unprefixed targets (default `DSH`) |
| `-f fanout` | max concurrent remote shells (default 64; `1` = serial) |
| `-t timeout` | per-command deadline in seconds (default: wait forever) |
| `-S csh\|tcsh\|sh\|ksh` | remote-shell syntax (default `ksh`) |
| `-s` | stream output as it arrives (unsorted) instead of per-target blocks |
| `-v` | ping-verify targets first |
| `-i` / `--notify` | interactive: prompt on a non-responding or timed-out target (needs `-v` and/or `-t`) |
| `-z` | report each target's exit status (incl. zero) |
| `-c` / `--continue` | keep a target after a non-zero exit |
| `-Q` / `--silent` | don't echo target output to the console (files/log still written) |
| `-F dir` / `--output dir` | also copy each target's stdout/stderr into `dir` |
| `--log file` | append this run's output to `file` |
| `-m` / `--monitor` | print a `dsh>` status line as targets start/finish |
| `-T` / `--trace` | print resolved settings and the actual remote command per target |
| `-L` / `--no-locale` | do not export the local locale to targets |
| `-l user` | remote user name |
| `-o "opts"` | options for the node remote shell |
| `-r shell` | node remote shell (overrides `DSH_NODE_RSH`) |
| `-X[list]` | ignore `DSH_*` env vars (or keep only the named ones) |
| `-4` / `-6` | force IPv4 / IPv6 |
| `-e` / `--execute` | treat the command as a local script to ship and run (see below) |
| `-E file` / `--environment file` | ship an env file and source it before the command |
| `-q` / `-V` / `-h` | config dump / version / usage |

## Device targets

Devices are a second target class, reached by their own remote shell with the
command sent as one raw line - no `DSH_PATH`/locale export and no `-e`/`-E`. A
device can be network equipment whose "shell" is a vendor CLI.

| Option | Meaning |
|--------|---------|
| `-d device_list` | device targets (device analog of `-n`) |
| `-D devicegroups` | device groups on `DSH_DEVICEGROUP_PATH` |
| `-A` | every device in every device group |
| `-O "opts"` | options for the device remote shell |
| `--device-rsh shell` | device remote shell (default: the node shell) |

Nodes and devices may be combined in one run; a name may not be both. (Resolving
devices through a loadable context helper is not yet supported - only the
built-in `DSH` device groups.)

## File distribution: `-e` and `-E`

- **`-e` / `--execute`** treats the command as a **local script or binary**: it
  is copied to a random `/tmp/yadsh.*` path on each target, made executable, and
  run there with its arguments. It honors its own `#!` line, so shell/Perl/Python
  scripts and compiled binaries all work.
- **`-E file`** ships a local **environment file** and sources it before the
  command (Bourne `VAR=value; export VAR`, or `setenv VAR value` under `-S csh`).

The copy uses a real copy program (`DSH_NODE_RCP` - `scp`/`rcp`, or `rsync` if
the program name contains `rsync`). A target whose copy fails is reported,
skipped, and counts toward the exit status. As with IBM `dsh`, copied files are
**not** removed afterward; the distinctive `/tmp/yadsh.*` name makes them easy to
find and clean up.

```sh
# Ship and run a local script, passing it arguments
dsh.dsm -n node1,node2 -e ./patch-check.sh --quick

# Export an env file first, forcing rsync as the copy program
DSH_NODE_RCP=rsync dsh.dsm -a -E ./build.env make -C /src
```

## Key environment variables

| Variable | Meaning |
|----------|---------|
| `DSH_NODE_LIST` | node-list file when no targets are named (replaces PSSP's `WCOLL`) |
| `DSH_NODEGROUP_PATH` | colon-separated dirs of node-group files (`-N`/`-a`) |
| `DSH_NODE_RSH` / `DSH_NODE_OPTS` | node remote shell / its options |
| `DSH_DEVICE_LIST` / `DSH_DEVICEGROUP_PATH` | device analogs |
| `DSH_DEVICE_RSH` / `DSH_DEVICE_OPTS` | device remote shell / its options |
| `DSH_NODE_RCP` | remote copy program for `-e`/`-E` |
| `DSH_CONTEXT` | default context (default `DSH`) |
| `DSH_CONTEXT_TIMEOUT` | seconds a helper context may run (default 60) |
| `DSH_ENVIRONMENT` | default env file (like `-E`) |
| `DSH_FANOUT` / `DSH_TIMEOUT` / `DSH_SYNTAX` | defaults for `-f` / `-t` / `-S` |
| `DSH_PATH` | `PATH` set on the target (unset/empty = none) |
| `DSH_OUTPUT` / `DSH_LOG` | defaults for `-F` / `--log` |

## Examples

```sh
# Explicit node list
dsh.dsm -n node1,node2,node3 uptime

# Node groups, collate identical output
dsh.dsm -N web,db rpm -q kernel | dshbak -c

# Every group, or a bracket range
dsh.dsm -a df -h /
dsh.dsm -n 'node[1-9]' uptime

# 10s timeout, prompt on a non-responding or timed-out node
dsh.dsm -t 10 -v -i -n n1,n2 ./slow.sh

# Read targets from a file, Bourne syntax on the remote side
DSH_NODE_LIST=~/nodes dsh.dsm -S sh uname -a

# Resolve targets through the Proxmox VE context
dsh.dsm -N PVE:unistd:tag=web uptime
```

## Compatibility

Follows the IBM AIX DSM `dsh` grammar for node and device targets. The DSM/CSM/NIM
reporting and monitoring backend is not implemented (those options are rejected,
not silently accepted). The **context mechanism** and **device groups** are yadsh
extensions with no IBM DSM counterpart. See **[[IBM Documentation]]**.

## See also

- **[[Contexts and Node Groups]]**, **[[Proxmox Context]]**
- **[[dshbak]]**, **[[Choosing a Dialect]]**, **[[dsh.pssp]]**, **[[dsh.csm]]**
