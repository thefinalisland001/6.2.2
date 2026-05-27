# LCD Only Test

Standalone ESP-IDF test app for the DOIT AI Eye Vision dual ST7735 128x128 LCD path.

This app only:

- drives `GPIO10` high for the board power latch
- initializes the ST7735 SPI pins
- initializes one or both LCD chip-select pins
- draws a moving color pattern

It does not initialize camera, audio, network, buttons, NFC, touch, battery ADC, or I2C.

## LCD Panel Mask

`LCD_PANEL_MASK` selects which panel CS pins are initialized:

- `1`: CS1 only, `GPIO0`
- `2`: CS2 only, `GPIO3`
- `3`: both panels

Default is `3`.

Important: CS1 uses `GPIO0`, which is an ESP32-S3 boot strapping pin. If the LCD hardware pulls `GPIO0` low during reset, the chip can enter download mode before this test app starts.

## Build

```sh
source ~/esp/v5.5.2/esp-idf/export.sh
idf.py -C tools/lcd_only_test set-target esp32s3
idf.py -C tools/lcd_only_test build
```

Build CS2-only:

```sh
idf.py -C tools/lcd_only_test -DLCD_PANEL_MASK=2 build
```

## Merge

```sh
mkdir -p tools/lcd_only_test/dist
cd tools/lcd_only_test/build
python -m esptool --chip esp32s3 merge_bin -o ../dist/lcd_only_test_esp32s3_merged.bin @flash_args
```

## Flash

```sh
python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 460800 --before default_reset --after hard_reset write_flash @tools/lcd_only_test/build/flash_args
```
