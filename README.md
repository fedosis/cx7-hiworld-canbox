# Mazda CX-7 HiWorld CAN box

Experimental firmware for an N32G432-based Raise RZ-MZD05 CAN box, adapted for an early Mazda CX-7 with a Bose amplifier and an Android head unit set to **HIWORLD-Mazda-CX7-ALL(H)**. The box translates HiWorld UART messages into Mazda CAN messages; the hardware remains Raise.

## What it does

- **Volume buttons:** head-unit levels 0–12 pass through unchanged. Levels 13–36 are mapped linearly (rounded to the nearest integer) so 36 reaches the amplifier's level 63. For example, 12 → 12, 13 → 14, and 20 → 29.
- **Mute and amplifier menu:** mute preserves the requested volume. The dedicated amplifier menu keeps its native 0–63 volume scale and can also send balance, fade, bass, treble and AudioPilot settings.
- **Clock:** the hour and minute controls emit CAN frames. The `:00` command is intentionally ignored.

UART and CAN traffic were checked on the bench. Host tests check the message bytes and volume mapping. The amplifier's audible response and the clock display in the car have not yet been confirmed. This is not a drop-in update for arbitrary CAN boxes or stock firmware.

## Build and test

Requires GNU Make, a host C compiler, Python 3 and the Arm GNU (arm-none-eabi) toolchain for cross-compiling:

```sh
make SANITIZE= test
make TOOLCHAIN=arm-none-eabi-
```

The build outputs `build/canbox.bin` (application), `build/boot.bin` (bootloader), and `build/canbox-full.bin` (combined image). The application expects the compatible custom bootloader and is linked at `0x08002000`. The test build on the bench updated the application and its boot record only.

## Flashing

See the [flashing guide](docs/FLASHING.md) for the application-only SWD update and post-flash checks.

## Credits and license

**Hermes Agent** led the firmware implementation for the CX-7 / HiWorld adaptation. **Fedosis** directed the project, set up the bench, and tested the hardware.

Based on [razziedazzel's Raise RZ-MZD05 firmware for Mazda 6 GH](https://github.com/razziedazzel/mazda6-canbox-firmware), upstream revision `17233a1e073b1f7e9e05caedfaeb0fd2ec31d441`. Thanks to **razziedazzel** for the original firmware, N32G432 board support, bootloader and Mazda protocol groundwork.

The project code retains the upstream [MIT license](LICENSE). The bundled Nations SDK files retain [their own license](vendor/nations/LICENSE.txt).
