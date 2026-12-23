#!/bin/bash
[ "$EUID" -eq 0 ] && [ -n "$SUDO_USER" ] || { echo "Run it with sudo from your own user"; exit 1; }
U=$SUDO_USER; H=$(getent passwd "$U" | cut -d: -f6)
sudo -u "$U" XDG_RUNTIME_DIR="/run/user/$(id -u "$U")" systemctl --user disable --now r16ctl.service
rm -f "$H/.config/systemd/user/r16ctl.service" /usr/local/bin/r16 \
  "$H/.local/share/applications/com.juliordz.ControlR16.desktop" /etc/udev/rules.d/99-r16ctl.rules /etc/modules-load.d/r16ctl.conf /etc/udev/hwdb.d/90-r16ctl.hwdb
rmmod r16ctl
dkms remove r16ctl/1.0 --all
rm -rf /usr/src/r16ctl-1.0
udevadm control --reload
systemd-hwdb update
