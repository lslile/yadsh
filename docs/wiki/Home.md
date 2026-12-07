# yadsh - yet another distributed shell

`dsh` (distributed shell) runs a command on many machines in parallel and
prefixes each line of output with the host it came from, so results from
different hosts never interleave. **yadsh** is a small, portable C
reimplementation of the IBM `dsh`/`dshbak` tools (originally from PSSP, later
AIX DSM and CSM), with no runtime dependencies beyond a C library and a remote
shell.

It fans a command out over a configurable remote shell (`ssh`, `rsh`, or any
`rcmd`-style program), bounds the parallelism with a *fanout*, and collects each
host's output a line at a time under one lock.

## Three dialects, one engine

yadsh builds one of three command-line grammars, chosen at configure time with
`--enable-dialect`. All three are coinstallable and share the same engine,
fanout, output collation (`dshbak`), and remote-shell plumbing - only the
command grammar differs.

| Binary     | Dialect          | Lineage / grammar                                             | Reference |
|------------|------------------|--------------------------------------------------------------|-----------|
| `dsh.pssp` | `pssp` (default) | IBM PSSP (SA22-7351): `-w`, `WCOLL`, NIS netgroups (`-Y`)     | [[dsh.pssp]] |
| `dsh.dsm`  | `dsm`            | IBM AIX DSM: `-n`/`-N`/`-a`, loadable contexts, file dist     | [[dsh.dsm]] |
| `dsh.csm`  | `csm`            | IBM CSM (SA22-7933): the PSSP↔DSM bridge, both target forms   | [[dsh.csm]] |

`make install` also drops a `dsh` symlink pointing at whichever dialect the
build selected as the default.

> **Not sure which to use?** See **[[Choosing a Dialect]]** - and note the one
> trap up front: `-t` is the remote-shell *syntax* in PSSP but the per-host
> *timeout* in DSM and CSM.

## Quick start

```sh
# PSSP (default build): explicit host list
dsh -w host1,host2,host3 uptime

# DSM: node groups, output collated
dsh.dsm -N web,db rpm -q kernel | dshbak -c

# CSM: DSM-style list with a per-host exit-status report
dsh.csm -n node1,node2 -z uptime
```

## Where to go next

- **[[Installation]]** - build it and pick a dialect.
- **[[Choosing a Dialect]]** - the side-by-side "how do I do X in each dialect".
- Per-dialect references: **[[dsh.pssp]]**, **[[dsh.dsm]]**, **[[dsh.csm]]**.
- **[[dshbak]]** - collate and format the output.
- **[[Contexts and Node Groups]]** - group files and loadable resolvers (DSM).
- **[[Proxmox Context]]** - resolve Proxmox VE guests as targets (DSM).
- **[[Contrib Wrappers]]** - `sdsh`, `dshpass`, `dipmi`, `dldapsearch`.
- **[[IBM Documentation]]** - the authoritative IBM manuals each dialect follows.

## Project

- Source & releases: https://github.com/lslile/yadsh
- Report a problem: https://github.com/lslile/yadsh/issues
- License: BSD 2-Clause.
