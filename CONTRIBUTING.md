# Contributing to zephyr-dashio

Thanks for helping. Bug reports, fixes, new samples and docs are all welcome. This page covers
how to report a problem, how to send a change, and what a change needs before it's merged.
[CLAUDE.md](CLAUDE.md) describes the code: where things are, how a message flows, and how to build
and test it.

## Questions and help

For questions about using the library or the Dash app, ask on
[Discord](https://discord.gg/fqvhNV3GQB). Problems with the Dash app, the Dash server or your
account go to [DashIO](https://dashio.io/contact/), not this repository.

## Reporting a bug

Open an [issue](https://github.com/dashio-connect/zephyr-dashio/issues/new/choose) with the bug
report form. The most useful reports include:

- the zephyr-dashio version (the console logs it at start) and the Zephyr or nRF Connect SDK
  version;
- the board, and the connection: BLE, TCP, MQTT, serial or LTE;
- what you did, what you expected, and what happened;
- the device's log, with `CONFIG_DASHIO_LOG_LEVEL_DBG=y` if you can, and the build's warnings or
  errors.

A security problem is different: report it privately, as [SECURITY.md](SECURITY.md) describes.

## Sending a change

1. For anything larger than a small fix, open an issue first to agree the approach.
2. Fork the repository and branch from `main`.
3. Make the change in the library's style (below), with tests where the code has them.
4. Add a line for each user-visible change under `## Unreleased` at the top of
   [CHANGELOG.md](CHANGELOG.md), listing anything that breaks existing applications.
5. Sign off every commit (below).
6. Open a pull request against `main`. Say `Closes #N` for the issue it completes.

Releases are made by the maintainers when a change is merged: they choose the version and tag it.

## Sign-off (DCO)

Every commit needs a `Signed-off-by` line, certifying the
[Developer Certificate of Origin](https://developercertificate.org/): that you wrote the change, or
otherwise have the right to submit it under the project's license (Apache-2.0). It's the same rule
as Zephyr's. Add it with `git commit -s`:

```text
Signed-off-by: Your Name <your.email@example.com>
```

The name and email must match the commit's author. To sign off commits you've already made,
`git rebase --signoff main`, then force-push your branch.

## Coding style

The library follows the
[Zephyr coding style](https://docs.zephyrproject.org/latest/contribute/guidelines.html#coding-style):
tabs, 100 columns, Zephyr's naming. Format C code with the repository's `.clang-format`
(`clang-format -i <file>`).

Beyond formatting:

- The library builds on Zephyr `main` and on the latest nRF Connect SDK release. Where an API has
  been renamed, use the spelling both accept.
- Use Zephyr's own facilities (net_buf, zbus, k_mem_slab, settings, the JSON library, Kconfig)
  before writing infrastructure.
- Avoid dynamic allocation: use static pools sized from Kconfig, and return `-ENOMEM` when they run
  out.
- The samples build without warnings. A new warning from the library is a bug.
- The protocol's behaviour follows [python-dashio](https://github.com/dashio-connect/python-dashio):
  check it before inventing anything.

## Tests

The host tests run on Linux or macOS with a C compiler, python3 and gperf, and need no board.
CI runs them on every pull request; run them before you push:

```sh
export ZEPHYR_BASE=<your zephyr tree>              # for pkg_host and tasks_host
export PYTHON_DASHIO=<a python-dashio checkout>    # for pkg_host and display_host
tests/pkg_host/run.sh
tests/ble_security_host/run.sh
tests/tasks_host/run.sh
tests/rx_host/run.sh
tests/display_host/run.sh
```

`tests/protocol`, `tests/cert` and `tests/dsm` are Twister tests on `native_sim` (Linux):
CLAUDE.md has the commands. Run the ones that cover your change, and build a sample that uses it
on a board if you have one.
