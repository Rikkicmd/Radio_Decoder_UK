# RSP Digital Decoder

A portable Windows program that receives and decodes digital radio on the 2 m and 70 cm amateur bands with an SDRplay
RSP1A. There is no installer: extract the folder, plug in the receiver and press Start.

![The program scanning 70 cm and decoding a DMR call](docs/screenshot.png)

*The screenshot shows test signals from a simulated receiver.*

## Download

**[Download version 1.0 for 64-bit Windows 10 or 11](https://github.com/Rikkicmd/Radio_Decoder_UK/raw/main/download/RspDigitalDecoder-1.0.zip)**

> **Status:** version 1.0 has decoded DMR from a handheld radio on a real RSP1A. The other modes have been tested with
> recorded or generated signals and a simulated receiver, but not yet confirmed off air.

## Getting started

1. Install the [SDRplay API 3.x](https://www.sdrplay.com/api/). It is the receiver's driver, and SDRplay's licence means it
   can't be included here.
2. Extract the zip to a folder you can write to, such as Documents or a USB stick.
3. Close any other SDR program, run `RspDigitalDecoder.exe` and press **Start**. Windows may warn about an unknown
   publisher, because the program is not signed.
4. Pick a channel from the list, type a frequency or click a signal in the spectrum. The mouse wheel zooms, dragging moves
   the view, and a right click shows the whole band.
5. Choose a mode along the top, or leave it on **Auto** to listen for every digital mode at once.

**Scan** moves between the signals in the visible part of the band and stops on those it can decode.

## Modes and what they show

| Mode | Details shown |
| --- | --- |
| DMR | Colour code, time slot, talk group or private call, radio ID, talker alias, position, bit errors |
| D-STAR | Callsigns, repeater route, text message, position |
| Yaesu System Fusion | Callsigns, repeater, group ID, voice or data type |
| NXDN (6.25 and 12.5 kHz) | Radio access number, talk group, unit ID |
| dPMR | Colour code, called ID, caller ID |
| P25 Phase 1 | Network access code, talk group, unit ID, encryption |
| M17 | Channel access number, callsigns, text |
| APRS (1200 and 9600 baud) | Callsign, path, position, text |
| POCSAG (512, 1200 and 2400 baud) | Pager address, function, message |
| Analogue FM | Voice only |

Encrypted calls are logged but stay silent. TETRA and P25 Phase 2 are not supported.

## Files beside the program

| File | Purpose |
| --- | --- |
| `channels.csv` | Your channel list: name, frequency in MHz, mode. It comes with UK channels |
| `dmrids.csv` | Optional. Save `user.csv` from [radioid.net](https://radioid.net) under this name to see callsigns beside DMR IDs |
| `logs/` | A CSV file of calls for each day |
| `recordings/` | Signals saved with **Receiver > Record signal**, which can be played back in the program |
| `settings.ini` | Written by the program. Delete it to go back to the defaults |

## If something goes wrong

- **No RSP1A was found:** close SDRuno, SDRconnect and similar programs, then unplug the receiver and plug it in again.
- **The SDRplay service did not answer:** restart "SDRplay API Service" in Windows Services.
- **Overload:** turn RF gain down under Receiver.
- **Garbled or missing decodes:** tune to the middle of the signal and set the frequency correction under Receiver.

## Building

On Linux with CMake and the MinGW-w64 posix compiler (`g++-mingw-w64-x86-64-posix` on Debian and Ubuntu):

```sh
cmake -B build -DCMAKE_TOOLCHAIN_FILE=windows.cmake
cmake --build build -j4
```

Copy `data/channels.csv` beside `build/RspDigitalDecoder.exe`. Without the toolchain file, only `decode_file` is built, which
runs the decoders over recordings. `test/` also holds a signal generator, a stand-in for the SDRplay driver and a check of
the driver's binary interface.

## Licence

GPL-3.0-or-later, without any warranty: see [LICENSE](LICENSE). It includes modified copies of
[DSDcc](https://github.com/f4exb/dsdcc) (GPL 3) and [mbelib](https://github.com/szechyjs/mbelib) (ISC), a subset of
[Codec 2](https://github.com/drowe67/codec2) (LGPL 2.1), and [Dear ImGui](https://github.com/ocornut/imgui) (MIT). Their
licences are in [licences](licences) and `third_party`.

You are responsible for following the law on receiving radio transmissions where you live.
