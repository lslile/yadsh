# Proxmox VE Context

`PVE` is a bundled **loadable context helper** for `dsh.dsm` that resolves
Proxmox VE guests and nodes into ssh endpoints - so a `dsh.dsm` target can name a
PVE selection ("all guests tagged `web`") instead of a host list. It depends only
on the Python 3 standard library, and almost all resolution is a single
`GET /cluster/resources` API call.

See also **[[Contexts and Node Groups]]** for the general context mechanism, and
**[[dsh.dsm]]** for the dialect.

## Invoking it

The helper runs through `dsh.dsm`, not directly:

```sh
dsh.dsm -N PVE:unistd:tag=web uptime             # guests tagged "web" on cluster "unistd"
dsh.dsm -n PVE:unistd:pool=infra,status=running df -h
dsh.dsm -C PVE -N unistd uptime                  # the whole cluster
dsh.dsm -N PVE:help                              # usage (static, offline)
dsh.dsm -N PVE:unistd:help                       # + unistd's live filters
```

Because `dsh.dsm` treats the first colon of a target as its context separator, a
**filtered** selector must carry the explicit `PVE:` prefix
(`PVE:cluster:filters`). The `-C PVE` default applies only to a colon-free target
(a whole cluster named on its own).

## Selectors

A selector is `[user@]cluster:key=value[,key=value...]`. The `cluster` names a
stanza in the config. Filters are ANDed. Recognized keys:

| Key | Value |
|-----|-------|
| `tag` | a guest tag; accepts a shell glob (`tag=web*`); needs **VM.Audit** |
| `pool` | a resource pool; needs **Pool.Audit** |
| `on` | restrict to guests resident on the named hypervisor node |
| `vmid` | a VM/CT id: exact, or a range - `vmid=100-120`, `vmid=200-` (≥200), `vmid=-150` (≤150) |
| `name` | a guest name; accepts a shell glob (`name=db-??`, `name=web*`) |
| `type` | `qemu` or `lxc` |
| `status` | `running` (default), `stopped`, or `all` |
| `class` | `guest` (default) or `node` (the hypervisors) |

A **bare word** is shorthand for a tag, so `unistd:web` means `unistd:tag=web`. An
empty selector `unistd:` is every running guest. A leading `user@` sets the ssh
login for every host the selector resolves to (overriding the config default and
`dsh.dsm`'s `-l`).

## Configuration

Settings are read from an INI file, user file winning key by key:

1. `~/.config/yadsh/context/PVE.conf` (honoring `$XDG_CONFIG_HOME`) - **must be
   mode 0600**; the only place a `token_secret` may appear.
2. `SYSCONFDIR/yadsh/context/PVE.conf` - system, non-secret cluster definitions.
   `SYSCONFDIR` is `/usr/local/etc` for a default source build and `/etc` for
   the RPMs; `dsh.dsm -N PVE:help` prints the exact path.

A minimal cluster stanza:

```ini
[unistd]
url          = https://pve.unistd.com:8006
token_id     = dsh@pve!yadsh
token_secret = xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx
verify_ssl   = true
user         = root
node_user    = root
; domain     = unistd.com
```

| Key | Meaning |
|-----|---------|
| `url` | PVE API base, e.g. `https://host:8006` |
| `token_id` | API token id, `USER@REALM!TOKENID` |
| `token_secret` | the secret (user file, 0600, only). Or `token_secret_file = /path` (0600) or `token_secret_command = cmd` (e.g. a `pass` lookup) |
| `verify_ssl` | `true` (default) or `false`; `ca_file = /path` sets a custom CA |
| `user` | default ssh login for this cluster's hosts |
| `node_user` | ssh login for `class=node` hosts (defaults to `user`) |
| `domain` | suffix appended to a bare guest name (e.g. `unistd.com`) |

### Mapping tags to a login/port

An optional `[cluster.tags]` section maps a tag to an ssh `user[:port]`, so
resolved hosts carry the right login and port even when the address won't match an
`ssh_config` `Host` pattern:

```ini
[unistd.tags]
db  = postgres
net = root:2222
```

The login and port for a resolved host are chosen in order: a selector `user@`,
then a matching `[cluster.tags]` entry, then `node_user` for `class=node`, then
the cluster `user`.

## Token permissions

The API token needs **VM.Audit** on `/vms` for the `tag` filter and **Pool.Audit**
for the `pool` filter. Without them those fields are absent from the API and the
corresponding filters match nothing.

## Introspection

Name a verb where a selector would go:

| Command | Shows |
|---------|-------|
| `dsh.dsm -N PVE:help` | configuration + usage (offline, no credentials) |
| `dsh.dsm -N PVE:version` | the helper version |
| `dsh.dsm -N PVE:capabilities` | the machine-readable contract (name/version/api/ops/keys) |
| `dsh.dsm -N PVE:unistd:help` | the above **plus** that cluster's live backend version and the filters that will actually match there |
| `dsh.dsm -N PVE:unistd:version` | + that cluster's live Proxmox VE version |

The verb is the final colon-separated word, so an ordinary filter like
`unistd:name=help` is still a resolve selector.

## Failure behavior

A non-zero exit (with a message on stderr) is a **loud failure that aborts the
`dsh.dsm` run** - it never resolves to an empty or partial target set.

## Examples

```sh
dsh.dsm -N PVE:unistd:tag=web uptime                 # tagged guests
dsh.dsm -N PVE:unistd:vmid=100-120 uptime            # a vmid range
dsh.dsm -N 'PVE:unistd:name=db-*' df -h              # a name glob
dsh.dsm -N PVE:unistd:class=node,status=all uptime   # the hypervisors
dsh.dsm -N postgres@unistd:tag=db psql -c '\l'       # override the ssh login
```

## See also

- **[[Contexts and Node Groups]]**, **[[dsh.dsm]]**
