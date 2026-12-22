# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

Out-of-tree Linux kernel module that exposes the Machenike L16A's performance modes, keyboard backlight, fan speeds, Fn lock and hotkeys. All the code is in `machenike-l16a.c`.

## Commands

```sh
make                  # build against the running kernel
make KVER=<version>   # build against another installed kernel
make clean

# lint
/lib/modules/$(uname -r)/build/scripts/checkpatch.pl --no-tree --strict -f machenike-l16a.c
```

There are no automated tests. To try a build, swap it in on an L16A (needs root):

```sh
rmmod machenike_l16a  # not modprobe -r, which can also unload dependencies insmod won't reload
modprobe sparse-keymap
insmod ./machenike-l16a.ko
```

Then read and write `/sys/firmware/acpi/platform_profile` and the interfaces in `README.md`, press the Fn keys, and check `dmesg`.

`dkms add .` copies the source to `/usr/src/machenike-l16a-<version>`, and DKMS builds from that copy: edits in this repo don't reach the installed module until it is removed and added again (see `README.md`).

The version is set in `dkms.conf` and repeated in the `README.md` commands.

## Architecture

The firmware exposes three separate WMI devices, so the module registers three WMI drivers:

- **Mode driver** (`L16A_MODE_GUID`): gets and sets the mode through WMI methods, and registers the `platform_profile` handler.
- **EC driver** (`L16A_EC_GUID`): reads and writes embedded controller (EC) memory through WMI methods. It registers the keyboard backlight LED, the fan hwmon device and the `fn_lock` attribute.
- **Event driver** (`L16A_EVENT_GUID`): receives the firmware's hotkey events and reports some of them as input keys.

They are connected only by the `l16a_event_chain` notifier, which carries the event code. The other two drivers notify user space and readers get the current value from the firmware. The driver caches no state.

- The firmware uses different numbers for the same mode in methods (`L16A_MODE_*`) and events (`L16A_EVENT_*`).
- A successful set call doesn't mean the mode is active yet, so `l16a_profile_set()` polls the get method until it matches or times out.
- The mode device also advertises fan, backlight and Fn methods, but this firmware only implements get and set mode.
- EC addresses are `group << 8 | offset`. The registers named in the DSDT are group 4 (`0x400`).
- The backlight is set at `0x3e2`. `0x409` is a copy: the EC overwrites whatever is written there.
- The EC can write any address below `0x1000`, so only write registers tested on this machine.
- `l16a_init()` refuses to load unless DMI matches the L16A exactly.
