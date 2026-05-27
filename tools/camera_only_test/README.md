# Camera Only Test

Standalone ESP-IDF test app for the DOIT AI Eye Vision GC2145 DVP camera path.

This app only:

- drives `GPIO10` high for the board power latch
- initializes GC2145 over SCCB/I2C on `GPIO5`/`GPIO4`
- initializes the DVP camera pins
- opens `/dev/video2` and streams frames

It does not initialize LCD, audio, network, buttons, NFC, touch, or battery ADC.

## Build

```sh
source ~/esp/v5.5.2/esp-idf/export.sh
idf.py -C tools/camera_only_test set-target esp32s3
idf.py -C tools/camera_only_test build
```

## Merge

```sh
mkdir -p tools/camera_only_test/dist
cd tools/camera_only_test/build
python -m esptool --chip esp32s3 merge_bin -o ../dist/camera_only_test_esp32s3_merged.bin @flash_args
```

## Flash

```sh
python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 460800 --before default_reset --after hard_reset write_flash @tools/camera_only_test/build/flash_args
```
