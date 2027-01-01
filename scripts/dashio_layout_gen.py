#!/usr/bin/env python3
"""Generate the DashIO layout header: the controls placed in each Menu and ButtonGroup, and the room
their states need.

Run at build time by zephyr/CMakeLists.txt with the application's config_N.c64 layouts.

- Tapping a Menu or ButtonGroup asks the device for the states of the controls in it, and controls
  that are only ever in Menus or ButtonGroups are left out of the STATUS reply, as python-dashio does
  (Device._get_child_states() and Device._menu_only_controls()).
- The provisioning menu works the same way. It holds Menus whose parent is PROV, and the controls go
  in those Menus. The Dash app sends PROV when it opens the provisioning menu, and the device replies
  with the states of the controls in all of them. Tapping one of the Menus works as for any Menu.
- The device keeps each control's state to reply to STATUS, in a small or a long buffer, so the number
  of each comes from the controls in the layouts.
- A control ID is at most 8 characters (DASHIO_CONTROL_ID_LEN), as python-dashio allows, so a layout
  with a longer one fails the build: the device would refuse to send to it.
- The device tells the Dash app what it offers in WHO, from Kconfig (src/dashio_device_setup.c). A
  layout's deviceSetup, which did that before, isn't used, so a warning is given for one left in.
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dashio_config_parser import decode_dashio_config  # noqa: E402

CONTAINERS = ("MENU", "BTGP")
PROVISIONING = "PROV"  # Controls whose parent is PROV are in the Dash app's provisioning menu

# The state buffers each type of control uses: (small, long). A Knob's dial, a Slider's bar and a
# TextBox's caption are states of their own. Must match the tiers dashio_tx_msg_manager.c asks for.
STATE_BUFFERS = {
    "AVD": (0, 1),
    "BTTN": (1, 0),
    "CLR": (1, 0),
    "DIAL": (1, 0),
    "DIR": (1, 0),
    "KNOB": (2, 0),
    "SLCTR": (0, 1),
    "SLDR": (2, 0),
    "TEXT": (1, 1),
}


def layout_children(layouts):
    """(container type, container id, control type, control id, menu_only) for every control placed
    in a Menu or ButtonGroup, across all the layouts, and as PROV's, every control in a Menu whose
    parent is PROV."""
    containers = {PROVISIONING: PROVISIONING}  # controlID -> MENU, BTGP, or PROV for PROV itself
    placements = {}  # (control type, controlID) -> parentIDs, one per placement
    for layout in layouts:
        for control_type, entries in layout.items():
            if not isinstance(entries, list):
                continue
            for entry in entries:
                if not isinstance(entry, dict) or not entry.get("controlID"):
                    continue
                control_id = entry["controlID"]
                if control_type in CONTAINERS:
                    containers[control_id] = control_type
                placements.setdefault((control_type, control_id), []).append(entry.get("parentID", ""))

    # The provisioning menu holds Menus, and the controls go in those: PROV's controls are theirs
    prov_menus = {control_id for (control_type, control_id), parents in placements.items()
                  if control_type == "MENU" and PROVISIONING in parents}

    rows = set()
    for (control_type, control_id), parents in placements.items():
        menu_only = all(parent in containers for parent in parents)
        for parent in parents:
            if parent in containers:
                rows.add((containers[parent], parent, control_type, control_id, menu_only))
            if parent in prov_menus:
                rows.add((PROVISIONING, PROVISIONING, control_type, control_id, menu_only))
    return sorted(rows)


MAX_CONTROL_ID_LEN = 8  # DASHIO_CONTROL_ID_LEN in include/dashio.h


def long_control_ids(layout):
    """"<type> '<controlID>'" for each control whose ID is too long to send"""
    return [f"{control_type} '{entry['controlID']}'"
            for control_type, entries in layout.items() if isinstance(entries, list)
            for entry in entries
            if isinstance(entry, dict) and len(entry.get("controlID") or "") > MAX_CONTROL_ID_LEN]


def state_buffers(layouts):
    """(small, long) state buffers for the controls in the layouts, each counted once"""
    controls = {(control_type, entry["controlID"])
                for layout in layouts
                for control_type, entries in layout.items() if control_type in STATE_BUFFERS
                for entry in entries if isinstance(entry, dict) and entry.get("controlID")}
    small = sum(STATE_BUFFERS[control_type][0] for control_type, _ in controls)
    long = sum(STATE_BUFFERS[control_type][1] for control_type, _ in controls)
    return small, long


def kconfig_enabled(dotconfig):
    """The options set to y in the build's .config"""
    return {line.split("=", 1)[0] for line in Path(dotconfig).read_text().splitlines() if line.endswith("=y")}


def device_setup_warnings(name, layout, enabled):
    """A deviceSetup left in a layout: the device states its own in WHO, from Kconfig"""
    setup = layout.get("CFG", {}).get("deviceSetup") or ""
    if not setup:
        return []
    warnings = [f"{name} has a deviceSetup ({setup}), which is no longer used: the device tells the Dash app "
                f"what it offers, from Kconfig. Leave it out of the layout."]
    if "SAF" in [item.strip().upper() for item in setup.split(",")] and "CONFIG_DASHIO_SAF" not in enabled:
        warnings.append(f"{name} asks for store and forward (SAF in its deviceSetup), but CONFIG_DASHIO_SAF is "
                        f"off, so the device doesn't use it. Turn it on to keep store and forward.")
    return warnings


def c_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def header(rows, sources, buffers):
    lines = [
        "/* Generated by scripts/dashio_layout_gen.py from: " + (", ".join(sources) or "no layouts") + ". */",
        "/* Do not edit. */",
        "",
        "/* State buffers for the controls in the layouts */",
        f"#define DASHIO_LAYOUT_SMALL_STATES {buffers[0]}",
        f"#define DASHIO_LAYOUT_LONG_STATES {buffers[1]}",
        "",
        "/* {container type, container controlID, control type, controlID, only in containers} */",
        f"#define DASHIO_LAYOUT_CHILD_COUNT {len(rows)}",
    ]
    children = "#define DASHIO_LAYOUT_CHILDREN"
    for container_type, container_id, control_type, control_id, menu_only in rows:
        fields = [c_string(container_type), c_string(container_id), c_string(control_type), c_string(control_id),
                  "true" if menu_only else "false"]
        children += " \\\n\t{" + ", ".join(fields) + "},"
    lines += [children, ""]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", help="Header to write")
    parser.add_argument("layouts", nargs="*", help="config_N.c64 files")
    parser.add_argument("--dotconfig", help="The build's .config, to warn about a deviceSetup left in a layout")
    args = parser.parse_args()

    enabled = kconfig_enabled(args.dotconfig) if args.dotconfig else None
    layouts = []
    for path in args.layouts:
        layout = decode_dashio_config(path)
        if layout is None:
            sys.exit(f"dashio_layout_gen: can't decode {path}")
        long_ids = long_control_ids(layout)
        if long_ids:
            sys.exit(f"dashio_layout_gen: {path}: control IDs must be at most {MAX_CONTROL_ID_LEN} characters: "
                     f"{', '.join(long_ids)}")
        if enabled is not None:
            for warning in device_setup_warnings(Path(path).name, layout, enabled):
                print("dashio_layout_gen: warning: " + warning, file=sys.stderr)
        layouts.append(layout)

    text = header(layout_children(layouts), [Path(p).name for p in args.layouts],
                  state_buffers(layouts))
    Path(args.output).write_text(text)


if __name__ == "__main__":
    main()
