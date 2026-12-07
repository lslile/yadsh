# Security Policy

## Reporting a Vulnerability

Please report security vulnerabilities **privately** through GitHub's
[private vulnerability reporting](https://github.com/lslile/yadsh/security/advisories/new)
— the **Security** tab → **Report a vulnerability**.

Do not open a public issue for a security problem. We will acknowledge the
report, work with you on a fix, and coordinate disclosure.

yadsh runs commands on remote hosts over a user-chosen transport (ssh, rsh,
and friends). Reports about command/argument construction, target resolution,
file distribution (`-e`/`-E`), or context-helper execution are especially
welcome.

## Supported Versions

Security fixes are provided for the current 2.x release series.

| Version | Supported |
| ------- | --------- |
| 2.1.x   | :white_check_mark: |
| < 2.1   | :x: |
