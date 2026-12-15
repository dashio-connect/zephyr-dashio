# Security policy

## Reporting a vulnerability

Please don't report security problems in a public issue. Report them privately on GitHub:
[Report a vulnerability](https://github.com/dashio-connect/zephyr-dashio/security/advisories/new)
(the repository's **Security** tab, then **Report a vulnerability**). Only the maintainers see it.

Include what you can of:

- the zephyr-dashio version, and the Zephyr or nRF Connect SDK version;
- the connection and the features involved (for example BLE security, MQTT with certificates,
  TCP, OTA);
- how to reproduce it, and what an attacker gains.

We'll acknowledge the report, work on a fix with you, and publish an advisory with the release
that fixes it, crediting you unless you'd rather not be named.

## Supported versions

Fixes go into the next release from `main`. Until 1.0, only the latest release is supported:
update to it to get a fix.

## Scope

This policy covers this library. Vulnerabilities in the Dash app or the Dash server go to
[DashIO](https://dashio.io/contact/); ones in Zephyr, Mbed TLS or the nRF Connect SDK go to those
projects.
