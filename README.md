# WSHTF – Christly Meshtastic

A fork of the [Meshtastic firmware](https://github.com/meshtastic/firmware) for the **LilyGo T-Deck** with the Meshtastic UI (MUI, the `t-deck-tft` build), made for when the shit hits the fan. The mesh networking, radio and protocol code is unchanged from upstream, so the device works in a normal Meshtastic mesh and with the regular Meshtastic apps; the changes are in the on-device user interface and the few firmware hooks it needs.

## An app home screen

The home tab now opens on an **Apps** tab, a home screen like a phone's: iPhone-style tiles in a grid of 3 columns, each a rounded tile in the color of the control row buttons (so they follow the theme) with its name underneath. The standard home tab entries (node, battery, Bluetooth, location, clock and so on) moved to the **Info** tab next to it.

![The Apps tab of the home tab, in the Military theme](docs/screenshots/home-apps-right.png)

The apps are **Loved ones**, **Calculator**, **Currency**, **Units**, **Timer**, **Stopwatch**, **Alarm** and **GPS logger**, always in this order, then a **Games** folder and a **Crypto** folder (modular exponentiation and inverse, ECDH, DH, RSA and Shamir's secret sharing). A running timer or stopwatch and the next alarm show their time on a second line under the name, and the GPS logger shows how long it has been logging. Tiles are tapped, or selected with the trackball and the T-Deck keyboard like any other entry; closing an app selects its tile again, and closing an app opened from a folder goes back to the folder.

## The control row on the right, for right-handed use

The six buttons stacked vertically along the side of the screen (Home, Nodes, Group Channels, Messages, Map and Settings) are on the left in upstream Meshtastic. In this fork they can be on either side, and they're on the **right** by default: that's more ergonomic for right-handed people, whose right hand then reaches the buttons without crossing the screen, and most people are right-handed. _Settings → Control Row_ switches between right and left on the fly, so left-handed users can move them back; the choice is stored in `/prefs/uilayout.dat`.

| | |
| --- | --- |
| ![Control row on the right](docs/screenshots/home-apps-right.png) | ![Control row on the left, as upstream](docs/screenshots/home-apps-left.png) |
| **Right** (the default) | **Left** (as upstream) |

## The phone app and MUI at the same time

In upstream Meshtastic, a phone that connects over Bluetooth puts MUI into programming mode: the screen only says the device is connected, and the T-Deck can't be used until the phone goes away. In this fork both keep running. The phone sees every message and the screen keeps working, and text messages sent from the phone app show in MUI's chats too.

- A long press on the **Bluetooth** line of the home tab's Info tab turns Bluetooth on or off (the device restarts, and Wi-Fi goes off with it).
- Pairing uses a fixed PIN shown on that line, as MUI can't show a random one. While a phone is connected the line reads "Connected, PIN 123456".

## You decide when the phone's time and location are used

Upstream, the device silently takes over the time and the GPS location that the phone app sends. Here they're only an offer, and MUI asks first:

| | |
| --- | --- |
| ![Pop-up: The time isn't set. Set it from the phone connected over Bluetooth?](docs/screenshots/phone-time-popup-military.png) | ![Pop-up: The phone connected over Bluetooth reports its location. Take it as this device's location?](docs/screenshots/phone-location-popup-military.png) |
| **Time**, when the clock isn't set | **Location**, when the phone is more than 50 m away from the device's |

- **Time**: when the phone sends its time while the device's clock isn't set at all, a pop-up shows the phone's time and asks whether to set the clock from it. A row below _Date & Time_ in the settings updates the clock (and takes the phone's time zone) on demand, or says "Time is in sync with the phone." when they differ by at most 30 seconds.
- **Location**: whenever the phone reports a location more than 50 m from the device's own, a pop-up shows the coordinates and asks whether to take them as the device's location (or, with fixed position on, whether to make them the fixed position). A location answered with **No** isn't asked about again while the phone stays there. A row below the time row in the settings takes the phone's location on demand.

The pop-ups never appear over the lock screen.

## Satellite maps of whole continents

MUI's map shows tiles from the SD card, stored as one [PMTiles](https://docs.protomaps.com/pmtiles/) archive per map style (`/maps/<style>/<style>.pmtiles`). A satellite map at zoom levels 0–13 (about 15 m per pixel at zoom 13, enough to see roads, fields and buildings) of a large region is millions of tiles, and two limitations made that impractical:

- **No exFAT, so no file over 4 GiB.** FAT32 caps a file at 4 GiB, while a map of a continent is a single archive of tens of GiB. Storing the tiles as loose files instead doesn't help: on a large card each tile of about 10 KB takes up a whole cluster (128 KiB on a 128 GB exFAT card), so over 90% of the space is wasted. The firmware reads the card through ESP-IDF's FatFs, and ESP-IDF builds FatFs with exFAT switched off (`FF_FS_EXFAT 0` is hard-coded in its `ffconf.h`, with no setting for it). The T-Deck build patches that header to compile exFAT in, and the storage layer uses 64-bit file offsets, so one archive of any size can be read straight from an exFAT card.
- **No JPEG tiles.** The map app only decoded PNG tiles. Satellite imagery is published as JPEG (EOX Sentinel-2 cloudless, for instance), and as PNG it takes about three times the space. The map now recognises JPEG tiles by their signature and decodes them with LVGL's TJpgDec into the same RGB565 or greyscale images as PNG tiles, and accepts PMTiles archives whose tile type is JPEG.

The firmware also reads cards with a **GPT partition table**, not only MBR: FatFs is built with 64-bit sector addresses (`FF_LBA64`), which is what it needs to read a GPT. The first FAT or exFAT partition is used, so the map card can hold other partitions too (for example a bootable Linux system next to the T-Deck's data).

Together this makes a complete satellite map of a large region feasible on one card. Estimates for zoom 0–13 JPEG tiles, from the tile sizes of EOX Sentinel-2 cloudless (about 9 KB per tile at zoom 13, 12–16 KB at the lower levels) over the bounding box of the region, sea included; sea tiles are smaller, so real archives come out somewhat smaller:

| Region (zoom 0–13) | Archive |
| --- | --- |
| India | ≈ 7 GB |
| Contiguous United States | ≈ 14 GB |
| Europe from Portugal to the Urals | ≈ 33 GB |
| Europe including Iceland | ≈ 42 GB |
| Africa | ≈ 40 GB |
| Asia | ≈ 155 GB |
| The whole world | ≈ 920 GB at most |

| SD card | Usable | What fits, for example |
| --- | --- | --- |
| 128 GB | ≈ 119 GiB | Europe, Africa, India and the United States together (≈ 100 GB) |
| 256 GB | ≈ 238 GiB | Europe and all of Asia (≈ 195 GB), or Europe at zoom 0–14 (≈ 160 GB) |
| 1 TB | ≈ 931 GiB | the whole world at zoom 0–13 |

### Two maps at once

The map menu (a long press on the Map button, or `M` on the map) has two map lists: **Background** is the map as before, and **Foreground** (None by default) is a second map drawn over it, partly transparent, for example a street map over a satellite map. On the map, `Q` makes the foreground more transparent and `E` more opaque, in steps of 10%; the opacity shows for a moment in the middle of the screen. `B` shows or hides the brightness and contrast sliders in the map menu. The foreground map and its opacity are remembered.

## Games against boredom

The **Games** tile among the apps opens a folder with **Chess**, **Tic-tac-toe**, **Mines**, **Snake**, **Connect 4** and **Sudoku**, plus a **2P** version of Chess, Tic-tac-toe and Connect 4 for two players on one device. `X` closes a game and goes back to the folder. Chess, Tic-tac-toe, Connect 4, Mines and Sudoku keep the game in progress, also after a reboot, so it can be picked up again later.

![The Games folder](docs/screenshots/games-folder-military.png)

**Why they're there:** an emergency doesn't only consist of frightening moments. Very often it's mostly waiting: for the storm to pass, for the water to drop, for help to arrive, for the power to come back, or for daylight, hour after hour and sometimes day after day, without a phone that works, a television or the internet. That can be extremely boring, and long stretches of boredom and worry wear a person down. The games are there so you have something to occupy your mind with, and don't go coo-koo while you wait.

| | |
| --- | --- |
| ![Chess against the device](docs/screenshots/game-chess-military.png) | ![Tic-tac-toe](docs/screenshots/game-tictactoe-military.png) |
| **Chess** | **Tic-tac-toe** |
| ![Minesweeper](docs/screenshots/game-mines-military.png) | ![Snake](docs/screenshots/game-snake-military.png) |
| **Mines** | **Snake** |
| ![Connect 4 against the device](docs/screenshots/game-connect4-military.png) | ![Sudoku, with two clashing 5s in red](docs/screenshots/game-sudoku-military.png) |
| **Connect 4** | **Sudoku** |

- **Chess**: against the device at three levels (Easy, Normal, Hard), with all the rules: castling, en passant, promotion, check, mate and the draws. The device thinks in a task of its own, so the screen keeps responding; **Undo** takes back your last move and its answer. **Chess 2P** is the same board for two players.
- **Tic-tac-toe**: against the device (Easy, Normal, Hard: on Hard it always plays the best move, so the best you can do is a draw), or **Tic-tac-toe 2P** for two players.
- **Mines**: Minesweeper on a 10 × 8 field with 10, 14 or 18 mines. The mines are laid after the first cell is opened, never on or next to it. Tap or the arrows / W A S D move the selector, Space or the trackball press opens a cell and F flags it (or switch **Dig** to **Flag**); opening a number with as many flags around it opens its other neighbours. The best time per level is kept.
- **Snake**: a 20 × 16 field at three speeds (Slow, Normal, Fast), with the best score of each kept. The trackball, arrows or W A S D steer, a tap turns towards it, and Space or the trackball press starts and pauses. Closing the game pauses it.
- **Connect 4**: against the device (Easy, Normal, Hard: a search five moves deep), or **Connect 4 2P** for two players. Left / Right or A / D pick a column and Enter, Space or S drops a piece, 1–7 drop in that column, and on the touchscreen a tap picks a column and a second tap drops.
- **Sudoku**: random puzzles with a single solution at three levels (Easy 40 clues, Normal 32, Hard as few as it gets, 25 to 28). The selector moves as in Mines; Space or the trackball press activates a cell, then a number key (or the T-Deck letter it's printed on, no Alt needed) puts the number, Up and Down change it and Esc undoes. Clashing numbers are red, the cells with the selected number are tinted, and a 1–9 pad beside the grid is for touch. The best time per level is kept.

In all games H J K L also work like A S W D.

## Loved ones

The **Loved ones** app (a heart) opens a photo viewer for the pictures in the `LOVED ONES` folder on the SD card.

**Why it's there:** this app is for keeping up the morale of someone who is lost, for instance in the woods. Being lost is frightening and exhausting, and the will to keep going is often what decides whether a person makes it back. When the strength or the hope runs out, the faces of wife, husband, children, parents and friends are a reminder of who is waiting at home, and a reason to get up and keep walking until you're back with them. Put the photos of the people who matter most to you on the card before you head out.

- Supports JPEG and PNG photos, fitted to the screen, with large previous / next / close buttons for the touchscreen.
- Full-size phone photos work: JPEGs are streamed from the card and scaled down while decoding, so they fit in memory. PNGs are limited to 1 megapixel.

Making this reliable also fixed two crashes in the LVGL graphics library (JPEG scaling in tjpgd, and a heap overflow when decoding 16-bit PNGs).

## Android-style swipe pattern lock

The upstream screen and settings locks didn't work on the T-Deck (the PIN screen dimmed away right after waking up, and typed digits went into the hidden screen behind it). They are fixed here, and besides a **PIN** (1–16 digits) and a **TEXT** password (up to 32 characters) the lock can now be a **SWIPE** pattern, as on Android:

![The SWIPE lock screen in the Military theme, with a Z-shaped pattern being drawn](docs/screenshots/pattern-lock-military.png)

- The pattern goes over 3×3 dots and uses at least 4 of them; a dot passed over on the way to the next is joined too. _Set pattern_ opens a page where the pattern is drawn twice.
- On the T-Deck keyboard the pattern can also be typed with `w e r / s d f / z x c` (the same 3×3 grid) or 1–9, with Backspace to remove a dot and Enter to unlock.
- The lock type is chosen on a triangle under _Settings → Lock_: a knob slides to the corner you tap (SWIPE at the top, PIN bottom left, TEXT bottom right), or Enter and the arrow keys move it.

There are three locks, each switched on separately: the **Screen Lock** (after every boot and every time the screen wakes up), the **Settings Lock** and the **Messages Lock**. A wrong entry is cleared with a "wrong pattern" (or PIN / password) message, the lock screen stays until it's unlocked, and settings or messages that were unlocked are locked again when the screen goes off. The lock is stored in `/prefs/uilock.dat`.

## GPS logger

The **GPS logger** app (a map pin over a dotted trail) records tracks and saves single positions, and shows both on the map. It has three tabs:

- **Logger** (left): whether it's logging and for how long, the number of points and the distance, and how long ago the last GPS fix came. **GPS every** sets the interval with `-` and `+`: 1, 2, 5, 10, 15 or 30 s, or 1, 2 or 5 min, each with its own color. While logging, this is also the GPS update interval of the device, so a fresh position comes in at that pace; it can be changed during a track, and afterwards the device goes back to its configured interval (the saved settings aren't touched). **Stop** asks to **Save**, **Discard** (after a "Sure?") or **Continue**; logging pauses while it asks. The tile on the home tab shows `rec 12:34` while logging.
- **Tracks** (middle): the saved tracks, newest first, named after their start time, with the number of points, duration and distance, and a switch to show each one on the map. A tap shows its details (also the intervals it was logged with), with **On map** (opens the map zoomed to the whole track), **Delete** and **Back**. At the top, **Show** chooses how tracks are drawn: **Points**, **Arrows** (points with an arrow to the next one) or **Line** (a thin line through all points), and **Interval colors** colors each point and stretch by the interval it was logged with, with the color key at the bottom left of the map. Without it, tracks are pink.
- **Points** (right): **Save position** saves where you are as "Point N" with the date and time; **Map** shows the saved points on the map as blue squares with their name. A tap shows the point with its name in a field to rename it (up to 32 characters), its coordinates, altitude and time, and **On map**, **Delete** and **Back**.

**The GPS has to be on.** The T-Deck firmware treats the GPS as not present by default (the plain T-Deck has none), so on a **T-Deck Plus** it has to be turned on once. While it's off, the Logger tab says so and its button becomes **Turn on GPS (restarts)**, which does the same as a long press on the location line of the Info tab: the GPS is switched on and the device restarts.

The track being logged is drawn on the map live. Everything is kept on the SD card in `GPS LOGGER`: the track being logged in `current.csv`, so it survives a restart (the app then offers to save, discard or continue it), saved tracks in `GPS LOGGER/tracks`, and the points in `points.csv`. They are plain CSV files (`time,lat,lon,alt,interval` with lat/lon in 1e-7 degrees) that can be opened on a computer.

## Timer, alarms and stopwatch

| | | |
| --- | --- | --- |
| ![The timer counting down from 5 minutes](docs/screenshots/app-timer-military.png) | ![Three alarms: weekdays, weekends and a switched-off one-time alarm](docs/screenshots/app-alarm-military.png) | ![The stopwatch running with three laps](docs/screenshots/app-stopwatch-military.png) |
| **Timer** | **Alarm** | **Stopwatch** |

### Timer

The **Timer** app opens a countdown timer with two knobs that spin like the reels of a slot machine, minutes and seconds. The seconds knob carries over into the minutes: turned forward past 59 the minutes go one up, turned back past 0 one down. Start, Pause / Resume and Reset are below the knobs; while it runs the knobs roll down with the time left and the app's tile shows it. At 0 the timer page shows "Time's up!" and the message ringtone plays. On the T-Deck keyboard, Up / Down turn the selected knob, Left / Right pick a knob and Esc closes.

### Alarms

The **Alarm** app holds up to 3 alarms, like the iPhone's. Its tile shows the next one that's on (`07:30`, with its day when it's more than a day away).

- Each alarm is a row with its time and repeat days and an on/off switch. A tap on the row edits it; `+` adds one (grayed out at 3).
- The edit page has knobs for the hour and minute and a toggle for each day, **Mo** to **Su**. With no day on the alarm rings **once** and then switches itself off; otherwise it rings every week on those days (shown as e.g. "Weekdays", "Weekends", "Every day" or "Mo We Fr"). **Delete** asks "Sure?" first, **Save** saves the alarm and switches it on.
- When it rings, the screen turns on and shows the time with a large **Stop** button over everything, also over the lock screen. The message ringtone repeats every 10 seconds until Stop (Enter or Esc on the keyboard) or for at most 5 minutes.
- Alarms need the clock: without a time from the phone, the mesh or _Date & Time_, the page says so.

### Stopwatch

The **Stopwatch** app shows the time in big digits (minutes, seconds and hundredths; from an hour on hours, minutes, seconds and tenths) with **Start / Stop** and **Lap / Reset** below it, as on a phone: while it runs the second button takes a lap, once stopped it resets. The laps are listed under the time, newest first, each with its own time and the total, up to 99. It keeps running when the page is closed, and its tile shows the time (with "(stopped)" when stopped). Esc closes.

## Also included

- **Christian theme**: a cross with rounded ends instead of the Meshtastic logos (_Settings → Logo_ switches back), a boot screen reading **WSHTF** with _"trust in the lord and saviour son of God Jezus Christ"_.
- **Themes**: a **Military** theme (the default), a color editor for a **Custom** theme, and up to 10 saved themes.
- **Calculator**, **Currency** converter (exact multipliers kept as fractions), **Units** converter, and the **Crypto** folder's tools: modular exponentiation and inverse, ECDH and DH groups with their generators, RSA and Shamir's secret sharing.
- **Date and time** set on the device (_Settings → Date & Time_, or a long press on the clock), with a time zone list, and **Clock in UI** for a 24-hour clock in every top bar.
- **Fixed position** set with a pin on the map, and turned off from the map.
- **Keyboard**: W / S (or K / J) move the focus, A / D move a slider, and the T-Deck letters type the digits printed on them wherever a number is asked.
- **Screen timeout** as a switch with minute and second knobs.

## Building

Build with [PlatformIO](https://platformio.org/) Core 6.2.0 or newer:

```sh
pio run -e t-deck-tft
```

The T-Deck build uses the pioarduino ESP32 platform, which first rebuilds the ESP-IDF libraries (the first build takes a while) and then runs PlatformIO again from its own environment in `~/.platformio/penv`. If that second step fails with "IncompatiblePlatform … depends on PlatformIO Core >=6.2.0", install a plain release there: `~/.platformio/penv/bin/python -m pip install 'platformio==6.2.0'`.

The UI changes are kept as patches against the downloaded libraries:

- `patches/meshtastic-device-ui/*.patch`: the MUI changes listed above
- `patches/lvgl/*.patch`: the LVGL fixes

`bin/apply-lib-patches.py` applies them automatically before each build (and reverts and re-applies them when they change), so no manual steps are needed.

The UI can also be run on a Linux desktop in an X11 window with the `native-tft` build. On Fedora it needs, besides the packages upstream lists, `jsoncpp-devel` and `libcurl-devel`.

## Installing on a T-Deck

- **With an SD card launcher** (such as [Bmorcelli's Launcher](https://github.com/bmorcelli/Launcher)): copy `.pio/build/t-deck-tft/firmware-t-deck-tft-<version>.bin` to the SD card and install it from the launcher.
- **Over USB**: `pio run -e t-deck-tft -t upload`, or flash `firmware-t-deck-tft-<version>.factory.bin` at offset `0x0` with esptool for a fresh install.

Loved ones, the GPS logger and the map need the SD card. The card can be FAT32 or exFAT (exFAT for maps over 4 GiB), with an MBR or a GPT partition table; the first FAT or exFAT partition is used.

## License and credits

This project is a modified version of the Meshtastic firmware and, like it, is licensed under the [GNU GPL v3](LICENSE). All credit for Meshtastic itself goes to the [Meshtastic project](https://meshtastic.org) and its contributors; see the [upstream repository](https://github.com/meshtastic/firmware) and the [Meshtastic documentation](https://meshtastic.org/docs/) for everything not specific to this fork.
