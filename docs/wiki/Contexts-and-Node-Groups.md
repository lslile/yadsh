# Contexts and Node Groups

A **context** is the scheme by which a target name is resolved into actual hosts.
This is a **DSM-dialect** feature (`dsh.dsm`). The built-in `DSH` context reads
flat node-group files; other contexts are loadable helper programs that resolve
against an external inventory (for example the **[[Proxmox Context]]** helper).

> CSM (`dsh.csm`) also resolves `-N`/`-a` from a flat group-file path, but has no
> loadable-context mechanism. PSSP (`dsh.pssp`) uses NIS netgroups instead.

## The built-in `DSH` context (node groups)

`-N group` and `-a` resolve group names against **`DSH_NODEGROUP_PATH`**, a
colon-separated list of directories. Each group is a flat file of targets, one
per line; blank lines and `#` comments are ignored.

When `DSH_NODEGROUP_PATH` is unset, the path falls back to:

1. the user's `~/.config/yadsh/DSH` (honoring `$XDG_CONFIG_HOME`), then
2. the compile-time system directory (`SYSCONFDIR/yadsh/DSH`, set by
   `--with-nodegroup-path`).

Directories are searched in order, so a user's group file **shadows** a system one
of the same name. An explicitly empty `DSH_NODEGROUP_PATH` disables the default and
leaves `-N`/`-a` with nothing to search.

### Group file format

A line is an endpoint of the form `[user@]host[:port]`:

```
# ~/.config/yadsh/DSH/web
web1.example.com
web2.example.com
deploy@web3.example.com        # per-host login
web4.example.com:2222          # per-host port (needs an ssh-style remote shell)
```

A leading `user@` sets the remote-shell login for that host (overriding `-l`); a
trailing `:port` sets its port (requires an ssh-style shell that spells the port
`-p`; a shell with no port option rejects a port, fail-loud).

```sh
dsh.dsm -N web uptime           # expand the "web" group
dsh.dsm -a df -h /              # every group on the path
dsh.dsm -N DSH:web uptime       # name the context explicitly
```

## Loadable helper contexts

Any context name other than `DSH` selects a **loadable helper**: a program of
that name in the trusted context directory (`LIBEXECDIR/yadsh/context`, set by
`--with-context-path`). yadsh runs it as `NAME nodes` (for `-n`) or `NAME groups`
(for `-N`), passes the selectors on stdin, and reads `[user@]host[:port]`
endpoints from its stdout. The helper owns its own selector grammar, config, and
credentials - yadsh only executes it and reads its output.

Select a helper per target with a `context:selector` prefix, or make it the
default with `-C NAME` / `DSH_CONTEXT`:

```sh
dsh.dsm -N PVE:unistd:tag=web uptime     # per-target prefix
dsh.dsm -C PVE -N unistd uptime          # PVE as the default context
```

### Safety model

- The helper and its directory must be owned by root or by you, and not group- or
  world-writable, or the run fails loud.
- A `dsh.dsm` running as root uses **only** the compiled-in directory.
- Any helper error - unknown context, untrusted helper, protocol-version
  mismatch, non-zero exit, or timeout (`DSH_CONTEXT_TIMEOUT`, default 60s) -   **aborts** the run rather than resolving to a partial target set.

### A note on colons

On the command line the **first colon** of a target is the context separator. So
a command-line target may not itself contain a colon, and IPv6 address literals
are not valid as bare command-line targets - use a hostname or a group. The
`user@` and `:port` are read only from a *resolved* endpoint (a group-file line or
helper output), never from a bare command-line token.

## Device groups (DSM)

Devices have their own parallel group mechanism: `-D group` / `-A` resolve against
**`DSH_DEVICEGROUP_PATH`** (default `~/.config/yadsh/devices` then
`SYSCONFDIR/yadsh/devices`, set by `--with-devicegroup-path`). This is a yadsh
extension - the IBM DSH context has no device groups. Resolving devices through a
*loadable* context helper is not yet supported. See device targets in
**[[dsh.dsm]]**.

## See also

- **[[Proxmox Context]]** - the bundled PVE helper.
- **[[dsh.dsm]]** - the dialect that uses contexts.
