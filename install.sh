#!/bin/bash
# Installs the kernel module (DKMS), the permissions and the user service.
set -e
[ "$EUID" -eq 0 ] && [ -n "$SUDO_USER" ] || { echo "Run it with sudo from your own user"; exit 1; }
HERE=$(dirname "$(readlink -f "$0")"); U=$SUDO_USER; H=$(getent passwd "$U" | cut -d: -f6); G=$(id -gn "$U")
M=/sys/class/dmi/id
if [ "$(cat $M/board_vendor)/$(cat $M/board_name)" != THUNDEROBOT/NLY ]; then
  echo "Only tested on the Thunderobot R16 with the NLY board; this is $(cat $M/board_vendor)/$(cat $M/board_name). Nothing was installed."
  exit 1
fi
command -v dkms >/dev/null || { echo "dkms is missing (and maybe your kernel headers)"; exit 1; }
as_user() { sudo -u "$U" XDG_RUNTIME_DIR="/run/user/$(id -u "$U")" "$@"; }

if dkms status r16ctl/1.0 2>/dev/null | grep -q r16ctl; then dkms remove r16ctl/1.0 --all; fi
install -d /usr/src/r16ctl-1.0
install -m644 "$HERE"/module/{r16ctl.c,Makefile,dkms.conf} /usr/src/r16ctl-1.0/
dkms add r16ctl/1.0
dkms install r16ctl/1.0 -k "$(uname -r)"
for k in /lib/modules/*/build; do
  k=$(basename "$(dirname "$k")")
  [ "$k" = "$(uname -r)" ] || dkms install r16ctl/1.0 -k "$k" || echo "Warning: could not build for $k"
done
echo r16ctl > /etc/modules-load.d/r16ctl.conf

echo "ACTION==\"add|bind|change\", SUBSYSTEM==\"wmi\", DRIVER==\"r16ctl\", RUN+=\"/bin/chown $U /sys%p/led /sys%p/fan /sys%p/winlock /sys%p/power_mode /sys%p/event_clear\"" \
  > /etc/udev/rules.d/99-r16ctl.rules
echo "ACTION==\"add|bind|change\", SUBSYSTEM==\"usb\", ENV{DEVTYPE}==\"usb_device\", ATTR{idVendor}==\"0408\", ATTR{idProduct}==\"209d\", RUN+=\"/bin/chown $U /sys%p/authorized\"" \
  >> /etc/udev/rules.d/99-r16ctl.rules
# airplane mode key: unknown to the kernel; mapped to prog1, which the module watches
printf 'evdev:atkbd:dmi:bvn*:bvr*:bd*:svnTHUNDEROBOT:pnR16:*\n KEYBOARD_KEY_91=prog1\n' > /etc/udev/hwdb.d/90-r16ctl.hwdb
systemd-hwdb update
udevadm control --reload
udevadm trigger --action=change --subsystem-match=input
udevadm trigger --action=change --subsystem-match=usb --attr-match=idVendor=0408
if lsmod | grep -q '^r16ctl'; then rmmod r16ctl; fi
modprobe r16ctl
udevadm settle

install -m755 "$HERE/r16" /usr/local/bin/r16
if [ -L "$H/.local/bin/r16" ]; then rm "$H/.local/bin/r16"; fi  # link left by early versions
install -d -o "$U" -g "$G" "$H/.local/share/applications" "$H/.config/systemd/user"
as_user tee "$H/.config/systemd/user/r16ctl.service" >/dev/null <<X
[Unit]
Description=Thunderobot R16 lights, fans and keys

[Service]
ExecStart=/usr/local/bin/r16 daemon
Restart=on-failure
RestartSec=3

[Install]
WantedBy=default.target
X
as_user tee "$H/.local/share/applications/com.juliordz.ControlR16.desktop" >/dev/null <<X
[Desktop Entry]
Type=Application
Name=Control R16
Comment=Lights, fans and keys
Exec=/usr/local/bin/r16
Icon=input-keyboard
Categories=Settings;HardwareSettings;
X
as_user systemctl --user daemon-reload
as_user systemctl --user enable r16ctl.service
as_user systemctl --user restart r16ctl.service
sleep 3
ls -l /sys/bus/wmi/drivers/r16ctl/*/{led,fan}
echo "Service: $(as_user systemctl --user is-active r16ctl.service)"
as_user /usr/local/bin/r16 shortcuts || true
as_user /usr/local/bin/r16 status
