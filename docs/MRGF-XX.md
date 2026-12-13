# Huawei MateBook X Pro MRGF-XX

Tested with the Goodix GDIX51C0 on Omarchy 4.6.1, Linux 7.3.6,
libfprint 1.94.10 and fprintd 1.94.5. ACPI exposes the sensor under
`_SB.PC00.SPI0.SPBA`. The default gpiochip0 offsets match this board
(IRQ 321, reset 140). Check the ACPI resources before using these values
on a different laptop.

## Installation on Arch

Read the [pairing and security notes](../README.md#security-model) first.
The sensor may receive a new pairing key on first use. Switching between
operating systems can change the stored key.

From the root of this fork, with the distribution fprintd installed:

```bash
sudo pacman -S --needed base-devel git meson ninja glib2-devel libgusb libgudev libgpiod openssl polkit fprintd
./install.sh --check --adaptive-only
src=$(./scripts/fetch-libfprint.sh)
./scripts/libfprint/prepare-tree.sh "$src"
meson setup "$src/builddir" "$src" -Ddoc=false -Dintrospection=false \
  -Dgtk-examples=false -Dinstalled-tests=false -Dgoodix_spi_developer=false
./install.sh --adaptive-only
./tests/run-driver-tests.sh "$src/builddir"
fprintd-list "$USER"
```

The Meson setup line is for a fresh build directory. Use
`meson configure "$src/builddir"` to inspect an existing configuration.
The installer keeps the distribution PAM module and installs the patched
daemon under `/opt/goodix-spi-driver`. The `--adaptive-only` mode allows
eligible, successfully matched scans to update the stored template. It
leaves the sensor closed between requests and lets the daemon exit when
idle. A false match could affect future learning. To stop saving updates,
rerun the installer with `--without-fprintd`. Existing updates are retained.

## Enrollment and checks

Use the [enrollment instructions](../README.md#enroll-and-verify) in a
local session. Omarchy's panel can show enrolled fingers through fprintd
even when its hardware check prevents adding a finger over SPI. Verify
both the enrolled finger and a different finger before changing PAM.
Keep password access available.

## Driver changes

- On this board the sensor acknowledged a pairing write but returned an
  empty header for the next packet. After the ACK the driver checks the
  stored digest before accepting the pairing. This avoids repeating a
  flash write solely because the second reply was missing.
- The first contact frame waits 40 ms after touch detection. Calibration
  and retry delays stay unchanged. The listener rechecks the IRQ level
  after the 80 ms quiet window, including when it consumed the rising
  edge during readout. Match thresholds and the capture budget are unchanged.
- The on-demand mode was tested with an existing enrollment. Eligible
  matches updated the local template. A rejected finger left the template
  unchanged, and the service exited after 30 seconds of inactivity.
  The small hardware sample does not establish a change in error rates.
