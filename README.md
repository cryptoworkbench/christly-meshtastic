# WSHTF – Christly Meshtastic

A fork of the [Meshtastic firmware](https://github.com/meshtastic/firmware) with a Christian theme, reworked screen and settings locks, extended theme handling, a "Loved ones" photo viewer, a calculator, a currency converter, a unit converter, a timer, a stopwatch, alarms, a GPS logger, cryptography tools (modular exponentiation and inverse, ECDH, DH, RSA and Shamir's secret sharing), setting the date and time on the device, games (chess, tic-tac-toe, minesweeper, snake, connect 4, sudoku and a T-Rex runner), the phone app beside the on-device UI over Bluetooth, and a fixed position and satellite maps on the map. It is built for the **LilyGo T-Deck** with the Meshtastic UI (MUI, the `t-deck-tft` build).

## Upstream base

This fork is based on:

| Component                                                             | Version                                                                                                                                                      |
| --------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [meshtastic/firmware](https://github.com/meshtastic/firmware)         | **v2.8.3 alpha** (`v2.8.3.65961e2`), commit [`65961e2`](https://github.com/meshtastic/firmware/commit/65961e2) (2026-11-29)                                |
| [meshtastic/device-ui](https://github.com/meshtastic/device-ui) (MUI) | commit [`fb3c069`](https://github.com/meshtastic/device-ui/commit/fb3c069926505c1d59a9ab7b547edfda9f82e70e) (2026-11-19), as pinned by that firmware version |

Until 30 November 2026 the fork was based on v2.7.26 (beta, upstream's 2.7 branch). The move to 2.8.3 brings upstream's 2.8 changes, among them packet signing (XEdDSA) with a choice of signing policy, AES-CCM encrypted channels, and a reworked MUI with new keyboard and focus handling and a new SD card storage layer. All the features below were carried over. Note that 2.8.3 is an **alpha** release.

Coming from a 2.7 build:

- The first boot on 2.8 migrates the saved settings; going back to a 2.7 build may not keep them.
- 2.8 turns off position sharing on public channels and channels with the default key. Turn it back on per channel in the app if other nodes should see your position.

The mesh networking, radio and protocol code is unchanged from upstream, so the device works in a normal Meshtastic mesh and with the regular Meshtastic apps. All changes are in the on-device user interface (and two fixes in the LVGL graphics library it uses), apart from the small firmware hooks it needs: the timer and alarm sound, setting the clock, reading the GPS position and setting the GPS update interval for the GPS logger, keeping MUI working beside a phone connected over Bluetooth, taking the phone's time and location only when the user agrees, and reading GPT partitioned SD cards.

## What's different from Meshtastic

### Christian theme

- The Meshtastic logos on the boot screen, in the top bar and on the slider knobs are replaced by a cross with rounded ends.
- The boot screen reads **WSHTF** with the line _"trust in the lord and saviour son of God Jezus Christ"_.
- The home tab is titled **WSHTF**.
- _Settings → Logo_ (below _Clock in UI_) switches the boot screen, top bar and slider knob logos between the **Christian cross** (the default) and the original **Meshtastic** logos; the choice is stored in `/prefs/uilogos.dat`. A boot image of your own on the file system still wins on the boot screen.
- The vertical control row (Home, Nodes, Group Channels, Messages, Map, Settings) is on the right side of the screen instead of the left. _Settings → Control Row_ switches it between right and left on the fly; the choice is stored in `/prefs/uilayout.dat`.

### Lock handling

The upstream screen and settings locks didn't work on the T-Deck: the PIN screen dimmed away right after waking up, and typed digits went into the hidden screen behind it. In this fork:

- **Three locks**, each switched on separately under _Settings → Lock_:
  - **Screen Lock**: asks for the password after every boot and every time the screen wakes up.
  - **Settings Lock**: asks for it when opening the settings.
  - **Messages Lock**: asks for it every time Messages is opened from another tab (the Messages button, the envelope on the home tab, or a chat or DM from the node list).
- **Three lock types**, chosen on a triangle as wide as the lock settings (which scroll for it), like the auto-rotate control of Finite Groups in number-theory-browser-tools: a knob slides to the corner you tap (SWIPE at the top, PIN bottom left, TEXT bottom right), or Enter and the arrow keys move it:
  - **PIN**: 1–16 digits, leading zeros allowed. The PIN field opens a digits-only keypad, and the lock screen has a keypad with Del and OK. On the T-Deck keyboard the letters with a digit printed on them type that digit.
  - **TEXT**: a password of up to 32 letters, digits, symbols and spaces. The lock screen has a password field that takes the T-Deck keyboard input directly (Enter unlocks, Esc cancels), plus a button for an on-screen keyboard.
  - **SWIPE**: an Android-style pattern over 3×3 dots, at least 4 of them; a dot passed over on the way to the next is joined too. _Set pattern_ opens a page where the pattern is drawn twice. The lock screen shows the dots; on the T-Deck keyboard the pattern can also be typed with `w e r / s d f / z x c` (the same 3×3 grid) or 1–9, with Backspace to remove a dot and Enter to unlock.

  ![The SWIPE lock screen in the Military theme, with a Z-shaped pattern being drawn](docs/screenshots/pattern-lock-military.png)

- A new PIN or password is entered twice ("Repeat PIN"), and isn't saved when the two don't match.
- A wrong entry is cleared with a "wrong PIN" / "wrong password" / "wrong pattern" message instead of blocking further input.
- The PIN screen stays on until the password is entered (or the normal screen timeout), and a resync with the phone app can't skip it.
- The settings and messages locks can be cancelled (✕); the screen lock can only be unlocked with the password.
- Settings or messages that were unlocked are locked again when the screen goes off.

The **Screen Timeout** row in the settings (after which the screen goes off and the screen lock comes back) is an on/off switch. While it's on, the row below it shows the time; it opens two knobs, minutes and seconds, that spin like in the timer (5 s to 59:59). Switched off and on again, it comes back with the last time.

The password, its type and the messages lock are stored in `/prefs/uilock.dat` on the device. A 6-digit PIN set with upstream firmware keeps working until a new one is saved.

### Theme handling

- **Military** is a new built-in theme and the default for new devices. The theme list is: Military, Dark, Light, your saved themes, Custom.
- **Custom** opens a color editor for the four main areas of the screen: top bar, background, buttons and icon background. Each color can be set with R/G/B sliders or a hex code, with a live preview.
- **Save as** stores the edited colors as a named theme (up to 10; saving under an existing name overwrites it). Saved themes appear in the theme list.
- Theme data is stored in `/prefs/uithemes.dat` and `/prefs/uicolors.dat` on the device.

### Apps on the home tab

The home tab has two tabs at the top: **Apps**, shown first, and **Info**, with the standard home tab entries (node, battery, Bluetooth, location, clock and so on). The Apps tab holds the additions, iPhone style: tiles in a grid of 3 columns with the icon on a rounded tile in the color of the control row buttons (so they follow the theme) and the name in small underneath: **Loved ones**, **Calculator**, **Currency**, **Units**, **Timer**, **Stopwatch**, **Alarm** and **GPS logger**, always in this order. A running timer or stopwatch and the next alarm show their time on a second line under the name, and the GPS logger shows how long it has been logging. On the T-Deck keyboard the tiles can be selected like the other entries; closing an app selects its tile again. The games are in a **Games** folder among the tiles (see [Games](#games)), and the cryptography tools in a **Crypto** folder: **Mod exp**, **Mod inverse**, **ECDH**, **DH**, **RSA** and **Shamir**. Closing an app opened from a folder goes back to the folder; Esc closes the folder.

### Loved ones

The **Loved ones** app (a heart) opens a photo viewer for the pictures in the `LOVED ONES` folder on the SD card.

**Why it's there:** this app is for keeping up the morale of someone who is lost, for instance in the woods. Being lost is frightening and exhausting, and the will to keep going is often what decides whether a person makes it back. When the strength or the hope runs out, the faces of wife, husband, children, parents and friends are a reminder of who is waiting at home, and a reason to get up and keep walking until you're back with them. Put the photos of the people who matter most to you on the card before you head out.

- Supports JPEG and PNG photos, fitted to the screen, with large previous / next / close buttons for the touchscreen.
- Full-size phone photos work: JPEGs are streamed from the card and scaled down while decoding, so they fit in memory. PNGs are limited to 1 megapixel.

Making this reliable also fixed two crashes in the LVGL graphics library (JPEG scaling in tjpgd, and a heap overflow when decoding 16-bit PNGs).

### Calculator

The **Calculator** app opens a calculator with a display and a 5×4 grid of buttons as large as the Loved ones buttons: digits, `.`, `+/-`, `+ - * /`, `=`, `C` (clear), `Del` and `X` (close). Operations are applied in the order they are entered, like a pocket calculator; dividing by zero shows "Error". On the T-Deck keyboard, digits and `+ - * / .` can be typed directly, Enter gives the result, Backspace deletes, `C` clears and Esc closes.

### Currency conversion

The **Currency** app opens a list of conversion entries (3 empty ones by default, up to 10), with `+` to add one and `X` to close. Each entry converts one way and holds an input currency, an output currency and a multiplier, shown as `EUR > USD  x 1.08`. The multiplier is kept as a fraction in lowest terms (1.08 as 27/25) and can be typed as one too; it's shown as a decimal when that's short, otherwise as the fraction.

- **Edit** next to an entry (or tapping an empty one, or `+`) opens the edit page with the three fields, **Delete** (press twice: it asks "Sure?"), **Cancel** and **Save**.
- Tapping an entry that is set up opens the convert page: type the amount and the result appears below it (`= 270.00 USD`); `<` goes back to the list. The swap button turns the entry round, exactly: `EUR > USD x 27/25` becomes `USD > EUR x 25/27`.

The on-screen keyboard only appears when a field is tapped, below the fields. On the T-Deck keyboard just type into the field with the cursor; Enter moves From → To → Multiplier and then saves. In the Multiplier and Amount fields the keys with a digit printed on them type that digit, with or without Shift or Alt: `w e r s d f z x c` = 1–9, `m` = `.` and space = 0. Shift + microphone (the key with the 0 printed on it) types 0 everywhere; on its own or with Alt the microphone key sends nothing. The entries are saved on the device.

### Unit conversion

The **Units** app converts both ways between miles and kilometres, °F and °C, centimetres and inches, kcal and kJ, and kJ and kWh: pick the pair at the top (two rows of buttons), then type in either field and the other one shows the converted value (up to 3 decimals). The swap button below the fields exchanges the two units, so either one can be on the left; each pair keeps its order (its name at the top follows it, e.g. `km-mi`), and the last pair is reopened, also after a reboot (`/prefs/uiunits.dat`). A tap on a field opens an on-screen number keyboard; on the T-Deck keyboard the same number keys work as in the currency converter, `-` gives negative temperatures, Enter switches fields and Esc closes.

### Modular exponentiation

The **Mod exp** app (a yellow xⁿ over a blue ≡, the congruence sign of Finite Groups) computes `b ^ e % m` while you type, with the left-to-right square-and-multiply algorithm. Base and exponent take up to 10 digits; the modulus can be up to 4294967295 (32 bits, so every product fits in 64 bits). A tap on a field opens an on-screen number keyboard; on the T-Deck keyboard the same number keys work as in the currency converter, Enter goes to the next field and Esc closes.

### Mod inverse

The **Mod inverse** app computes `a ^ -1 mod m` with the extended Euclidean algorithm, laid out and typed in like Mod exp. When a and m aren't coprime there is no inverse, and it shows their gcd instead.

### ECDH

The **ECDH** app lists the points of the elliptic curve `y² = x³ + ax + b mod p` for a, b and a prime p (5 to 9973), ordered by x and then y, with how many there are; singular curves and non-primes are refused. The points that generate the whole group are red, and the status line says how many there are, or "not cyclic". Select a point P to see its order (and "generator") and k·P for a k of your choice. Typing digits on the list searches it: `x` or `x y` (Space between them) jumps to that point, and the search turns red when there is none. On the T-Deck keyboard a, b, p and k jump to their field.

### DH

The **DH** app is laid out like ECDH, for the group of units mod n (n from 3 to 9999): its elements with their order, and the generators in red with how many there are, or "not cyclic" (when n isn't 2, 4, qᵉ or 2qᵉ). The selected element g shows its order and gᵏ. Typing digits on the list searches it, and n and k jump to their field.

### RSA

**RSA** (in the Crypto folder) lists the key pairs (e, d) for two primes p and q, and encrypts and decrypts a number m with the chosen pair. p and q aren't typed in: a tap on either (or Enter, or a digit, on the T-Deck keyboard) opens two reels of the primes up to 65535, as on a slot machine, seen from the side, with n = pq and φ(n) under them. A reel turns by dragging (it runs on and settles on a prime), a prime a step with the trackball, or to the first prime from a number typed (W E R S D F Z X C and Space are 1–9 and 0; a pause starts a new number); Left and Right go between the reels. OK or Enter takes the two primes, Cancel or Esc keeps p and q.

e isn't typed either: choose from a list of up to 32 pairs (e, d) by touch or trackball, 65537 first when it fits, then the smallest e coprime to φ(n). **Random** chooses the 65537 pair. m is encrypted and decrypted with the chosen pair.

### Shamir's secret sharing

The **Shamir** app in the Crypto folder splits a secret into shares, so that it can be kept by several people or in several places: any chosen number of the shares give the secret back, and fewer tell nothing about it. It first asks what to do:

- **Split secret**: choose how many shares to make (2–9) and how many are needed to get the secret back (2 up to that number), enter the secret (up to 32 characters) and press Split. The shares are listed to write down, each like `3-1-632f 5dc4 2795 …`: the number of shares needed, the share's number and the share itself in hex. Done (or Esc) forgets the secret and the shares.
- **Assemble secret**: choose how many shares you have, type them in (Enter goes to the next one) and press Assemble to get the secret back. The app says when there are fewer shares than needed, when a share is typed in twice or is from another split, and, through a check that is split along with the secret, when a share is mistyped.

Both pages remind you that on the T-Deck keyboard the digits and symbols printed above the keys are typed by holding `sym`.

It is the standard scheme over GF(256): each byte of the secret is the constant term of a random polynomial of degree one less than the number of shares needed, and share *i* holds the polynomials' values at *i*. The random numbers come from the ESP32's hardware random number generator, which is truly random while Bluetooth or Wi-Fi is on (with both off it is weaker). The secret and the shares are only kept on the screen, never stored, and are cleared when the app is closed.

### Timer

The **Timer** app opens a countdown timer with two knobs that spin like the reels of a slot machine, minutes and seconds. The seconds knob carries over into the minutes: turned forward past 59 the minutes go one up, turned back past 0 one down. Start, Pause / Resume and Reset are below the knobs; while it runs the knobs roll down with the time left and the home tab entry shows it. At 0 the timer page shows "Time's up!" and the message ringtone plays. On the T-Deck keyboard, Up / Down turn the selected knob, Left / Right pick a knob and Esc closes.

### Stopwatch

The **Stopwatch** app shows the time in big digits (minutes, seconds and hundredths; from an hour on hours, minutes, seconds and tenths) with **Start / Stop** and **Lap / Reset** below it, as on a phone: while it runs the second button takes a lap, once stopped it resets. The laps are listed under the time, newest first, each with its own time and the total, up to 99. It keeps running when the page is closed, and the home tab entry shows the time (with "(stopped)" when stopped). Esc closes.

### Alarms

The **Alarm** app holds up to 3 alarms, like the iPhone's. Its tile shows the next one that's on (`07:30`, with its day when it's more than a day away).

- Each alarm is a row with its time and repeat days and an on/off switch. A tap on the row edits it; `+` adds one (grayed out at 3).
- The edit page has knobs for the hour and minute and a toggle for each day, **Mo** to **Su**. With no day on the alarm rings **once** and then switches itself off; otherwise it rings every week on those days (shown as e.g. "Weekdays", "Weekends", "Every day" or "Mo We Fr"). **Delete** asks "Sure?" first, **Save** saves the alarm and switches it on.
- When it rings, the screen turns on and shows the time with a large **Stop** button over everything, also over the lock screen. The message ringtone repeats every 10 seconds until Stop (Enter or Esc on the keyboard) or for at most 5 minutes.
- Alarms need the clock: without a time from the phone, the mesh or _Date & Time_, the page says so. They're stored in `/prefs/uialarms.dat`.

On the T-Deck keyboard, the arrows move along the page, Up and Down turn the focused knob, Enter on a knob saves and Esc goes back.

### GPS logger

The **GPS logger** app (a map pin over a dotted trail) records tracks and saves single positions, and shows both on the map. It has three tabs:

- **Logger** (left): whether it's logging and for how long, the number of points and the distance, and how long ago the last GPS fix came. **GPS every** sets the interval with `-` and `+`: 1, 2, 5, 10, 15 or 30 s, or 1, 2 or 5 min, each with its own color. While logging, this is also the GPS update interval of the device, so a fresh position comes in at that pace; it can be changed during a track, and afterwards the device goes back to its configured interval (the saved settings aren't touched). **Stop** asks to **Save**, **Discard** (after a "Sure?") or **Continue**; logging pauses while it asks. The tile on the home tab shows `rec 12:34` while logging.
- **Tracks** (middle): the saved tracks, newest first, named after their start time, with the number of points, duration and distance, and a switch to show each one on the map. A tap shows its details (also the intervals it was logged with), with **On map** (opens the map zoomed to the whole track), **Delete** and **Back**. At the top, **Show** chooses how tracks are drawn: **Points**, **Arrows** (points with an arrow to the next one) or **Line** (a thin line through all points), and **Interval colors** colors each point and stretch by the interval it was logged with, with the color key at the bottom left of the map. Without it, tracks are pink.
- **Points** (right): **Save position** saves where you are as "Point N" with the date and time; **Map** shows the saved points on the map as blue squares with their name. A tap shows the point with its name in a field to rename it (up to 32 characters: type on the T-Deck keyboard, or tap it for the on-screen keyboard; Enter or OK saves, Esc undoes the edit), its coordinates, altitude and time, and **On map**, **Delete** and **Back**.

**The GPS has to be on.** The T-Deck firmware treats the GPS as not present by default (the plain T-Deck has none), so on a **T-Deck Plus** it has to be turned on once. While it's off, the Logger tab says so and its button becomes **Turn on GPS (restarts)**, which does the same as a long press on the location line of the home tab: the GPS is switched on and the device restarts. There is no Position entry in the settings of this UI.

The track being logged is drawn on the map live. Everything is kept on the SD card in `GPS LOGGER`: the track being logged in `current.csv`, so it survives a restart (the app then offers to save, discard or continue it), saved tracks in `GPS LOGGER/tracks`, and the points in `points.csv`. They are plain CSV files (`time,lat,lon,alt,interval` with lat/lon in 1e-7 degrees) that can be opened on a computer. The interval and map settings are stored in `/prefs/uigpslog.dat`.

On the T-Deck keyboard the arrows move along the page and Esc goes back or closes. In the simulator, `WSHTF_FAKE_GPS=lat,lon sim/run.sh` gives it a GPS position that walks around that place.

### Games

The **Games** tile among the apps opens a folder with the games: **Chess**, **Tic-tac-toe**, **Mines**, **Snake**, **Connect 4**, **Sudoku** and **T-Rex**, plus a **2P** version of Chess, Tic-tac-toe and Connect 4 for two players on one device. `X` closes a game and goes back to the folder. Chess, Tic-tac-toe, Connect 4, Mines and Sudoku keep the game in progress, also after a reboot, so it can be picked up again later.

![The Games folder](docs/screenshots/games-folder.png)

**Why they're there:** an emergency doesn't only consist of frightening moments. Very often it's mostly waiting: for the storm to pass, for the water to drop, for help to arrive, for the power to come back, or for daylight, hour after hour and sometimes day after day, without a phone that works, a television or the internet. That can be extremely boring, and long stretches of boredom and worry wear a person down. The games are there so you have something to occupy your mind with, and don't go coo-koo while you wait.

| | |
| --- | --- |
| ![Chess against the device](docs/screenshots/game-chess.png) | ![Tic-tac-toe](docs/screenshots/game-tictactoe.png) |
| **Chess** | **Tic-tac-toe** |
| ![Minesweeper](docs/screenshots/game-mines.png) | ![Snake](docs/screenshots/game-snake.png) |
| **Mines** | **Snake** |
| ![Connect 4 against the device](docs/screenshots/game-connect4.png) | |
| **Connect 4** | |

- **Chess**: against the device at three levels (Easy, Normal, Hard), with all the rules: castling, en passant, promotion, check, mate and the draws. The device thinks in a task of its own, so the screen keeps responding; **Undo** takes back your last move and its answer. **Chess 2P** is the same board for two players.
- **Tic-tac-toe**: against the device (Easy, Normal, Hard: on Hard it always plays the best move, so the best you can do is a draw), or **Tic-tac-toe 2P** for two players.
- **Mines**: Minesweeper on a 10 × 8 field with 10, 14 or 18 mines. The mines are laid after the first cell is opened, never on or next to it. Tap or the arrows / W A S D move the selector, Space or the trackball press opens a cell and F flags it (or switch **Dig** to **Flag**); opening a number with as many flags around it opens its other neighbours. The best time per level is kept.
- **Snake**: a 20 × 16 field at three speeds (Slow, Normal, Fast), with the best score of each kept. The trackball, arrows or W A S D steer, a tap turns towards it, and Space or the trackball press starts and pauses. Closing the game pauses it.
- **Connect 4**: against the device (Easy, Normal, Hard: a search five moves deep), or **Connect 4 2P** for two players. Left / Right or A / D pick a column and Enter, Space or S drops a piece, 1–7 drop in that column, and on the touchscreen a tap picks a column and a second tap drops.
- **Sudoku**: random puzzles with a single solution at three levels (Easy 40 clues, Normal 32, Hard as few as it gets, 25 to 28). The selector moves as in Mines; Space or the trackball press activates a cell, then a number key (or the T-Deck letter it's printed on, no Alt needed) puts the number, Up and Down change it and Esc undoes. Clashing numbers are red, the cells with the selected number are tinted, and a 1–9 pad beside the grid is for touch. The best time per level is kept.
- **T-Rex**: a desert runner. The dinosaur runs by itself, ever faster: jump over the cacti (alone or in groups) and the low birds, duck under the middle ones and run under the high ones. Up, W, K, Space or the trackball press jumps (and starts), Down, S or J ducks (in the air it falls faster), P pauses and Esc closes; on the touchscreen a touch in the lowest third ducks, elsewhere it jumps. The level button above Start switches between Easy, Normal and Hard (the easier levels start slower, speed up less, leave wider gaps and bring the birds later) and starts a new game. The score is the distance, and the best score of each level is kept.

In all games H J K L work like A S W D (see [Keyboard](#keyboard)).

### Date and time

The T-Deck has no battery-backed clock and no GPS by default, so after switching it on it only knows the time once the phone app or another node gives it. **Settings → Date & Time** (below Language), or a long press on the clock on the home tab, opens a page to set it by hand:

- Knobs like the timer's for day, month, year, hour and minute, filled in with the current time (or the build date at 12:00 if the time isn't known yet). The day knob follows the month, so there's no 31 February.
- A time zone list (UTC−10 Hawaii to UTC+12 Auckland, with summer time where it applies) that sets the device's time zone. A zone set from the phone app that isn't in the list stays selectable as "Other: …". Changing it doesn't reboot the device.
- **OK** sets the clock in the chosen zone, **Cancel** leaves it. On the T-Deck keyboard, Up and Down turn the focused knob, Left and Right move along the page, Enter is OK and Esc is Cancel.

A time set by hand always replaces the current one, even if the phone set the time shortly before. A time from another node doesn't override it; the phone app (every 30 minutes) and GPS still correct it. The clock keeps ticking when it's set back to an earlier time. A time before the firmware's build date isn't accepted ("Too early, check the date"). The long press on the clock goes through the Settings button, so the Settings Lock asks for the password first; a short tap still switches between the time and uptime.

**Clock in UI** in the settings shows a 24-hour clock (`--:--` while the time isn't known) at the left of every top bar; the choice is stored in `/prefs/uiclock.dat`.

### Keyboard

Besides the trackball, the T-Deck keyboard moves the focus on every screen:

- **W** and **S** (or **K** and **J**, as in Vim) go to the previous and next item. In a widget being edited they send left and right, as the trackball does.
- **A** and **D** move a focused slider left and right.
- In the games **H J K L** work like **A S W D**.

Text fields, the games, the PIN pad, the swipe lock, the map pin and the ECDH and DH lists keep the letters for themselves.

### The phone app over Bluetooth

Upstream, a phone connecting over Bluetooth puts the on-device UI into programming mode, so it can't be used while the app is connected. Here both run at the same time: the phone sees every message and the screen keeps working. Text messages sent from the phone app also show in the device's chats.

- A long press on the **Bluetooth** line of the Info tab turns Bluetooth on or off (the device restarts, and Wi-Fi goes off with it).
- Pairing uses a fixed PIN shown on that line, as the UI can't show a random one. While a phone is connected it reads "Connected, PIN 123456".

The phone's time and location aren't taken over by themselves; the device asks first:

- **Time**: when the phone sends its time while the clock isn't set at all, a pop-up asks to set it from the phone. A row below _Date & Time_ in the settings updates the clock (and the phone's time zone) on demand, or says "Time is in sync with the phone." when they differ by at most 30 seconds.
- **Location**: whenever the phone reports a location more than 50 m from the device's, a pop-up asks to take it as the device's location (or, with fixed position on, to make it the fixed position). A location answered with No isn't asked about again while the phone stays there. A row below the time sync row in the settings takes the phone's location on demand.

The pop-ups don't appear over the lock screen. In the simulator, `WSHTF_NO_CLOCK=1 sim/run.sh` starts without a clock to try the time sync.

### Map

- **Fixed position**: the pin button at the top left of the map puts a pin in its middle. Move the map under it (a tap centers the map on that spot; the arrow keys or W A S D move it, I and O zoom) and **Set** turns fixed position on at the pin and makes it the map's home; **Cancel** or Esc leaves everything as it was. With the position fixed the bar also has **Off**, which turns it off again, so the phone app isn't needed for it.
- **Satellite maps**: besides PNG tiles the map reads PMTiles archives with JPEG tiles, so satellite imagery (such as EOX Sentinel-2 cloudless) fits in about a third of the space. Put the archive on the SD card as `/maps/<style>/<style>.pmtiles`.

## Building

Build with [PlatformIO](https://platformio.org/) Core 6.2.0 or newer:

```sh
pio run -e t-deck-tft
```

Since 2.8 the T-Deck build uses the pioarduino ESP32 platform, which first rebuilds the ESP-IDF libraries (the first build takes a while) and then runs PlatformIO again from its own environment in `~/.platformio/penv`. If that second step fails with "IncompatiblePlatform … depends on PlatformIO Core >=6.2.0", install a plain release there: `~/.platformio/penv/bin/python -m pip install 'platformio==6.2.0'`.

The UI changes are kept as patches against the downloaded libraries:

- `patches/meshtastic-device-ui/*.patch`: the MUI changes listed above
- `patches/lvgl/*.patch`: the LVGL fixes

`bin/apply-lib-patches.py` applies them automatically before each build (and reverts and re-applies them when they change), so no manual steps are needed.

The UI can also be run on a Linux desktop in an X11 window with the `native-tft` build. On Fedora it needs, besides the packages upstream lists, `jsoncpp-devel` and `libcurl-devel`.

## Installing on a T-Deck

- **With an SD card launcher** (such as [Bmorcelli's Launcher](https://github.com/bmorcelli/Launcher)): copy `.pio/build/t-deck-tft/firmware-t-deck-tft-<version>.bin` to the SD card and install it from the launcher.
- **Over USB**: `pio run -e t-deck-tft -t upload`, or flash `firmware-t-deck-tft-<version>.factory.bin` at offset `0x0` with esptool for a fresh install.

To use Loved ones, put your photos in a folder named `LOVED ONES` in the root of the SD card. The GPS logger needs the SD card too. The card can be FAT32 or exFAT, with an MBR or a GPT partition table; the first FAT or exFAT data partition is used, so the card can hold other partitions as well.

## License and credits

This project is a modified version of the Meshtastic firmware and, like it, is licensed under the [GNU GPL v3](LICENSE). All credit for Meshtastic itself goes to the [Meshtastic project](https://meshtastic.org) and its contributors; see the [upstream repository](https://github.com/meshtastic/firmware) and the [Meshtastic documentation](https://meshtastic.org/docs/) for everything not specific to this fork.
