#!/usr/bin/env python3
"""Expand a NIS netgroup to a comma-separated host list, with no NIS join.

The deep GitLab CI lane runs in a stock, unprivileged container that is not
joined to the NIS domain: it cannot set the domainname (needs CAP_SYS_ADMIN)
and runs no ypbind.  A direct `ypcat -h <server> -d <domain> netgroup` query
works in that environment with no binding file, so we dump the whole netgroup
map once here and resolve the requested group ourselves, following nested
netgroup references.

Only the host field of each (host,user,domain) triple is used; the user and
domain fields are authorization predicates, never a login identity, so they
are deliberately ignored (matching dsh's own resolver).

Usage:
    expand-netgroup.py --domain unistd.com --server nis.unistd.com build
Prints the hosts comma-separated on stdout.  Exits non-zero if ypcat fails or
the group resolves to no hosts.
"""

import argparse
import re
import subprocess
import sys


def load_map(domain, server):
    """Return {netgroup_name: raw_member_string} from `ypcat -k`."""
    try:
        # Note: stdout=PIPE + universal_newlines (not capture_output/text) so
        # this runs on the EL8 image's Python 3.6 as well as newer.
        out = subprocess.run(
            ["ypcat", "-k", "-d", domain, "-h", server, "netgroup"],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            universal_newlines=True,
        ).stdout
    except FileNotFoundError:
        sys.exit("expand-netgroup: ypcat not found (install yp-tools)")
    except subprocess.CalledProcessError as e:
        sys.exit("expand-netgroup: ypcat failed: %s" % (e.stderr.strip(),))

    netmap = {}
    for line in out.splitlines():
        line = line.strip()
        if not line:
            continue
        # "key member member ..."  -- key is the first whitespace token.
        parts = line.split(None, 1)
        key = parts[0]
        netmap[key] = parts[1] if len(parts) > 1 else ""
    return netmap


def expand(name, netmap, seen, hosts):
    """Recursively collect hosts from a netgroup, following references."""
    if name in seen:
        return
    seen.add(name)
    members = netmap.get(name)
    if members is None:
        sys.stderr.write("expand-netgroup: warning: netgroup %r not found\n"
                         % (name,))
        return
    # (host,user,domain) triples first -- take only the host field.  Parse the
    # parenthesized groups explicitly (not by whitespace-splitting) so a triple
    # with internal spaces, e.g. "( host1, , )", still yields its host.
    for inner in re.findall(r"\(([^)]*)\)", members):
        host = inner.split(",", 1)[0].strip()
        if host and host not in hosts:
            hosts.append(host)
    # Whatever remains outside the parentheses is a nested netgroup reference.
    for ref in re.sub(r"\([^)]*\)", " ", members).split():
        expand(ref, netmap, seen, hosts)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--domain", required=True, help="NIS domain to query")
    ap.add_argument("--server", required=True, help="NIS server (ypcat -h)")
    ap.add_argument("netgroup", help="netgroup to expand")
    args = ap.parse_args()

    netmap = load_map(args.domain, args.server)
    hosts = []
    expand(args.netgroup, netmap, set(), hosts)
    if not hosts:
        sys.exit("expand-netgroup: %r resolved to no hosts" % (args.netgroup,))
    print(",".join(hosts))


if __name__ == "__main__":
    main()
