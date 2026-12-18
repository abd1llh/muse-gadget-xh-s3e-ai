# Muse Gadget — XH-S3E-AI backup

Source-only backup of Abdallah's custom Muse Gadget board port, prepared 2026-12-18
before any MuseDive trial, so the current gadget system can be restored.

## Board

- MINI ESP32-S3-N16R8, silkscreen XH-S3E-AI V1.0
- 16 MB flash (DIO), 8 MB octal PSRAM
- Mic I2S: WS GPIO4, SCK GPIO5, DIN GPIO6
- Speaker I2S: DOUT GPIO7, BCLK GPIO15, LRCK GPIO16
- OLED SSD1306 128x64 I2C: SDA GPIO41, SCL GPIO42, address 0x3C
- BOOT GPIO0, Volume+ GPIO40, Volume- GPIO39, WS2812 GPIO48

## What is in this backup

- `xh-s3e-ai.patch` — all modifications to the upstream Muse Gadget SDK
  (facebookincubator/muse-gadget-sdk) at commit `9ba49f8`
  ("esp32: add optional Noise attestation hooks (#588)").
- `esp32/devices/sdkconfig.xh-s3e-ai` — new board config (untracked upstream).
- `esp32/main/voice_board_xh_s3e_ai.c` — new voice driver (untracked upstream).

## What is deliberately NOT here

- **No firmware binary.** The built `.bin` files have the Muse SDK token
  embedded in them, so they must never be committed to GitHub, public or private.
- **No SDK token.** Get a fresh token from gadgets.muse.ai at restore time and
  inject it into the build config only, then scrub it back out after building.

Local merged images kept off-GitHub, for hash verification only:
- firmware-rev5-merged.bin SHA-256 `b877b66e68e639009ca28e3ac850f2cec44b22e8bc8531443054ccf5eb40cd22`
- firmware-rev4-merged.bin SHA-256 `c1e16d0b47f33bce63969a2d9866a5d01e8d173685a68f760786168c6f7c3bfb`

Note: whether rev5 was flashed to the board is unconfirmed; rev4-merged is the
image known to have paired and worked on 2026-12-16.

## Restore

1. Clone facebookincubator/muse-gadget-sdk and check out commit `9ba49f8`.
2. Apply `xh-s3e-ai.patch`, then copy the two `esp32/...` files into place.
3. Build with ESP-IDF v6.0.3 for board `xh-s3e-ai`, injecting a fresh SDK token
   into the build config for the build only.
4. Flash the merged image at `0x0` with esptool (chip esp32s3) over a USB data cable.
5. Pair again in the Muse iPhone app: Settings → Devices → Developer mode on,
   then Add Device. Wi-Fi provisioning and pairing do not survive an erase.
