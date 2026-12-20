<p align="center"><img src="assets/vrboot.png" width="120" alt="vrboot"></p>

# vrboot

**Start, restart or stop SteamVR on your PC from the Steam Frame**, without taking the headset off.

- **On the PC:** a small icon next to the clock, started with Windows. Its dot shows SteamVR's state:
  green running, grey stopped, orange starting or stopping.
- **On the Frame:** a *vrboot* panel in the SteamVR dashboard, started from the Frame's menu:
  **+ › Launch a program › vrboot**. It starts with SteamVR only if you turn on **Start with SteamVR** in it. With
  handpeek, you can do all of this from handpeek's panel instead (see *With handpeek*). Its icon in the dashboard's bar shows
  SteamVR's state on the PC with a square like SteamVR's own: green running, orange starting or stopping, red
  stopped, none when the PC can't be reached.
- Pair once with a 6-digit code shown on the PC. After that only your Frame can use it.
- Local network only: nothing goes through the internet.
- Works on its own, and inside [handpeek](https://github.com/ppeau/handpeek): its panel can start or restart SteamVR
  on the PC through vrboot (see *With handpeek*).

> Unofficial. Not affiliated with or endorsed by Valve.

<p align="center"><img src="assets/panel.png" width="820" alt="The vrboot panel in the SteamVR dashboard: pairing, SteamVR stopped, SteamVR running, with Start with SteamVR at the bottom"></p>

**Windows PC only:** SteamVR doesn't run on macOS.

## Install

### 1. PC (Windows)

In PowerShell:

```powershell
irm https://raw.githubusercontent.com/ppeau/vrboot/main/scripts/install-pc.ps1 -OutFile $env:TEMP\vrboot-install.ps1; powershell -ExecutionPolicy Bypass -File $env:TEMP\vrboot-install.ps1
```

It puts `vrboot.exe` in `%LOCALAPPDATA%\vrboot`, starts it and makes it start with Windows (untick
*Start with Windows* in its menu to stop that). It starts when you log in to Windows: if your PC waits on the
sign-in screen after a restart, sign in first.

`vrboot.exe` isn't code-signed: if Windows SmartScreen says *Windows protected your PC*, click *More info* > *Run
anyway*. You can also build it yourself (see *Build*).

Then let your Frame through Windows Firewall, once: click the vrboot icon > **Allow the Frame through Windows
Firewall**, and confirm the administrator prompt. It allows vrboot on **private** networks only, port 47821.
Your home network must be set to *Private* in Windows.

### 2. Steam Frame

In a terminal on the Frame (desktop mode, Konsole), no sudo:

```sh
curl -fsSL https://raw.githubusercontent.com/ppeau/vrboot/main/scripts/install.sh | bash
```

Start the panel from the Frame's menu: **+ › Launch a program › vrboot**. It appears in the SteamVR dashboard
until you close it (its icon in the bar > **Close**) or SteamVR stops.

## Pair (once)

1. On the PC: click the vrboot icon > **Pair a Steam Frame (show a code)**.
2. On the Frame: open the *vrboot* panel in the dashboard and type the code (2 minutes, 5 tries). From handpeek,
   **Pair** in its panel opens this keypad.

## Use

Open the *vrboot* panel in the dashboard:

- At the top, the status chips: your PC (green: reachable, red: not reachable) and SteamVR on it (green: running,
  orange: starting or stopping, grey: stopped).
- **Start SteamVR** when it is stopped on the PC.
- **Restart SteamVR** or **Stop SteamVR** when it runs: tap twice (the first tap asks *Tap again*).
- **Forget this PC** (tap twice) to pair with another PC.
- **Start with SteamVR** (off at first): on, the panel starts each time SteamVR starts on the Frame (a small user
  service, `vrboot.service`, waits for SteamVR; it never starts SteamVR itself). If you close the panel, it stays
  closed until SteamVR starts again.

Stopping SteamVR closes the PC games that use it.

The panel's icon in the dashboard's bar shows the same state without opening it (checked every 10 s while the
panel is closed), with a square like SteamVR's own:

<p align="center"><img src="assets/icons.png" width="600" alt="vrboot's icon: green square, orange square, red square, no square"></p>

- **Green:** SteamVR runs on the PC.
- **Orange:** SteamVR is starting or stopping.
- **Red:** SteamVR is stopped.
- **No square:** the PC can't be reached, or the Frame isn't paired yet.

## With handpeek

[handpeek](https://github.com/ppeau/handpeek) (1.1.0 and later) has a *SteamVR on the PC* card under *Quit
Handpeek*:

- without vrboot on the Frame, **Set up** installs vrboot's Frame part (same as *Install > 2. Steam Frame*); then
  install vrboot on the PC and **Pair**;
- once paired, **Start** when SteamVR is stopped on the PC, **Restart** (tap twice) when it runs.

With handpeek you don't need the vrboot panel on the Frame: handpeek's panel starts or restarts SteamVR on the PC
through vrboot, even when the vrboot panel is closed.

## Command line

From a terminal on the Frame, or from another app:

```sh
~/.local/share/vrboot/bin/vrboot-panel status    # running, stopped, starting, stopping, not_paired or unreachable
~/.local/share/vrboot/bin/vrboot-panel start     # also: restart, stop, discover, pair <code>, forget
```

## How it works

- `start` opens `steam://rungameid/250820` (SteamVR) on the PC.
- `stop` asks SteamVR to close, waits 10 s, then ends what is left of SteamVR's own programs (`vrserver`,
  `vrmonitor`, `vrcompositor`, `vrdashboard`, `vrwebhelper`, `vrstartup`). Nothing else.
- Pairing uses an X25519 key exchange confirmed with the code; the code is never sent. Each command carries an
  HMAC over a fresh nonce from the PC, so it can't be replayed. The PC answers private network addresses only.
  Details: [docs/PROTOCOL.md](docs/PROTOCOL.md).
- The PC keeps its keys encrypted with Windows' DPAPI (`%APPDATA%\vrboot\config.json`); the Frame keeps its key in
  `~/.config/vrboot/pair`, readable by your user only.

## Files and logs

| | |
|---|---|
| PC program | `%LOCALAPPDATA%\vrboot\vrboot.exe` |
| PC settings, log | `%APPDATA%\vrboot\` (menu: *Open the log folder*) |
| Frame program | `~/.local/share/vrboot/` |
| Frame menu entry, Start with SteamVR | `~/.local/share/applications/vrboot.desktop`, `~/.config/systemd/user/vrboot.service` (only when on) |
| Frame log | `journalctl --user -u vrboot` |

## Uninstall

- **PC:** untick *Start with Windows*, *Quit vrboot*, then delete `%LOCALAPPDATA%\vrboot` and `%APPDATA%\vrboot`.
  The firewall rules are named *vrboot (Steam Frame, …)* in *Windows Defender Firewall > Inbound rules*.
- **Frame:** `curl -fsSL https://raw.githubusercontent.com/ppeau/vrboot/main/scripts/install.sh | bash -s -- --uninstall`

## Build

- PC: `cd pc && go build -ldflags "-H windowsgui -s -w" -o ../dist/vrboot.exe .` (Go 1.22+).
- Frame: `bash scripts/build-frame.sh` on x86_64 Linux or WSL
  (`sudo apt install -y cmake ninja-build g++-aarch64-linux-gnu`).

## Credits

- Panel drawing and Vulkan overlay textures from [peekengine](https://github.com/ppeau/peekengine) (MIT).
- [Monocypher](https://monocypher.org) (BSD-2 / CC0), [stb_truetype](https://github.com/nothings/stb) (MIT / public
  domain), Inter font (SIL OFL), [OpenVR](https://github.com/ValveSoftware/openvr) (BSD-3),
  [fyne.io/systray](https://github.com/fyne-io/systray) (Apache-2.0), Vulkan headers (Apache-2.0 / MIT).

## License

MIT
