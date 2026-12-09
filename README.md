# ESP32-S3 NES / Gametank / Atari / Microvision Emulator

This repo is based off of the located at:
https://github.com/derdacavga/Esp32-S3-nes-emulator-by-DSN

which is based off of nofrendo located at:
https://github.com/espressif/esp32-nesemu/tree/master/components/nofrendo

Description:
Originally this project by derdacavga was a fairly friendly diy style project which required only a handful of off-the-shelf modules including an spi display, i2c audio, power module, and lots of buttons.

I morphed the project into a sort of hardware platform for what I hope will be a low-cost retro handheld with the analog paddle as the main controller.

## Licensing & Attributions

The compiled firmware binary as a whole is licensed under the **GNU General Public License v2.0 (GPLv2)** (see the root `LICENSE` file).

Original hardware abstraction, display/audio drivers, rotary paddle input handling, and launcher UI code written for this project are licensed under the **MIT License**.

This firmware incorporates and adapts the following open-source emulator cores, each located in its respective component directory with its original license and copyright notices preserved:

* **Stella (Atari 2600)** – Copyright (c) 1995–2026 Bradford W. Mott, Stephen Anthony, and the Stella Team. Licensed under the **GNU General Public License v2.0 (GPLv2)**[cite: 1].
* **Nofrendo (NES)** – Copyright (c) 1998–2000 Matthew Conte. Licensed under the **GNU Library General Public License v2.0 (LGPLv2)**.
* **GameTank Emulator** – Licensed under the **MIT License**.
* **Microvision Emulator (Build 14)** – Copyright (c) 2014 Paul Robson. Released as open source with attribution required (*"It all is open source - do what you wish with it, please keep attributions however"*).
