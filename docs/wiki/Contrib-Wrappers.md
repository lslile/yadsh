# Contrib Wrappers

`contrib/` ships small wrapper scripts that detect the installed dialect (via a
shared `dsh-personality.sh`) and drive `dsh` for common jobs. They work with
whichever dialect you installed.

See [`contrib/README.wrappers`](https://github.com/lslile/yadsh/blob/main/contrib/README.wrappers)
and the per-tool READMEs in `contrib/` for full details.

## sdsh - dsh over key-only ssh

Runs `dsh` configured for `ssh` with **strict host-key checking** by default. Use
it as your everyday secure `dsh` where hosts have your key installed.

```sh
sdsh -w host1,host2 uptime         # (target syntax follows the installed dialect)
```

Host-key checking is strict unless you opt out with `DSH_INSECURE_HOSTKEY`.

## dshpass - dsh over password ssh

Runs `dsh` over `ssh` with password auth (via `sshpass`), for **freshly imaged
hosts** that share one login and have no keys installed yet. Handy for the
bootstrap step before you push keys.

> Intended for initial provisioning on a trusted network. Prefer `sdsh` (keys)
> for normal operations.

## dipmi - fan ipmitool over a BMC list

Runs `ipmitool` (power, SOL, SDR/SEL, etc.) across a list of BMCs in parallel - `dsh` for out-of-band management.

```sh
dipmi -w bmc1,bmc2 power status
```

## dldapsearch / dldapcheck - one LDAP query across replicas

- **`dldapsearch`** runs one LDAP query against every replica and shows each
  server's results (pipe into `dshbak -c` to see where they differ).
- **`dldapcheck`** runs the query across replicas and reports **whether they
  agree** - a quick replication-consistency check.

```sh
dldapsearch ... | dshbak -c        # compare replica contents
dldapcheck  ...                    # do the replicas agree?
```

Both pass standard `ldapsearch` options through.

## See also

- **[[dsh.pssp]]**, **[[dsh.dsm]]**, **[[dsh.csm]]**, **[[dshbak]]**
