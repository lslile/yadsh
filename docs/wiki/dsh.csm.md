# dsh.csm - the CSM dialect

`dsh.csm` follows the grammar of the IBM **Cluster Systems Management** `dsh`
command (**SA22-7933**). CSM is the lineage bridge between PSSP and DSM, so this
dialect accepts **both** the PSSP working-collective forms (`-w`, `WCOLL`) and the
DSM node forms (`-n`/`-N`/`-a`, `DSH_LIST`) - and adds CSM-style reporting.

> **Watch out:** as in DSM, `-t` is the per-host **timeout** and `-S` selects the
> remote-shell syntax. See **[[Choosing a Dialect]]**.

## Selecting targets

On the command line:

- `-n node_list` - a node list (or `-` to read stdin);
- `-w node_list` - a working collective (or `-` to read stdin);
- `-N nodegroups` - node groups from the group-file search path;
- `-a` - every node in every group (not valid with `-n`/`-w`).

When several are given the results are unioned, and `-n` takes precedence over
`-w` for the base list. If **none** of `-n`/`-w`/`-N`/`-a` is given, the file
named by `DSH_LIST`, else `WCOLL`, is read. A command-line source *replaces* the
environment file rather than adding to it - e.g. `-N` alone selects only those
groups, not the `DSH_LIST`/`WCOLL` contents.

Bracket ranges work as in DSM: `node[1-4,7]`, `n[08-10]`.

### Node groups

yadsh has no CSM cluster database, so `-N`/`-a` resolve group names from a flat
file search path (the user's `~/.config/yadsh/DSH` then the compiled-in system
default; `DSH_NODEGROUP_PATH` replaces the path). See
**[[Contexts and Node Groups]]**.

## Options

| Option | Meaning |
|--------|---------|
| `-n list` \| `-` | node list (or stdin); repeatable, unioned |
| `-w list` \| `-` | working collective (or stdin); `-n` wins when both given |
| `-N nodegroups` | node groups from the search path |
| `-a` | every node in every group (not with `-n`/`-w`) |
| `-f fanout` | max concurrent remote shells (default 64; `1` = serial) |
| `-t timeout` | per-command timeout in seconds (`0` = forever) |
| `-S csh\|ksh` | remote-shell syntax (default `ksh`) |
| `-s` | stream output (unsorted) |
| `-v` | verify each target responds first |
| `-z` | append each target's exit status to its output |
| `-c` | continue sending to a target after a non-zero exit |
| `-i` | prompt before dropping a non-responding target |
| `-m` | print start/finish status lines per target |
| `-L` | do not export the local locale |
| `-l user` | remote user name |
| `-o "opts"` | options for the remote shell (repeatable) |
| `-r shell` | remote-shell program (default `rsh`) |
| `-4` / `-6` | force IPv4 / IPv6 |
| `-q` / `-h` / `-V` | config dump / usage / version |

### Reporting (CSM-only)

| Option | Meaning |
|--------|---------|
| `-R dir` / `--reports dir` | write each target's stdout/stderr to files in a unique subdir under `dir` |
| `--reportName name` | base name for that subdir (default `dsh`) |
| `--noReporting` | disable reporting even if `-R`/`DSH_REPORTS_DIRECTORY` is set |
| `-W` / `--noFileWriting` | disable the per-target files while reporting is otherwise on |
| `--log file` | append a run log to `file` |
| `--noLogging` | disable logging even if `--log`/`DSH_LOG` is set |

## Key environment variables

| Variable | Meaning |
|----------|---------|
| `DSH_LIST` | node-list file (read when no `-n`/`-w`/`-N`/`-a`) |
| `WCOLL` | working-collective file (used when `DSH_LIST` is unset) |
| `DSH_NODEGROUP_PATH` | group-file search path (replaces the default) |
| `DSH_REMOTE_CMD` / `DSH_REMOTE_OPTS` | remote shell / its options |
| `DSH_FANOUT` / `DSH_TIMEOUT` | defaults for `-f` / `-t` |
| `DSH_PATH` | `PATH` exported on each target |
| `DSH_REPORTS_DIRECTORY` / `DSH_LOG` | defaults for `-R` / `--log` |

## Examples

```sh
# PSSP-style working collective
dsh.csm -w node1,node2 uptime

# DSM-style list with a per-host exit-status report
dsh.csm -n node1,node2 -z uptime

# Node groups, streaming output
dsh.csm -s -N webservers df -h

# Node groups, writing per-host report files
dsh.csm -N web,db -R ./reports uname -r
```

## Compatibility

Follows the CSM `dsh` grammar of SA22-7933. Because yadsh has no CSM cluster
database, `-N`/`-a` resolve from a flat group-file path, and `-v` uses an
`ssh`/`rsh` reachability probe rather than `lsnode`. The CSM generated
*summary*-report file is not produced; the per-target output files and the run log
are. See **[[IBM Documentation]]**.

## See also

- **[[dshbak]]**, **[[Contexts and Node Groups]]**
- **[[Choosing a Dialect]]**, **[[dsh.pssp]]**, **[[dsh.dsm]]**
