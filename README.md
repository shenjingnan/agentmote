# AgentMote

AgentMote is ESP-IDF firmware for an ESP32-S3 handheld controller that presents
itself as a Codex Micro-compatible BLE HID device. Four vertically arranged
buttons provide push-to-talk, send, approve, and guarded decline actions.

This is an independent, unofficial compatibility project. See
[NOTICE.md](NOTICE.md) before distributing a device or firmware image.

## What v1 does

- Advertises over BLE as `Codex Micro` using the compatible vendor HID report.
- Uses Just Works bonding and reconnects after a host disconnects.
- Maps GPIO47, GPIO0, GPIO39, and GPIO40 to the core Codex voice workflow.
- Answers the host RPC methods used for version, status, lighting, and focused
  application synchronization.
- Exposes firmware APIs for additional Codex key, joystick, and battery events.
- Uses a bounded 4096-byte receive buffer and validates report fragment sizes.

AgentMote does **not** transmit microphone audio. Select the Mac microphone, a
DJI receiver, or another audio input in macOS/ChatGPT. The board is only the
remote push-to-talk controller. The I2S audio pins from `bread-compact-wifi`
are recorded in `main/board_config.h` for future work but are not initialized.

## Hardware

Target: ESP32-S3 with the pin assignment from Xiaozhi
`bread-compact-wifi`.

The handheld layout is ordered from top to bottom:

| Position | GPIO | Codex action | Gesture |
| --- | ---: | --- | --- |
| Top | 40 | Decline (`ACT08`) | Hold for at least 700 ms, then release |
| Upper middle | 39 | Approve (`ACT07`) | Press and release |
| Lower middle | 0 / BOOT | Send (`ACT12`) | Press and release |
| Bottom | 47 | Mic (`ACT10`) | Hold to talk, release to stop |

Each normally-open switch connects its GPIO to GND when pressed. The firmware
enables the ESP32-S3 internal pull-ups; do not connect a switch to 3.3 V or 5 V.
GPIO0 still selects the ROM download mode when held during reset. At runtime it
acts as Send, and startup input handling waits for it to be released before
accepting button events.

## Build

The validated SDK is ESP-IDF v5.5.2. In this environment, `load_idf` is a zsh
alias for loading the SDK. An explicit equivalent is shown below because zsh
aliases do not expand in every non-interactive shell:

```sh
export IDF_PATH=/Users/nemo/esp/esp-idf
export ESP_PYTHON=python3.13
source "$IDF_PATH/export.sh"
idf.py set-target esp32s3
idf.py build
```

Flash and monitor after connecting the board:

```sh
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

Exit the monitor with `Ctrl+]`. The exact serial device name varies by board
and USB mode.

## Pair and use

1. Flash the firmware and reboot the board.
2. Open macOS System Settings > Bluetooth and connect to `Codex Micro`.
3. Open the ChatGPT desktop application with Codex Micro support.
4. Choose the desired microphone input in macOS or ChatGPT.
5. Hold GPIO47 while speaking and release it to stop.
6. Press GPIO0 to send the transcribed composer content.
7. Press GPIO39 to approve a request, or hold GPIO40 for 700 ms and release to
   decline it.

Changing the HID descriptor or identity can leave stale metadata in the host's
Bluetooth cache. If pairing stops working, forget `Codex Micro` on the host,
erase the board's stored bond, reboot, and pair again:

```sh
idf.py -p /dev/cu.usbmodemXXXX erase-flash flash monitor
```

## Windows

The firmware uses standard BLE HID over GATT, so Windows can pair with and
enumerate the device. Codex command handling still depends on a compatible
desktop host application. This project does not install a Windows bridge or
provide ASR, so BLE enumeration alone does not guarantee that Codex will react
to `ACT10` on Windows.

## Firmware API

The public interface in `main/codex_micro.h` supports future controls:

```c
codex_micro_send_key("ACT10", CODEX_KEY_PRESS, -1);
codex_micro_send_key("ACT10", CODEX_KEY_RELEASE, -1);
codex_micro_send_joystick(0.75f, 1.0f);
codex_micro_set_battery(95, false);
```

The wire identity and protocol are private compatibility behavior and may
change in a future ChatGPT desktop release. Physical-device validation should
include pairing from a clean host state, press/release delivery, disconnect
recovery, and host RPC responses.
