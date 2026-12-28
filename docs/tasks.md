# Tasks

A **task** is a small piece of logic the user builds in the Dash app and sends to the device. Each
task is triggered by one of the device's controls, or by a schedule. It works on the control's
value and acts: it sends an alarm, adds an event log entry, sets another control, adds a time
graph point, or calls a function in your firmware. A device's behaviour can then change without
new firmware: "alarm when the temperature's median goes 2 degrees over the setpoint knob", "turn
the fan indicator on while it's over", "log the tank level every hour".

This page is what your application needs to know.

## Turning it on

```
CONFIG_DASHIO_TASKS=y
```

The library then answers the app's `DATA TSK` messages, keeps the tasks in settings across
restarts, and runs them. The device's WHO ends with `TSK`, after the security level if there is
one (`\t<id>\tWHO\t<type>\t<name>\t<layout ID>\tS1\tTSK\n`), and the app offers its task editor
for a device that sends it.

## What runs a task

Each task has one **trigger**. A control triggers at most one task.

- **The device's state for a control.** Each time your firmware sends the control's state with a
  `dashio_send_*()` call, and the state has changed (an unchanged state isn't sent, so it doesn't
  run the task either). This is the default.
- **A message from the app** for the control, after your handler has run. A task triggered this
  way sees the value the app sent, whether or not your handler accepted it. A button press has no
  value: the task acts on the press itself.
- **A schedule** (`CLK`): every so many seconds, or once a day at a UTC time. A daily time waits
  until the clock is set (by the Dash server, the app, `dashio_clock_set()` or an RTC).

A trigger is the whole control: a Slider's task runs on its position (`SLDR`) and its bar
(`BAR`), a Knob's on `KNOB` and `KBDL`, a TextBox's on `TEXT` and `TXTC`. The task picks which it
wants.

A state that a task's output sends doesn't run another task on the device, so its tasks can't
trigger each other. Tasks on different devices can: see **Tasks between devices**.

## Functions your firmware gives tasks

A task's `call` output runs a function of yours, by name. Define it at file scope:

```c
#include <dashio_tasks.h>

static void pump_on(const struct dashio_task_value *args, size_t count)
{
	/* args[0] is the call's first input: a number, or text */
	if (count > 0 && args[0].type == DASHIO_TASK_NUMBER) {
		k_msgq_put(&pump_cmds, &args[0].number, K_NO_WAIT);
	}
}
DASHIO_TASK_CALL_DEFINE(pump_on, pump_on);
```

The app lists the names the device has, and only offers those. A task that names a function the
firmware doesn't have is refused (ERR 505), and one stored by earlier firmware that had it isn't
loaded (logged as an error).

Calls run on the library's work queue, the one your handlers run on: keep them short, and don't
block. Hand longer work to a thread of your own, through a `k_msgq` as above. Text arguments are
only valid during the call.

## Tasks from your firmware

`dashio_tasks_load()` replaces the device's tasks with tasks your firmware gives, for a device
that ships with its tasks set up, or one whose connection can't carry `DATA TSK`. It treats them
as an upload from the app: each is checked (a refusal loads none of them and keeps the tasks as
they were), they're stored, survive a restart, and a later upload from the app replaces them. The
app reads them back like its own.

Load defaults only when the device has none, so the user's changes in the app are kept:

```c
#include <dashio_tasks.h>

static const char *const default_tasks[] = {
	"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"SW\"},\"nodes\":[...]}",
};

int main(void)
{
	dashio_init("Switch", "Switch");
	if (dashio_task_count() == 0) {
		int code;
		int err = dashio_tasks_load(default_tasks, ARRAY_SIZE(default_tasks), &code);

		if (err != 0) {
			LOG_ERR("Default tasks refused: %d (ERR %d)", err, code);
		}
	}
	...
}
```

Call it after `dashio_init()`, from any thread, a control's handler included; it waits while the
tasks are stored. It returns `-EINVAL` for a refused task and `-E2BIG` for too many tasks or one too
big, with the ERR code the app would have had in `code`. A count of 0 removes every task.

## What a task's outputs do

| Output | The library calls |
|---|---|
| `alarm` | `dashio_send_alarm()`: needs the Dash server (MQTT or LTE); a build without one logs it. While the server isn't connected, the alarm is held and the device connects for it (`CONFIG_DASHIO_CONNECT_ON_ALARM`, [api.md](api.md#controls)) |
| `log` | `dashio_send_event_log()`, and with the storage manager `dashio_store_event_log()` if you registered the log |
| `set` | The control's read-back: `dashio_send_button()`, `dashio_send_text_box()`, `dashio_send_single_bar()` (Slider), `dashio_send_knob_dial()` (Knob), `dashio_send_selector_position()`, `dashio_send_dial()`, `dashio_send_direction()` |
| `store` | `dashio_send_time_graph_line()`, and with the storage manager `dashio_store_time_graph_float()` if you registered the line |
| `call` | Your function |
| `send` | A command to another device's control (**Tasks between devices**) |

A `set` sends the control's state like your own `dashio_send_*()` would, so it's kept for STATUS,
and it's subject to the same rule: the control must be in a layout, or have room in
`CONFIG_DASHIO_EXTRA_STATES`. Register stored lines and logs at startup as
[storage.md](storage.md) describes; a task doesn't register them.

## Sizes

Two sets of tasks are kept: the running ones, and an update's while the app sends it. The new set
replaces the old one when its last task has arrived and been checked, so a failed or cancelled
update leaves the old tasks running.

| Kconfig | Default | What it sizes |
|---|---|---|
| `CONFIG_DASHIO_TASK_MAX_TASKS` | 8 | Tasks |
| `CONFIG_DASHIO_TASK_MAX_NODES` | 64 | Nodes in all the tasks together, about 56 bytes each, twice |
| `CONFIG_DASHIO_TASK_MAX_TASK_NODES` | 24 | Nodes in one task; also the parse buffer, about 150 bytes a node |
| `CONFIG_DASHIO_TASK_TEXT_SIZE` | 1024 | The tasks' texts and IDs, twice |
| `CONFIG_DASHIO_TASK_MAX_TEXT_LEN` | 64 | The longest text (an alarm's, a log entry's, a format's result) |
| `CONFIG_DASHIO_TASK_MEDIAN_FILTERS` | 4 | Median filters in all the tasks together |
| `CONFIG_DASHIO_TASK_JSON_SIZE` | 1536 | The longest JSON for one task; received messages are made long enough to carry one |
| `CONFIG_DASHIO_TASK_QUEUE_LEN` | 8 | Runs waiting; one that finds the queue full is dropped and logged |
| `CONFIG_DASHIO_TASK_MSG_LEN` | 96 | A trigger message's fields kept for its run |
| `CONFIG_DASHIO_TASK_RUN_TEXT_SIZE` | 512 | Text made during a run |

With the defaults, tasks cost about 23 KB of RAM and 26 KB of flash on the nRF5340
(`dash-device-nrf5340`), and on an ESP32-S3 with PSRAM 3.7 KB of internal RAM and 21 KB of PSRAM
(`samples/mqtt_history`). To make them smaller, lower `_MAX_NODES`, `_MAX_TASK_NODES`,
`_TEXT_SIZE` and `_JSON_SIZE` to what your users' tasks need.

## Tasks between devices

With a connection that carries other Dash devices' messages, such as a bus of Dash devices from
another module ([api.md](api.md#a-connection-in-another-module)), tasks work across devices with
no master: a switch's task commands a relay, and the relay's state, coming back, sets the switch's
LED. `CONFIG_DASHIO_TASK_REMOTE` turns it on, and is on by default with the external connection.
INFO then lists `REMOTE` in its `types`, and `send` in its `ops`. Without it, a task with `dev` or
`send` is refused (506, 507, 508).

- **A remote trigger** (`"dev": "<its ID>"` in the trigger): the task runs on another device's
  control, each time its state changes. The last state is kept, so a `ctrl` node with the same
  `dev` reads it. A `ctrl` node can't read another device's control that isn't one of the tasks'
  remote triggers (507). A remote trigger has no `from`, and can't be `CLK` or the device's own ID.
- **A command from another device's `send`** runs the control's handler and its `from` `"app"`
  task, as a message from the app would. A `source` node gives `"remote"`. A Button's command says
  `ON` or `OFF`, or is a press with no value.
- **The `send` output** commands another device's control: a Button, Slider, Knob, TextBox,
  Selector or Colour (508 for others). With no second input, a Button's is a press.
- **Hop counts** stop devices' tasks looping for ever: a run's outputs carry its trigger's count
  plus one (the device's own triggers count 0), and a message with 4 or more runs nothing. The
  switch's command reaches the relay at 1, the relay's state comes back at 2, and the LED's state
  goes out at 3.

Each remote trigger costs about 130 bytes (its IDs and `CONFIG_DASHIO_TASK_MSG_LEN`).

The connection's side is in [api.md](api.md#other-devices-messages).

## Not yet

- Routing tasks' messages between devices through the Dash server, with access control.

## Testing

`tests/tasks_host/run.sh` runs the engine on the host (each node, refusals, the specification's
examples, remote triggers, `send` and hop counts). `tests/protocol` uploads tasks over the serial
connection and checks what they do. `tests/ext_conn` uploads a switch's and a relay's tasks over its
loopback connection, and checks the commands, states and hop counts that pass through it, then
loads tasks with `dashio_tasks_load()`: refusals, the app reading them back, and a load from a
control's handler.
