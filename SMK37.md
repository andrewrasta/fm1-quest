# FM1 Quest on the SMK-37 (beta)

FM1 Quest also builds for the M-VAVE SMK-37, a 37-key controller with the same AC791N chip as the FM-1. The FM-1 build
is unchanged; everything for the SMK-37 is behind `BOARD_SMK37`.

## Supported models

- **SMK-37 Pro**: the default build (package identity `SMK-37 Pro_900`).
- **SMK-37 Elite**: `MODEL=elite` or `SMK_MODEL=elite` (identity `SMK-37 Elite_900`).
- **MKE-P37**: `MODEL=mke` or `SMK_MODEL=mke` (identity `MKE-P37_900`).

All of them are the same hardware. Each build carries its model's name, so the stock updater still takes that
unit's stock package later: install the package for your model. The installers take a package only for the
connected keyboard (an FM-1 package is refused on any SMK, an SMK package on an FM-1); the unit's own stock
package is the same model, so the way back to stock is always open.

## Controls

The FM-1's manual still applies; the SMK-37's controls map onto the FM-1's like this.

| SMK-37 | FM1 Quest |
| --- | --- |
| Keys F3..G5 (the middle 27) | the FM-1's 27 keys, with velocity and the unit's factory velocity curve (`trimdat`) |
| Keys C3..E3 and G#5..C6 (the outer 10) | more notes for the synth (its key map, scale and octave, with velocity) |
| 16 pads | the 16 white keys F3..G5, with velocity, low notes on the bottom row; where the keys are a grid (the step sequencer, NAME, LIVE, the held layers) steps 1–8 are the top row and 9–16 the bottom row. Lit in the screen's thermal / palette theme and accent colours |
| K1 | MASTER (volume) |
| K2 / K3 / K4 | SELECT / ALGORITHM (engine) / PRESETS |
| K5..K8 | KNOB 1..4 (shown as `K5`..`K8` on screen) |
| FX, SCALE, CHORD, NOTE REPEAT, PARA, GLOBE | FX, SCL, ENV, LFO, EDIT, GLO |
| PATCH / BT | HOME / SAVE |
| ARP / SEQ | ARP / SEQ |
| SEQ PLAY / SEQ REC | PLAY / REC |
| OCTAVE- / OCTAVE+ | OCT- / OCT+ |
| KNOB BANK | as HOME held: opens or closes the menu (lit while the menu is open) |
| < / > | the previous / next page of the current page group; in the menu, the previous / next row; on HOME, > is HOME tapped |
| FADER BANK | what the faders set: **A LEVEL** (part level), **B MACROS** (BRITE, TIMBR, MOTN, SPACE / HYBRID E5..E8), **C REV** send, **D DLY** send (lit off bank A) |
| Faders 1..4 | the four controls in the current bank; a fader takes over only once it moves |
| Pitch wheel | pitch bend (2 semitones unless set by GLO > MIDI > BEND, RPN 0 or HYBRID's bend range); also sent as MIDI |
| Mod wheel | vibrato and MIDI CC1 (`MODW` in the modulation matrix); also sent as MIDI |
| OCTAVE- + OCTAVE+ held at power-on | HARDWARE CALIBRATION: teach the buttons and knobs again |

The SMK-37's TRS jack is a MIDI output (fed by `smk_midi_out.h`); there is no TRS MIDI IN. MIDI IN and OUT work over USB.

## Build

See [BUILDING.md](BUILDING.md) for the toolchain.

```sh
BOARD=smk37 ./build.sh                     # build/fm1-quest-smk37.fwsc (SMK-37 Pro)
BOARD=smk37 SMK_MODEL=elite ./build.sh     # build/fm1-quest-smk37-elite.fwsc
BOARD=smk37 SMK_MODEL=mke ./build.sh       # build/fm1-quest-smk37-mke.fwsc
./build.sh                                 # the FM-1 build again before tests/run_tests.sh (the tests use its files)
```

## Install

Connect the keyboard by USB and run, with the package for your model:

```sh
python3 tools/fm1_install.py build/fm1-quest-smk37.fwsc
```

`fm1_install.py` needs `mido` and `python-rtmidi` (`pip3 install mido python-rtmidi`). It checks that the package
is for the connected model.

## Going back to the stock firmware

Install the manufacturer's firmware package for your model with the manufacturer's updater, or from the web installer's
return section. It works directly, because the installed package keeps the keyboard's model name. `tools/fm1_install.py`
can also install the stock SMK-37 Pro V016 package.

## Safety

- Back up first: take a full 1 MiB flash backup (`smk37-backup.bin`) and have the stock package for your model and the
  manufacturer's updater ready before you install.
- Keep the USB cable connected until the install has finished and the keyboard has restarted.
- The first start clears the stock firmware's settings, and any other firmware's data, in the shared data area (`FMQUEST`
  owner tag at `0xAF000`).
- The stock firmware's key, knob and fader mapping (in `USRFLASH`, `0xC2000–0xEAFFF`) is untouched until a user sample or
  wavetable is stored in `USR1` or `USR2` (at which point the `usrdata` marker at `0xEAFF8` is erased so a stock rollback
  rebuilds the factory mapping cleanly).
- The firmware never writes the keyboard's calibration (`0xC0000–0xC1FFF`), stock resources (`0xF4000–0xFDFFF`),
  bootloader/header (`0x00000–0x03FFF`) or key areas (`0xFF000–0xFFFFF`); the flash map refuses them at compile time
  and again in the RAM flash driver.
- Installing other firmware is at your own risk.
