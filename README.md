# machenike-l16a

> [!IMPORTANT]
> **AI usage disclosure:** This project is vibecoded in its entirety, use it at your own risk.

Linux kernel driver for the performance modes of the Machenike L16A laptop. It exposes them as a
standard `platform_profile`, so `powerprofilesctl` and desktop power menus can switch them, and it
notifies Linux when you change the mode with `Fn+2`.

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
sudo dkms install machenike-l16a/0.1.0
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

## Uninstall

```sh
sudo modprobe -r machenike-l16a
sudo dkms remove machenike-l16a/0.1.0 --all
sudo rm -r /usr/src/machenike-l16a-0.1.0
```

## License

GPL-2.0-only
