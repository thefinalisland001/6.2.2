# IO10 Power Test

Standalone ESP-IDF test app for the DOIT AI Eye Vision power latch circuit.

## Pins

- `GPIO10`: power hold output, driven high after boot
- `GPIO46`: active-low key input

## Behavior

- Boot: drive `GPIO10` high to keep the board powered.
- Single click on `GPIO46`: print a log.
- Double click on `GPIO46`: print a custom-action placeholder log.
- Long press `GPIO46` for 3 seconds: drive `GPIO10` low and enter deep sleep.

## Build

```sh
source ~/esp/v5.5.2/esp-idf/export.sh
idf.py -C tools/io10_power_test set-target esp32s3
idf.py -C tools/io10_power_test build
```

Optional GPIO overrides:

```sh
idf.py -C tools/io10_power_test -DOUTPUT_GPIO=10 -DINPUT_GPIO=46 -DINPUT_SAMPLE_MS=20 build
```
