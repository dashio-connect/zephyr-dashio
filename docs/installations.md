# Installations

A business keeps its devices in **installations**: a pump station, a vehicle, a cold room. Each
installation has **roles**, such as `pump-1` or `level`, and each role is filled by one device at
a time. When a device is replaced, the new one takes the same role, and the installation's history
carries on across the replacement. The protocol is in dash_docs,
`Installations/DashIO_Installations.md`.

Every installation has an account of its own on the Dash server, named `inst-` and 12 lowercase
hex digits. A device in an installation sends its messages under that account instead of its
owner's username:

| | On its owner's account | In an installation |
|---|---|---|
| Topics | `<owner>/<device ID>/...` | `inst-3f9a01c2b7de/<device ID>/...` |
| Login | password or certificate | certificate only |
| Role | none | the role it was put in, reported each time it connects |

An installation account has no password, so a device must be logged in with its own certificate
(the state CERT, see [certificates.md](certificates.md)) before it can join one.

## Turning it on

It comes with certificates: `CONFIG_DASHIO_CERT=y` turns on `CONFIG_DASHIO_INSTALLATION` too. The
application needs nothing else. Turn it off with `CONFIG_DASHIO_INSTALLATION=n`.

It works over WiFi or Ethernet (`CONFIG_DASHIO_MQTT`) and over an LTE modem (`CONFIG_DASHIO_LTE`,
SIM7672 or EG800G): each session's topics and will go under the installation's account.

## How a device joins one

**On site, with the Dash app.** An administrator of the business provisions the device over BLE or
TCP: the app gives it its certificate if it has none, asks the Dash server to put it in the
installation, then writes the installation's account, the role, and optionally the coordinates and
metadata into the device (`INS UPDATE`). The device stores them, answers, disconnects from the
server and reconnects under the installation's account. The app only sends this over BLE, TCP or
the serial connection: the device ignores it through the Dash server.

**Remotely, by the Dash server.** An administrator moves the device to another installation on the
server, which sends it the new account and role (`SVR_MOVE`). The device stores them and reconnects
under the new account.

**Checking the new account.** Either way, the device keeps the last account the server confirmed
(its owner's, or its previous installation) until it has heard from the server under the new one;
another move meanwhile keeps that same account. If the server refuses the device's subscription
under the new one, because it never gave the device that installation, the device goes back to the
confirmed account, reconnects, and tells the server (ERR 423). The app's `REQUEST INFO` then shows
the status `MOVE_FAILED`. The same happens if the server answers the role report under the new
account with `NOT_INSTALLATION` (the installation was retired during the move), and if nothing at
all comes from the server within 60 s of connecting under the new account. The server answers the
device's clock request at once on every connection, and some modems (the SIM7672) report a refused
subscription as accepted, so silence is the only sign there.

**Refused with nowhere to go back to.** If the broker refuses the device's own account with no move
being checked (its installation rows were removed while it was offline, say), the device stays: it
keeps reconnecting, backing off to once an hour, and shows `MOVE_FAILED`, until it's set again on
site or by the server. It never goes home by itself, as the broker also refuses access while its
database can't be read, and a whole fleet would leave their installations at once.

**The role report.** Each time it connects, after its `WHO`, a device with a role sends it to the
server (`SVR_ROLE`). The server answers:

| Answer | Meaning |
|---|---|
| `ASSIGNED` | The device fills the role |
| `TAKEN` | Another device fills it: this one stays connected but unassigned, and the installation's administrators see the conflict |
| `NO_ROLE` | The installation has no such role: unassigned, as for TAKEN |
| `NOT_INSTALLATION` | The account isn't an installation's |

The device never drops its role because of the answer: an administrator settles a conflict on the
server, or on site. Without an answer it reports again after 60 s, doubling to an hour, and starts
again at 60 s on the next connection. A Dash server that doesn't know installations yet doesn't
answer; nothing else depends on it.

**Leaving.** When an administrator unassigns the device, or retires its installation, the server
sends it home to its owner's account (`SVR_MOVE` with no account). It reconnects under its owner's
username, and once it hears from the server there it clears its role, coordinates and metadata. Giving the
device a Dash login again from the app (its provisioning menu) also takes it out of its
installation: the owner has taken it back, and its status is cleared, a `MOVE_FAILED` too. A factory reset does the same. A device in an installation
never falls back to its owner's password: a refused or lost certificate keeps it off the server
until one of these.

## In the application

```c
#include <dashio_installation.h>

struct dashio_installation ins;

if (dashio_installation_get(&ins)) {
	printk("In %s as %s\n", ins.prefix, ins.role);
}
```

`dashio_installation_get()` gives the account, role, coordinates (if the app gave them), the
server's last answer and any move being checked. `dashio_installation_metadata()` gives the
metadata, a JSON object of up to 512 characters, for the application's own use: the server doesn't
read it back from the device.

Two events (see [api.md](api.md)):

| Event | When | `value` |
|---|---|---|
| `DASHIO_APP_EVT_INSTALLATION_SET` | The device joined, moved (home too), went back from a refused account, or left | `enum dashio_ins_change`: `DASHIO_INS_SET_BY_APP`, `_BY_MOVE`, `_BACK`, `_CLEARED` |
| `DASHIO_APP_EVT_INSTALLATION_STATUS` | The server answered the role report | `enum dashio_ins_status` |

## Options

| Option | Default | |
|---|---|---|
| `CONFIG_DASHIO_INSTALLATION` | y with `CONFIG_DASHIO_CERT` | Installations |
| `CONFIG_DASHIO_INSTALLATION_LOG_LEVEL` | 0 | Its log |

It keeps the installation in settings (`dashio_cfg/ins/...`), about 150 bytes plus the metadata.
