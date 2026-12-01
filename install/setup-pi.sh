#!/bin/sh
# Set up a Raspberry Pi (Raspberry Pi OS Lite, 32-bit) as an ImageWriter II
# print server: builds and installs the filter, enables the UART, creates a
# shared CUPS queue that is advertised to Macs, iPhones (AirPrint) and PCs.
#
# Usage, from the repository root on the Pi:
#   sudo install/setup-pi.sh [device] [flow]
#     device  serial port (default /dev/serial0, the GPIO UART)
#             e.g. /dev/ttyUSB0 for a USB-serial adapter
#     flow    soft (XON/XOFF, default, printer SW2-3 closed)
#             rtscts (hardware handshake, printer SW2-3 open)
set -eu

DEVICE=${1:-/dev/serial0}
FLOW=${2:-soft}
QUEUE=ImageWriterII
REPO=$(cd "$(dirname "$0")/.." && pwd)

if [ "$(id -u)" -ne 0 ]; then
  echo "Run with sudo." >&2
  exit 1
fi

echo "== Installing packages"
apt-get update
apt-get install -y --no-install-recommends \
  build-essential libcups2-dev cups cups-filters ghostscript avahi-daemon

echo "== Building and installing the filter"
make -C "$REPO" clean all
make -C "$REPO" install

case "$DEVICE" in
  /dev/serial0|/dev/ttyAMA0)
    echo "== Enabling the GPIO UART and freeing it from the login console"
    if command -v raspi-config >/dev/null 2>&1; then
      raspi-config nonint do_serial_cons 1   # no login shell on serial
      raspi-config nonint do_serial_hw 0     # serial hardware on
    else
      echo "raspi-config not found: enable the UART and disable the serial console by hand." >&2
    fi
    REBOOT_NEEDED=1
    ;;
  *)
    REBOOT_NEEDED=0
    ;;
esac

# The serial backend runs as user lp, which needs the serial group.
usermod -a -G dialout lp || true

echo "== Creating the print queue $QUEUE on $DEVICE (flow=$FLOW)"
systemctl enable --now cups
lpadmin -p "$QUEUE" -E \
  -v "serial:$DEVICE?baud=9600+bits=8+parity=none+flow=$FLOW" \
  -P /usr/share/ppd/imagewriter2/imagewriter2.ppd \
  -D "Apple ImageWriter II" -L "$(hostname)" \
  -o printer-is-shared=true
lpadmin -d "$QUEUE"

echo "== Sharing the printer on the network (IPP, AirPrint via Avahi)"
cupsctl --share-printers --remote-any
systemctl enable --now avahi-daemon
systemctl restart cups

echo
echo "Done. Web interface: http://$(hostname).local:631/"
echo "Print the registration test page with:"
echo "  lp -d $QUEUE $REPO/tools/calibration.ps"
if [ "$REBOOT_NEEDED" = 1 ]; then
  echo "Reboot once so the UART change takes effect."
fi
