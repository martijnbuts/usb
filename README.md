# Doom engine for the ESP32-P4

PrBoom 2.5 as a library: `doom_engine_run()` plays until the player quits, and then leaves no memory, open file or
changed variable behind, so it can be started again.

- Imported from [giltal/ESP32_P4_Launcher](https://github.com/giltal/ESP32_P4_Launcher) `17d0cf9fad`, which took it
  from [retro-go](https://github.com/ducalex/retro-go).
- Changed here: mouse, WASD and mouse wheel; sleeping between tics; `port/` for memory, files, sound, input and picture
  through `struct doom_host`.
- `test/` builds it for a 32-bit PC and plays scripted games with [Freedoom](https://freedoom.github.io).
- `prboom/prboom_wad.h` holds the support file of PrBoom 2.5.0 (`prboom.wad`: fonts, menu pictures), under the same
  license. The game data itself is not included: you need the `DOOM.WAD` of your own copy, or Freedoom.

License: GNU GPL, version 2 or later, see `prboom/COPYING`. Authors: `prboom/AUTHORS`.
