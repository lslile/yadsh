# yadsh — yet another distributed shell

`dsh` (distributed shell) runs a command on many machines in parallel and
prefixes each line of output with the host it came from, so results from
different hosts never interleave. **yadsh** is a small, portable C
reimplementation of the IBM `dsh`/`dshbak` tools (originally from PSSP, later
AIX DSM), with no runtime dependencies beyond a C library and a remote shell.

It fans a command out over a configurable remote shell (`ssh`, `rsh`, or any
`rcmd`-style program), bounds the parallelism with a fanout, and collects each
host's output a line at a time under one lock. It can also serve as a generic
parallel queue for any repeated command.

## Three dialects

yadsh builds one of three command-line grammars, chosen at configure time with
`--enable-dialect`:

| Binary     | Dialect          | Grammar                                                                       |
|------------|------------------|-------------------------------------------------------------------------------|
| `dsh.pssp` | `pssp` (default) | IBM PSSP `dsh` (SA22-7351): `-w`, `WCOLL`, NIS netgroups (`-Y`)                |
| `dsh.dsm`  | `dsm`            | IBM AIX DSM `dsh`: `-n`/`-N`/`-a`, node groups, loadable contexts (`-C`)       |
| `dsh.csm`  | `csm`            | IBM CSM `dsh` (SA22-7933): the PSSP-to-DSM bridge, accepts both `-w` and `-n`/`-N`/`-a` |

All three share one engine and are coinstallable; `make install` also drops a
`dsh` symlink pointing at whichever dialect the build selected as default. See
`man dsh.pssp`, `man dsh.dsm`, `man dsh.csm`, and `man dshbak`, plus
the [Choosing a Dialect](https://github.com/lslile/yadsh/wiki/Choosing-a-Dialect)
guide for a side-by-side "how do I do X in each dialect" (the dialects differ in
sharp spots, e.g. `-t` is the remote
shell *syntax* in PSSP but the per-host *timeout* in DSM and CSM).

## Build

yadsh uses autotools and needs only a C compiler, `make`, and a POSIX threads
library. GNU Readline is used for the interactive shell when present.

```sh
./autogen.sh         # from a git checkout (bootstraps configure); or: autoreconf -i
./configure          # --enable-dialect=pssp (default), =dsm, or =csm
make
make check           # run the test suite
sudo make install
```

See [`INSTALL.md`](INSTALL.md) for requirements and the full set of configure
options.

## Usage

PSSP dialect (`dsh.pssp`, or `dsh` when it is the default build):

```sh
dsh -w host1,host2,host3 uptime           # explicit host list
dsh -w @infra uname -srm | dshbak -c      # a NIS netgroup, collated
WCOLL=~/nodes dsh -f 1 ./patch.sh         # host list from a file, run serially
```

DSM dialect (`dsh.dsm`):

```sh
dsh.dsm -n node1,node2 uptime             # explicit nodes
dsh.dsm -n 'node[1-9]' uptime             # bracketed noderange
dsh.dsm -N web,db rpm -q kernel | dshbak -c   # node groups, collated
dsh.dsm -a df -h /                        # every group on the search path
dsh.dsm -n node1,node2 -e ./check.sh --quick  # ship and run a local script
```

CSM dialect (`dsh.csm`) is the bridge: it takes the PSSP `-w` and the DSM
`-n`/`-N`/`-a` forms interchangeably, and adds CSM reporting (`-R`):

```sh
dsh.csm -w node1,node2 uptime             # PSSP-style working collective
dsh.csm -n node1,node2 -z uptime          # DSM-style list, with an exit-status report
dsh.csm -N web,db -R ./reports uname -r   # node groups, writing per-host reports
```

`dshbak` groups `host: line` output per host: `-c` coalesces hosts with
identical output, `-x` prints a compact one-line-per-host form.

## Loadable contexts (DSM)

The DSM dialect can resolve targets through pluggable **context** helpers, not
only flat node-group files. The bundled `PVE` context resolves Proxmox VE
guests and nodes into ssh endpoints:

```sh
dsh.dsm -N PVE:unistd:tag=web uptime          # guests tagged "web" on cluster "unistd"
dsh.dsm -N PVE:unistd:vmid=100-120 uptime     # a vmid range
dsh.dsm -N 'PVE:unistd:name=db-*' df -h       # a name glob
dsh.dsm -N PVE:help                           # the helper's own documentation
```

A context is just a trusted program in the context directory that reads
selectors on standard input and prints `[user@]host[:port]` endpoints; see
`man dsh.context.pve` and the CONTEXTS section of `dsh.dsm(1)`.

## Contrib wrappers

`contrib/` ships small wrappers that detect the installed dialect and drive
`dsh` for common jobs:

- `sdsh` — `dsh` over key-only `ssh`, strict host-key checking by default.
- `dshpass` — `dsh` over password `ssh` (via `sshpass`), for freshly imaged
  hosts that share one login and have no keys yet.
- `dipmi` — fan `ipmitool` (power, SOL, SDR/SEL) out over a BMC list.
- `dldapsearch` / `dldapcheck` — one LDAP query across replicas: `dldapsearch`
  shows each server's results (pipe into `dshbak -c`), `dldapcheck` reports
  whether the replicas agree.

See [`contrib/README.wrappers`](contrib/README.wrappers) and the per-tool
READMEs in `contrib/`.

## Portability

Builds on Linux and the \*BSDs, and on Enterprise Linux back to EL7
(gcc 4.8.5, glibc 2.17). Continuous integration covers Ubuntu, AlmaLinux
8/9/10, and FreeBSD/OpenBSD/NetBSD, with AddressSanitizer, UndefinedBehavior,
and ThreadSanitizer lanes.

## Status

Nearing its first modern release. The feature set is stable and tested across
all three dialects; the engine, the dialects, file distribution, NIS netgroup
resolution, device targets (`-d`/`-D`/`-A`), and loadable contexts are all in
active use. Still to come: loadable *device* context helpers — device targets
themselves work today through the built-in device groups, only resolving them
through a context plugin is deferred. Issues and pull requests are welcome.

## License

BSD 2-Clause — see [`LICENSE`](LICENSE). Every source file carries the full
notice.
