# ESP32-S3 NES / Gametank / Atari / Microvision Emulator

````
__        _____ ____  
\ \      / /_ _|  _ \ 
 \ \ /\ / / | || |_) |
  \ V  V /  | ||  __/ 
   \_/\_/  |___|_|    
````
This project is a Work In Progress...


This repo is based off a project located at:
https://github.com/derdacavga/Esp32-S3-nes-emulator-by-DSN

which is based off of nofrendo located at:
https://github.com/espressif/esp32-nesemu/tree/master/components/nofrendo

Description:
Originally this project was a diy style nes emulator project but I rewrote all of the hardware abstractions and redesigned the hardware to create a paddle-controller centered retro gaming platform, mainly for my personal use and amusement. In addition to NES, it supports Atari, Microvision, and Gametank (under construction)

## Licensing & Attributions

The compiled firmware binary as a whole is licensed under the **GNU General Public License v2.0 (GPLv2)** (see the root `LICENSE` file).

Original hardware abstraction, display/audio drivers, rotary paddle input handling, and launcher UI code written for this project are licensed under the **MIT License**.

This firmware incorporates and adapts the following open-source emulator cores, each located in its respective component directory with its original license and copyright notices preserved:

* **Stella (Atari 2600)** – Copyright (c) 1995–2026 Bradford W. Mott, Stephen Anthony, and the Stella Team. Licensed under the **GNU General Public License v2.0 (GPLv2)**[cite: 1].
* **Nofrendo (NES)** – Copyright (c) 1998–2000 Matthew Conte. Licensed under the **GNU Library General Public License v2.0 (LGPLv2)**.
* **GameTank Emulator** – Licensed under the **MIT License**.
* **Microvision Emulator (Build 14)** – Copyright (c) 2014 Paul Robson. Released as open source with attribution required (*"It all is open source - do what you wish with it, please keep attributions however"*).
