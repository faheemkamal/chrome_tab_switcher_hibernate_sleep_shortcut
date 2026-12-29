# Tab & Power Shortcuts

A tiny Windows 10/11 tray app: one small `.exe`, nothing to install, no runtime needed.

| Press | To |
|---|---|
| **Ctrl + Alt + →** | switch to the next Chrome tab |
| **Ctrl + Alt + ←** | switch to the previous Chrome tab |
| **Ctrl + Alt + H** | hibernate |
| **Ctrl + Alt + S** | sleep |
| **Ctrl + Fn + →** | next sheet in Excel (Ctrl + End) |
| **Ctrl + Fn + ←** | previous sheet in Excel (Ctrl + Home) |

And while a Bluetooth headset is connected, a **battery ring** around the tray icon shows how full it is.

It was made for a Lenovo IdeaPad Slim 3i (14IRH10) on Windows 11, where AutoHotkey's
hibernate and sleep didn't work properly, but it works on any Windows 10/11 PC.
[Why AutoHotkey had trouble](#why-autohotkey-had-trouble-with-hibernate-and-sleep) is explained below.

## Install

1. Download the latest **[TabPowerShortcuts.exe](../../releases/latest/download/TabPowerShortcuts.exe)**.
   Every version, with what changed in it, is on the [Releases](../../releases) page.
2. Move it to a folder where it can stay, for example `C:\Users\<you>\Apps\`.
3. Double-click it. The app is not code-signed, so Windows SmartScreen may say
   *"Windows protected your PC"*. Click **More info → Run anyway**.
4. A welcome message lists the shortcuts and asks whether to start the app automatically
   when you sign in. You can change that later in the tray menu.
5. If you still have an AutoHotkey script with these shortcuts, exit it, so the two programs
   don't both react to the same keys.

The app lives in the notification area of the taskbar (click **^** next to the clock if you
don't see the icon). Click or right-click the icon for the menu.

## The first time you hibernate

Many Windows 11 laptops ship with hibernation **turned off**, or set to **"reduced"** (then
Windows only uses it for Fast Startup). In both cases nothing can make the PC hibernate,
which is probably what you ran into with AutoHotkey.

The app checks this. When you press **Ctrl + Alt + H** and hibernation isn't ready, it tells
you why and offers to fix it: click **Yes** and approve the administrator prompt. You can also
do it yourself in **Terminal (Admin)**:

```bat
powercfg /hibernate on
powercfg /hibernate /type full
```

`powercfg /a` shows which sleep states your PC supports. The tray menu's
**Power diagnostics…** shows the same information and what each shortcut will do.

When you turn the PC back on after hibernating you'll see the Lenovo logo, as at a normal
start. That's expected: hibernate powers the PC off completely, then Windows restores your
open apps and tabs.

## Why AutoHotkey had trouble with hibernate and sleep

The usual AutoHotkey line, `DllCall("PowrProf\SetSuspendState", ...)`, has three problems on
recent laptops:

1. **No classic sleep on Modern Standby laptops.** Most laptops from the last few years (very
   likely including the IdeaPad Slim 3i 14IRH10) use *Modern Standby* (S0 low power idle)
   instead of classic S3 sleep. On those, `SetSuspendState` with "sleep" **hibernates the PC
   instead**, or does nothing if hibernation is off. This app sleeps the same way
   *Start → Power → Sleep* does on such PCs, by asking the power manager to turn the screen
   off. [Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu) does the same.
2. **Hibernation turned off or "reduced".** Then `SetSuspendState` with "hibernate" fails
   silently. This app detects that and offers to fix it (see above).
3. **Keys still held down.** A hotkey script calls the API while Ctrl+Alt are still pressed.
   On Modern Standby the key releases can wake the PC straight back up, and after hibernation
   Windows can think Ctrl/Alt are stuck. This app waits until you've let go of the keys (plus
   half a second) before it sleeps or hibernates.

If `powercfg /a` lists **"Standby (S0 Low Power Idle)"**, your PC uses Modern Standby.

## Bluetooth devices battery notification

While a Bluetooth headset (for example a CMF / Nothing neckband) is connected, a ring appears
around the app's tray icon. It empties clockwise from the top as the battery drains:

- **green**: above 50 %
- **amber**: 21 % to 50 %
- **red**: 20 % or less

The centre of the icon turns grey while the shortcuts are paused, and the ring adapts to a light
or dark taskbar. Hover over the icon to see the device's name and exact level; it's also at the
top of the tray menu. When the headset disconnects, the normal icon comes back. Prefer the
number itself in the icon? Set `Style=number` in the settings.

The number is the one Windows shows under the device in **Settings → Bluetooth & devices**:
the app reads the same value. So if Windows shows a percentage for your headset there, the app
can show it too. If Windows shows none, the headset doesn't send its battery level to Windows,
and no app can read it (some headsets only report it to their phone app).

It updates about every 30 seconds, and within a few seconds of the headset connecting or
disconnecting.

**Which device it shows.** By default only headphones and headsets count: the first connected
one that reports its battery. A mouse, keyboard, watch or phone is never picked on its own.
To choose, use **Bluetooth devices battery notification** in the tray menu:

- **Show the battery of**: *Automatic*, or one particular device (which can be any kind of
  device, even a mouse). Picking a device means only that device is ever shown.
- **Never show**: tick a device to keep it out of the icon for good.

These choices are saved as `Include=` and `Exclude=` in the settings (see below), which you can
also edit by hand. **Power diagnostics…** lists every Bluetooth device Windows knows: whether it
counts as a headset, whether it's connected, its battery level and whether it's excluded.

## How tab switching behaves

- It only acts while **Chrome** is the active window. It sends Chrome its own tab shortcuts
  (Ctrl+Tab / Ctrl+Shift+Tab).
- In every other program, Ctrl+Alt+← / → do whatever they normally do there.
- Keep holding Ctrl+Alt and tap the arrow repeatedly, or hold it down, to move several tabs.
- Want Edge, Brave or Firefox too? Add them to `Browsers=` in the settings (see below).

## Switching sheets in Excel

While **Excel** is the active window, Ctrl+End and Ctrl+Home type Excel's own sheet shortcuts,
Ctrl+PageDown and Ctrl+PageUp. On laptops whose ← / → keys double as Home / End, that means
**Ctrl+Fn+→** and **Ctrl+Fn+←**. (Windows never sees the Fn key itself, only the Home or End it
produces.)

- They replace Excel's own Ctrl+Home (go to cell A1) and Ctrl+End (go to the last cell).
  Ctrl+Shift+Home / End still select as usual, and other programs are not affected.
- Doesn't your Fn+← / → give Home / End? Set other shortcuts under `[Excel]` in the settings, for
  example `NextSheet=Ctrl+Alt+Down` and `PreviousSheet=Ctrl+Alt+Up`. Pick keys that no Excel
  add-in of yours uses already.

## Tray menu

- **Sleep now** / **Hibernate now**
- **Pause shortcuts**: turns all shortcuts off until you untick it (the icon turns grey)
- **Start with Windows**
- **Bluetooth devices battery notification**: turn the battery icon on or off, pick which device it
  shows, or hide devices (see [Bluetooth devices battery notification](#bluetooth-devices-battery-notification))
- **Turn on hibernation…** (only shown when hibernation isn't ready)
- **Power diagnostics…**: what Windows reports, what the shortcuts will do, your Bluetooth
  devices with their battery levels, and `powercfg /a`
- **Edit settings…** / **Reload settings**
- **Exit**

## Settings

The settings file is `%APPDATA%\TabPowerShortcuts\settings.ini`. Open it with
**Edit settings…**; after saving, choose **Reload settings**.

```ini
[Shortcuts]
NextTab=Ctrl+Alt+Right
PreviousTab=Ctrl+Alt+Left
Hibernate=Ctrl+Alt+H
Sleep=Ctrl+Alt+S
; leave one empty to turn it off, e.g.  Sleep=

[Tabs]
; programs where the tab shortcuts work (comma-separated); * = every program
Browsers=chrome.exe

[Power]
; auto (recommended) | standby | suspend | displayoff
SleepMethod=auto
; milliseconds to wait after you let go of the keys
Delay=500

[Battery]
; show a connected Bluetooth headset's battery in the tray icon: 1 = on, 0 = off
ShowInIcon=1
; only these devices (part of the name, comma-separate several; the first listed
; that is connected wins); empty = automatic: headphones and headsets
Include=
; never these devices, e.g.  Exclude=Mouse, Watch
Exclude=
; ring (the app's icon inside a battery ring) or number (the percentage)
Style=ring

[Excel]
; switch worksheets (sends Ctrl+PageDown / Ctrl+PageUp)
NextSheet=Ctrl+End
PreviousSheet=Ctrl+Home
; programs where they work (comma-separated)
Programs=excel.exe
```

Shortcuts can use `Ctrl`, `Alt`, `Shift` and `Win` with keys such as `A`–`Z`, `0`–`9`,
`F1`–`F24`, `Left`, `Right`, `Up`, `Down`, `PageUp`, `PageDown`, `Home`, `End`, `Delete`,
`Space`, `Numpad0`–`Numpad9`.

*Portable use:* put a `settings.ini` next to the `.exe` and the app uses that one instead.

## Command line

| Command | Does |
|---|---|
| `TabPowerShortcuts.exe` | runs in the tray (only one copy runs at a time) |
| `TabPowerShortcuts.exe --sleep` | sleeps once and exits, handy for a desktop shortcut |
| `TabPowerShortcuts.exe --hibernate` | hibernates once and exits |
| `TabPowerShortcuts.exe --diagnose report.txt` | writes the power diagnostics to a file |
| `TabPowerShortcuts.exe --selftest report.txt` | runs harmless self-checks (used by CI) |

## Troubleshooting

**Ctrl+Alt+← / → doesn't switch tabs**
- Is Chrome the active window, and is the app running (not paused)?
- Another program may use the same keys first: an old AutoHotkey script, or Intel graphics
  "screen rotation" hotkeys (turn those off in Intel Graphics Command Center).
- If Chrome runs *as administrator*, Windows doesn't let normal apps send it keys. Run Chrome
  normally.

**Ctrl+Alt+H or Ctrl+Alt+S does nothing**
- Another program may already own the shortcut. The app then catches it with its keyboard hook
  instead, but that hook can't see keys while an *administrator* window is active (for example
  Task Manager). Change the shortcut in the settings if that's a problem.
- Open **Power diagnostics…** and read what it says about sleep and hibernate.

**The PC wakes up right after sleep.** Run `powercfg /lastwake` in Terminal to see what woke
it. `powercfg /requests` (as admin) shows what is keeping it awake. Also try `Delay=1500`.

**The icon doesn't show my headset's battery.** Check that Windows shows a percentage for it
in Settings → Bluetooth & devices; if not, the headset doesn't report it to Windows. Then
open **Power diagnostics…**: under "Bluetooth battery" it lists what the app sees. If your
headset isn't marked "headset" there, or another device is shown instead, pick your headset in
the tray menu: **Bluetooth devices battery notification → Show the battery of**.

**Sleep only turns the screen off.** On Modern Standby PCs that *is* sleep: the PC keeps
some background activity, like a phone. `powercfg /sleepstudy` shows how deep it slept.

**Windows won't run the app at all.** If *Smart App Control* is on (Windows Security →
App & browser control), Windows 11 blocks programs that aren't code-signed, and there is no
"Run anyway" button. In that case Smart App Control has to be turned off to use this app.

**Antivirus warning.** To catch Ctrl+Alt+arrows only in Chrome, the app uses a keyboard hook
(as AutoHotkey does), which some antivirus programs distrust in unsigned programs. All the code
is in this repository; you can build it yourself (below).

**Log file:** `%APPDATA%\TabPowerShortcuts\log.txt` records every sleep/hibernate attempt and
any errors.

## Building from source

- **Visual Studio** 2019/2022 or the free *Build Tools for Visual Studio* (C++ workload):
  double-click `build.bat`. Output: `build\TabPowerShortcuts.exe`.
- **MinGW-w64** (Linux, macOS or MSYS2): `make`. Unit tests: `make test`.
- Icons: `python3 tools/make_icons.py` (needs Pillow).

Every push is built and tested on GitHub Actions: unit tests, a self-test of the app, and
an end-to-end keyboard test on a real Windows desktop (`tests/hooktest.c`).

**Releases are automatic.** Every push to `main` that changes the app is built, tested on
Windows and, only if every test passes, published as a new release with
`TabPowerShortcuts.exe` and a list of the changes since the previous release. Pushes that only
change documentation (`.md` files) don't make a release.

Releases are numbered `v<major>.<minor>.<N>`, where N is the number of commits on `main`, and
the `.exe` carries the same version (see its file properties or the About box). To start a new
major or minor version, change `TPS_VER_MAJOR` / `TPS_VER_MINOR` in `src/version.h`.

## How it works

| Part | File |
|---|---|
| Shortcut parsing, the tab-switching key logic, power decisions (no Windows code, unit-tested anywhere) | `src/core.c` |
| Low-level keyboard hook on its own thread | `src/hook.c` |
| Sleep, hibernate, diagnostics, turning hibernation on | `src/power.c` |
| Bluetooth battery levels; drawing the battery icon | `src/bluetooth.c`, `src/icons.c`, `src/batteryicon.c` |
| Tray icon, menu, shortcuts, settings | `src/main.c`, `src/settings.c` |

- **Tab switching.** When Chrome is the active window and you press Ctrl+Alt+→, the hook
  blocks the arrow key and types Ctrl+Tab. It first lifts Alt, because Ctrl+Alt+Tab would
  open the Windows task switcher. Before lifting Alt it taps an unused key code, so Chrome
  doesn't treat the release as an Alt "tap" and jump to its menu (AutoHotkey uses the same
  trick). Then it presses Alt again, so holding Ctrl+Alt and tapping the arrow keeps working.
  Windows can silently drop keyboard hooks while a PC sleeps (a common reason AutoHotkey
  hotkeys stop working after sleep), so the app reinstalls its hook after waking, after
  unlocking, and whenever the screen turns back on.
- **Sleep and hibernate shortcuts** use `RegisterHotKey`, which works even while an
  administrator window is active.
- **Sleep:** on Modern Standby PCs, `NtPowerInformation(ScreenOff)`, the call Windows' own
  Start menu uses. On older PCs with S3 sleep, `SetSuspendState(FALSE, …)`.
- **Bluetooth battery:** Windows keeps the level a Bluetooth headset reports in a device
  property (`{104EA319-6EE2-4701-BD47-8DDBF425BBE5}, 2`) on the headset's Hands-Free node. The
  app reads it with CfgMgr32, ties it to the headset's name and "connected" flag through the
  device's container ID. The ring icon is drawn by `src/icons.c`, plain C with no Windows code,
  so its exact pixels are unit-tested on any OS; the number look uses Windows' own font renderer.
- **Hibernate:** checks `GetPwrCapabilities` (is hibernation on? is the file "full"?), then
  `SetSuspendState(TRUE, …)`.

References: [PowerToys #10557](https://github.com/microsoft/PowerToys/issues/10557) ("sleep"
actually hibernates on Modern Standby), [Open-Shell #719](https://github.com/Open-Shell/Open-Shell-Menu/issues/719)
and its fix in `MenuCommands.cpp`.
