RSP DIGITAL DECODER 1.0
Digital radio decoder for the SDRplay RSP1A, for the 2 m and 70 cm bands. Windows 10 or 11, 64-bit.

GETTING STARTED
1. Install the SDRplay API 3.x from https://www.sdrplay.com/api/ if it is not on the PC already.
   It is the driver for the receiver and the only thing that has to be installed.
2. Extract this folder anywhere you can write to, such as Documents or a USB stick.
3. Plug in the RSP1A, close any other SDR program, run RspDigitalDecoder.exe and press Start.
   Windows may warn that the program is from an unknown publisher, because it is not signed.

USING IT
- Choose a frequency from the channel list, type one, or click a signal in the spectrum. The mouse wheel
  zooms, dragging moves the view, and a right click shows the whole band again.
- Choose a mode along the top. Auto listens for all the digital modes at once and lights up the one it hears.
- Scan moves between the signals in the visible part of the band and stops on those it can decode.
- Receiver > DMR time slot chooses which slot you hear. The details of both slots are always shown.
- The spike in the middle of the receiver's span comes from the receiver itself.

WHAT EACH MODE SHOWS
DMR         colour code, time slot, talk group or private call, radio ID, talker alias, position, bit errors
D-STAR      callsigns, repeater route, text message, position
Fusion      callsigns, repeater, group ID, voice or data type (voice and data 1 and 2)
NXDN        radio access number, talk group, unit ID (6.25 and 12.5 kHz)
dPMR        colour code, called ID, caller ID
P25         network access code, talk group, unit ID, encryption (Phase 1)
M17         channel access number, callsigns, text
APRS        callsign, path, position, text (1200 and 9600 baud)
POCSAG      pager address, function, message (512, 1200 and 2400 baud)
Encrypted calls are logged but stay silent. TETRA and P25 Phase 2 are not supported.

FILES
channels.csv    your channel list: name, frequency in MHz, mode
dmrids.csv      optional. Save the user list from https://radioid.net (user.csv) under this name to see
                callsigns beside DMR radio IDs
logs            one spreadsheet file of calls for each day
recordings      signals saved with "Record signal". If something does not decode, a recording helps to find out why
settings.ini    written by the program. Delete it to go back to the defaults

TROUBLE
- No RSP1A found: close SDRuno, SDRconnect and similar programs, then unplug the receiver and plug it in again.
- The service did not answer: restart "SDRplay API Service" in Windows Services.
- Overload: turn RF gain down under Receiver.
- Weak or garbled decoding: tune to the middle of the signal, and set the frequency correction under Receiver.

LICENCE
GPL-3.0-or-later, without any warranty. The full source is in the source folder. It uses DSDcc (GPL 3), mbelib (ISC),
Codec 2 (LGPL 2.1) and Dear ImGui (MIT); their licences are in the licences folder.
You are responsible for following the law on receiving radio transmissions where you live.
