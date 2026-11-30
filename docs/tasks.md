# Tasks

A **task** is a small piece of logic the user builds in the Dash app and sends to the device. Each
task is triggered by one of the device's controls, or by a schedule. It works on the control's
value and acts: it sends an alarm, adds an event log entry, sets another control, adds a time
graph point, or calls a function in your firmware. A device's behaviour can then change without
new firmware: "alarm when the temperature's median goes 2 degrees over the setpoint knob", "turn
the fan indicator on while it's over", "log the tank level every hour".

The specification, with every node and the messages, is in dash_docs, `Tasks/DashIO_Tasks.md`.
This page is what your application needs to know.

## Turning it on

```
CONFIG_DASHIO_TASKS=y
```

The library then answers the app's `DATA TSK` messages, keeps the tasks in settings across
restarts, and runs them. The app offers its task editor for devices whose layout lists `TSK` in
`deviceSetup`, as it does `MDB` for the Modbus gateway.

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

A state that a task's output sends doesn't run another task, so tasks can't trigger each other.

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

## What a task's outputs do

| Output | The library calls |
|---|---|
| `alarm` | `dashio_send_alarm()`: needs the Dash server (MQTT or LTE); a build without one logs it. While the server isn't connected, the alarm is held and the device connects for it (`CONFIG_DASHIO_CONNECT_ON_ALARM`, [api.md](api.md#controls)) |
| `log` | `dashio_send_event_log()`, and with the storage manager `dashio_store_event_log()` if you registered the log |
| `set` | The control's read-back: `dashio_send_button()`, `dashio_send_text_box()`, `dashio_send_single_bar()` (Slider), `dashio_send_knob_dial()` (Knob), `dashio_send_selector_position()`, `dashio_send_dial()`, `dashio_send_direction()` |
| `store` | `dashio_send_time_graph_line()`, and with the storage manager `dashio_store_time_graph_float()` if you registered the line |
| `call` | Your function |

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

## Not yet

- Sending to another device. It needs a service on the Dash server that routes tasks' messages
  between devices, with access control.

## Testing

`tests/tasks_host/run.sh` runs the engine on the host (each node, refusals, the specification's
examples). `tests/protocol` uploads tasks over the serial connection and checks what they do.
