# IBM Documentation

Each yadsh dialect is built to match a specific, authoritative IBM `dsh` manual.
Those manuals are the specification for the grammar; yadsh follows them "no more,
no less" (with documented exceptions where a feature has no backend on a generic
host). The links below are the references each dialect adheres to.

## PSSP - `dsh.pssp`

**IBM PSSP (Parallel System Support Programs for AIX) Command and Technical
Reference, Volume 1 (SA22-7351)** - the `dsh` command. PSSP's last release was
3.5, so this is effectively the final edition.

- `dsh` page: http://ps-2.kev009.com/pssp/cmdsv1/am0crmst08.html#HDRDSH
- Volume 1 table of contents: http://ps-2.kev009.com/pssp/cmdsv1/am0crmst02.html

See **[[dsh.pssp]]**.

## DSM - `dsh.dsm`

**IBM AIX Distributed Systems Management (DSM) `dsh`**, in the AIX Commands
Reference. DSM ships in AIX (filesets `dsm.core` / `dsm.dsh`), so the current AIX
release is canonical.

- AIX 7.3: https://www.ibm.com/docs/en/aix/7.3.0?topic=d-dsh-command
- AIX 7.2 (older copy): https://www.ibm.com/docs/ssw_aix_72/d_commands/dsh.html

See **[[dsh.dsm]]**.

## CSM - `dsh.csm`

**IBM Cluster Systems Management for Linux, Command and Technical Reference,
v1.3.2 (SA22-7933-01)** - the `dsh` command (around p. 54). Products 5765-E88 /
5765-G16.

- PDF: https://public.dhe.ibm.com/eserver/xseries/am7cl100.pdf

See **[[dsh.csm]]**.

## Lineage

The `dsh` family evolved **PSSP → CSM → DSM (AIX)**. CSM is the bridge: it accepts
both the PSSP working-collective forms and the DSM node forms, which is why
`dsh.csm` takes both. For a side-by-side of how the grammars differ, see
**[[Choosing a Dialect]]**.

> Note: **pdsh** is a separate, non-IBM tool. It is useful for comparison but is
> **not** an authority for any yadsh dialect's grammar.
