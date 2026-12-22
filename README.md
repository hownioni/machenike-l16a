# machenike-l16a

> [!IMPORTANT]
> **AI usage disclosure:** This project is vibecoded in its entirety, use it at your own risk.

Linux kernel driver for the Machenike L16A laptop. It adds:

- performance modes, as a standard `platform_profile`, including changes made with `Fn+2`
- keyboard backlight control
- fan speed readings
- Fn lock control
- key events for the touchpad, camera and fan boost (`Fn+1`) keys

## Performance modes

`powerprofilesctl` and desktop power menus can switch them.

| Firmware mode | `platform_profile` | `powerprofilesctl` |
| ------------- | ------------------ | ------------------ |
| Quiet         | `quiet`            | `power-saver`      |
| Balanced      | `balanced`         | `balanced`         |
| Performance   | `performance`      | `performance`      |

It only loads on the L16A, and has only been tested on kernel 7.3.9.

## Install

Requires `dkms` and the headers for your kernel (`linux-headers` on Arch).

```sh
sudo dkms add .
sudo dkms install machenike-l16a/0.2.0
sudo modprobe machenike-l16a
```

## Usage

```sh
powerprofilesctl set performance
```

Or without power-profiles-daemon:

```sh
cat /sys/firmware/acpi/platform_profile
echo quiet | sudo tee /sys/firmware/acpi/platform_profile
```

Keyboard backlight, from 0 (off) to 2. A new level shows on the next key press:

```sh
echo 2 | sudo tee /sys/class/leds/machenike-l16a::kbd_backlight/brightness
```

Fan speed:

```sh
sensors machenike_l16a-*
```

Fn lock, 1 (on) or 0 (off):

```sh
echo 1 | sudo tee /sys/bus/wmi/drivers/machenike-l16a-ec/43B5A593*/fn_lock
```

The firmware turns the touchpad and camera off by itself; the driver only reports it. Fan boost is
reported as `KEY_PROG1`.

## Uninstall

```sh
sudo modprobe -r machenike-l16a
sudo dkms remove machenike-l16a/0.2.0 --all
sudo rm -r /usr/src/machenike-l16a-0.2.0
```

## License

GPL-2.0-only
