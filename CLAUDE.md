# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

Out-of-tree Linux kernel module that exposes the Machenike L16A's firmware performance modes as a standard `platform_profile`. All the code is in `machenike-l16a.c`.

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
insmod ./machenike-l16a.ko
```

Then read and write `/sys/firmware/acpi/platform_profile`, press `Fn+2`, and check `dmesg`.

`dkms add .` copies the source to `/usr/src/machenike-l16a-<version>`, and DKMS builds from that copy: edits in this repo don't reach the installed module until it is removed and added again (see `README.md`).

The version is set in `dkms.conf` and repeated in the `README.md` commands.

## Architecture

The firmware exposes two separate WMI devices, so the module registers two WMI drivers:

- **Mode driver** (`L16A_MODE_GUID`): gets and sets the mode through WMI methods, and registers the `platform_profile` handler.
- **Event driver** (`L16A_EVENT_GUID`): receives the firmware event sent when `Fn+2` changes the mode.

They are connected only by the `l16a_mode_chain` notifier. The event driver signals that the mode changed without passing which one; the mode driver calls `platform_profile_notify()`, and readers get the current mode from the firmware. The driver caches no mode.

- The firmware uses different numbers for the same mode in methods (`L16A_MODE_*`) and events (`L16A_EVENT_*`).
- A successful set call doesn't mean the mode is active yet, so `l16a_profile_set()` polls the get method until it matches or times out.
- `l16a_init()` refuses to load unless DMI matches the L16A exactly.
