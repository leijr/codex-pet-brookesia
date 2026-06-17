# Tesla Model 3 Display

ESP32-S3 Touch AMOLED 1.75 firmware for a read-only Tesla Model 3 dashboard.

This branch keeps the Waveshare ESP-Brookesia launcher/app shell and auto-opens a
`Tesla Display` app on boot. The app shows vehicle speed, SOC, gear, and CAN
link state from a 2021 China-made Tesla Model 3 / Model 3/Y style CAN bus.

## Hardware

The Waveshare ESP32-S3-Touch-AMOLED-1.75 does not include a CAN transceiver.
The ESP32-S3 has a TWAI controller, but CANH/CANL must go through an external
3.3V logic CAN transceiver such as SN65HVD230 or a 3.3V TJA1051 module.

ESP32-S3 board to CAN transceiver:

| Board pin | CAN transceiver pin |
| --- | --- |
| `3V3` | `VCC` |
| `GND` | `GND` |
| `GPIO17` | `TXD` / `D` |
| `GPIO18` | `RXD` / `R` |

CAN transceiver to Tesla Model 3/Y OBD-II adapter:

| OBD-II adapter pin | CAN transceiver pin |
| --- | --- |
| `6` | `CANH` |
| `14` | `CANL` |
| Ground | `GND` |

Power the display from USB-C or a fused 12V-to-5V converter. Do not connect
vehicle 12V directly to `3V3`, and do not add an extra 120 ohm termination
resistor to the vehicle CAN bus.

## Decoded Signals

The firmware is listen-only and does not transmit CAN frames.

Default Model 3/Y signal mapping:

| Value | CAN ID | Signal |
| --- | --- | --- |
| Speed | `0x257` | `DI_vehicleSpeed`, scale `0.08`, offset `-40`, kph |
| Gear | `0x118` | `DI_gear`, `1=P`, `2=R`, `3=N`, `4=D` |
| Range | `0x33A` | `UI_expectedRange`, scale `1.6`, km |
| SOC | `0x33A` | `UI_actualSOC`, `UI_usableSOC` |

If a later vehicle firmware or adapter exposes different frames, update the
central decode specs in `components/codex_pet_app/tesla_can.cpp`.

## Build And Flash

```sh
cd /Users/leijirong/Desktop/Pet/codex-pet-brookesia
. "$IDF_PATH/export.sh"
idf.py menuconfig
idf.py build
idf.py -p /dev/cu.usbmodem2101 flash monitor
```

Configure these values in `menuconfig` under `Tesla Display` when needed:

- `TWAI TX GPIO`, default `17`
- `TWAI RX GPIO`, default `18`
- `CAN bitrate`, default `500000`
- `CAN stale timeout`, default `1500`
- `Use demo telemetry instead of CAN`, default disabled

## Bench Test

For first flash, enable `Use demo telemetry instead of CAN`, build, and verify
the speed/SOC/gear UI without connecting to the vehicle.

For vehicle testing:

1. Disable demo mode.
2. Connect ESP32-S3 -> CAN transceiver -> Tesla OBD-II adapter.
3. Flash and monitor logs.
4. Confirm the UI changes from `NO CAN` to `LIVE`.
5. Disconnect CANH/CANL and confirm the UI changes to `STALE`.

`sdkconfig`, `dependencies.lock`, `build/`, and `managed_components/` are
intentionally ignored because they contain local settings, generated files, or
downloaded dependencies.
