# ch340disp

Linux userspace driver for USB display panels (UsbPCMonitor 3.5"/5"/7", Turing Smart Screen) that use the CH340 USB-UART bridge.

## Supported hardware

| Model | Native resolution | HELLO response |
|---|---|---|
| UsbPCMonitor 3.5" | 320×480 | `{1,1,1,1,1,1}` |
| UsbPCMonitor 5" | 480×800 | `{2,2,2,2,2,2}` |
| UsbPCMonitor 7" | 600×1024 | `{3,3,3,3,3,3}` |
| Turing Smart Screen 3.5" | 320×480 | (any other) |

All panels present as VID=0x1A86 / PID=0x5722 via the Linux `cdc_acm` driver.

## Prerequisites

- `gcc`, `make`
- Optional: `libusb1-devel` (or `libusb-1.0-dev`) for the USB backend

The `cdc_acm` kernel module must be loaded (it is on all mainstream distros by default). No other runtime dependencies beyond libc and pthreads.

## Build

```sh
make
```

NEON SIMD is detected automatically at compile time:

- **aarch64**: `__ARM_NEON` is defined by default; no extra flags needed.
- **armv7l**: `-mfpu=neon-vfpv4 -mfloat-abi=hard` is added automatically.
- **other**: scalar fallback, no NEON.

If `libusb-1.0` is found via `pkg-config`, the USB backend is compiled in (`-DHAVE_LIBUSB`).

Optional install to `~/bin/`:

```sh
make install
```

## Quick start

Probe the display, then start the sysmon dashboard:

```sh
./ch340disp probe
./ch340disp sysmon
```

`sysmon` runs until interrupted (Ctrl-C). It clears the screen to black on exit.

## Command reference

| Command | Options | Description |
|---|---|---|
| `probe` | | Detect display, print model, resolution, orientation |
| `sysmon` | `--interval <secs>` | Live system monitor (CPU, RAM, temp, disk, net) |
| `bench` | `--frames <n>` | End-to-end throughput benchmark (encode + display) |
| `bench-encode` | | RGB565 encode-only benchmark, no display required |
| `display <file.ppm>` | | Display a P6 PPM image; scales to fit if oversized |
| `test` | | Colour bars followed by text overlay |
| `clear` | | Fill display with black |
| `brightness <0-100>` | | Set backlight level and exit |

### Global options

| Flag | Default | Description |
|---|---|---|
| `--port <dev>` | auto (`/dev/ttyACM*`) | Serial device path |
| `--backend tty\|usb` | `tty` | I/O backend |
| `--brightness <0-100>` | `80` | Backlight level applied on open |
| `--orient <0-3>` | unchanged | Orientation: 0=portrait, 1=reverse-portrait, 2=landscape, 3=reverse-landscape |
| `--interval <secs>` | `1` | Sysmon refresh interval |
| `--frames <n>` | `10` | Frame count for `bench` |

## Performance

The bottleneck is the CH340 UART link, not the CPU.

| Stage | Rate |
|---|---|
| UART ceiling (115200 baud, 8N1) | 11.25 KB/s raw ≈ 11 KB/s effective |
| Full 320×480 frame (307,200 bytes RGB565) | ~27 s at raw baud ceiling |
| Typical `bench` result (protocol overhead) | ~5 s/frame end-to-end |
| RGB565 encode, NEON path (aarch64) | ~1185 MB/s |
| RGB565 encode, scalar path | ~200 MB/s |

The NEON encoder processes a 320×480 frame in under 1 ms. The wire transfer dominates entirely. Partial-region updates are not currently implemented; every frame is a full-screen write.

## Protocol

The panel speaks a proprietary binary protocol over the serial link at **115200 baud, RTS/CTS** flow control.

### 6-byte command packet

Each command is a 6-byte packet encoding four 10-bit coordinates and a command byte:

```
b[0] = x >> 2
b[1] = ((x & 3) << 6) | (y >> 4)
b[2] = ((y & 15) << 4) | (ex >> 6)
b[3] = ((ex & 63) << 2) | (ey >> 8)
b[4] = ey & 0xFF
b[5] = cmd
```

`x`, `y` = top-left corner; `ex`, `ey` = bottom-right corner (inclusive).

### Key command codes

| Code | Name | Purpose |
|---|---|---|
| 69 | `CMD_HELLO` | Query device identity |
| 101 | `CMD_RESET` | Reset panel |
| 102 | `CMD_CLEAR` | Clear to white |
| 103 | `CMD_TO_BLACK` | Clear to black |
| 108/109 | `CMD_SCREEN_OFF/ON` | Backlight on/off |
| 110 | `CMD_SET_BRIGHTNESS` | Set backlight level |
| 121 | `CMD_SET_ORIENTATION` | Set display orientation |
| 195 | `CMD_DISPLAY_PIXELS` | Write pixel region |
| 197 | `CMD_DISPLAY_BITMAP` | Write bitmap region |

### HELLO detection

Send `CMD_HELLO` (cmd=69, all coordinates zero) and read 6 bytes back. The response bytes identify the panel model (see table above). Any unrecognised response is treated as Turing Smart Screen 3.5".

### Pixel data format

Pixels follow the command packet immediately as **RGB565 little-endian** (2 bytes/pixel, row-major). The NEON path processes 8 pixels per iteration using `vld3_u8` / `vst1q_u16`.

## libusb backend

The default `tty` backend opens `/dev/ttyACM*` via termios. The `usb` backend uses libusb-1.0 to talk directly to the CH340 over USB bulk transfers, bypassing `cdc_acm`.

The `usb` backend is useful when:
- `cdc_acm` is not loaded or is blocked by a udev rule
- you want to avoid the termios layer
- you are debugging USB-level behaviour

To enable, install `libusb1-devel` before building; the Makefile detects it automatically. To use at runtime:

```sh
./ch340disp --backend usb probe
```

The `usb` backend requires either root or a udev rule granting access to the device node.

## Related

Python implementation with the same protocol: `~/dev/usb-monitor/`
