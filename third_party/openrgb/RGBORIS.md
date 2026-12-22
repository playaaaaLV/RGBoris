# OpenRGB inside RGBoris

The device support of OpenRGB 1.1, built into RGBoris as a library (no OpenRGB window, server or plugins).

- Source: https://gitlab.com/CalcProgrammer1/OpenRGB, tag `release_1.1` (2026-10-16),
  archive `OpenRGB-release_1.1.zip`, SHA-256 `8354bc6a37b0b8054efab0a08498ae6343a608961bc082951e25cb93e5dc0e00`.
- License: GPL-2.0-or-later, a few files GPL-2.0-only (see `LICENSE`); RGBoris as a whole is therefore distributed
  under the GPL version 2.
- Left out of this copy: the Qt interface (`qt/`, except for `qt/hsv.h` and `qt/hsv.cpp`, which are plain colour
  helpers that some controllers use), `startup/`, packaging (`debian/`, `fedora/`, `flatpak/`, `mac/`),
  `Documentation/`, `scripts/`, and the dependencies not used on Windows x64 here (Qt colour wheel, Philips Hue and
  its TLS library mbedtls, macOS and MinGW/older Visual Studio builds of libusb).
- Not built: QMK keyboards and plugins (they need Qt), Philips Hue (needs mbedtls), suspend/resume handling.
- RGBoris changes nothing in these files. It builds them with `hid_enumerate` renamed to
  `rgboris_hid_enumerate` (see `src/devices/openrgb_hid_filter.cpp`), so devices that RGBoris drives itself or must not
  touch (Logitech devices owned by G HUB) are never seen by OpenRGB.
