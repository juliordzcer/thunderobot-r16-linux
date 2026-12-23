# thunderobot-r16-linux

Lights, fans, power modes and Fn keys for the **Thunderobot R16** laptop (NLY board) on Linux.

<p align="center"><img src="docs/lights.png" alt="Lights" width="480"></p>

It replaces the parts of Thunderobot's Control Center and HotkeyOSD that only exist on Windows, with a small kernel module (`r16ctl`), a user service and a GTK 4 app.

> **Unofficial.** Not affiliated with or endorsed by Thunderobot. It controls fans and firmware settings: use it at your own risk.

## Features

- **Lights:** three keyboard zones and the lid logo. Static, breathing, cycle, ambilight and spectrum effects, plus colors taken from your COSMIC theme or wallpaper.
- **Fans:** automatic, four presets or your own curve.
- **Modes:** power saver, balanced, gaming and high performance. Each one remembers its lights and fans. Optional switch to power saver on battery.
- **Fn keys:** see below.
- **Monitor:** temperatures, fan speed and NVIDIA GPU usage.

| Modes | Fans |
| --- | --- |
| ![Modes](docs/modes.png) | ![Fans](docs/fans.png) |

## Fn keys

| Key | Action |
| --- | --- |
| Fn+1 | Fans at full speed (done by the firmware) |
| Fn+3 (rocket) | Next mode |
| F7 | Choose which displays to use (COSMIC) |
| F8 | Airplane mode |
| F9 | Open the app |
| F10 | Lock the touchpad (COSMIC) |
| Microphone, camera, calculator | Mute, disconnect the built-in camera, open the calculator (COSMIC) |

## Requirements

- Thunderobot R16 with the **NLY** board. The installer refuses to run on anything else, because other models may use different commands. Check yours with `cat /sys/class/dmi/id/board_name`.
- DKMS and your kernel headers.
- Python 3 with PyGObject, GTK 4, libadwaita, cairo and Pillow.

On Pop!_OS and Ubuntu:

```sh
sudo apt install dkms python3-gi python3-gi-cairo gir1.2-gtk-4.0 gir1.2-adw-1 python3-pil
```

Developed and tested only on Pop!_OS with COSMIC. On other desktops the display switcher, touchpad lock, calculator shortcut and the theme and wallpaper colors are not available. Power profiles use `system76-power`, or `powerprofilesctl` if it is missing (untested).

With Secure Boot enabled, you may need to enroll the DKMS signing key.

## Install

```sh
git clone https://github.com/juliordzcer/thunderobot-r16-linux.git
cd thunderobot-r16-linux
sudo ./install.sh
```

Open **Control R16** from the app menu. The service starts on login. To remove everything except your settings (`~/.config/thunderobot-r16.json`) and the COSMIC shortcuts:

```sh
sudo ./uninstall.sh
```

## Command line

```sh
r16 status
r16 mode gaming
r16 light ff6000 --zone left --mode breathe --brightness 2
r16 profile Ocean
r16 fan quiet
r16 --help
```

If blue looks weak on the numeric keypad, `r16 calibrate` matches that zone to the rest by eye.

## Safety

If the service stops sending fan commands, the module returns the fans to automatic after 10 seconds.

## Known limitations

- Changing a color restarts the firmware's breathing effect, so Spectrum can flash briefly. `r16 breath` reduces it.
- Switching displays with a real external monitor and suspend/resume still need testing.

## Tests

```sh
python3 tests/test_r16.py
```

They do not need the hardware.

## License

[GPL-2.0-only](LICENSE). No Thunderobot code or assets are included.
