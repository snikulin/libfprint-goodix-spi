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
- SPI transactions follow host-side pacing at 10 MHz (10 ms gap between
  header and payload writes, 1.5 ms gap after read headers, and up to
  6 idle header retries), and stale `gpiod` edge events are drained on
  level waits and across `gdix51c0_bio_write` during the TLS handshake.
- The first contact frame waits 40 ms after touch detection. During
  capture, listener suppression arms atomically when the `0xb0` setmode
  ACK is dispatched and stays active through a 120 ms quiet window,
  followed by an 80 ms speculative peek holdoff. Speculative polling
  is opt-in (`GDIX51C0_LISTENER_POLL=1`) with a 150 ms minimum wait.
- In `--adaptive-only` mode, the patched `fprintd` also includes the
  abandoned-claim `open` guard so a vanishing client does not stall
  subsequent claims. Eligible matches update the local template, a
  rejected finger leaves it unchanged, and the service exits after 30
  seconds of inactivity.
