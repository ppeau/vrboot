// vrboot (PC): a small app next to the clock that lets a paired Steam Frame start, restart or stop SteamVR on this PC.
package main

import (
	_ "embed"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"sync"
	"time"

	"fyne.io/systray"
	"golang.org/x/sys/windows"
)

// The icon next to the clock, with a dot for SteamVR's state: green running, grey stopped, orange starting/stopping.
var (
	//go:embed icon_running.ico
	iconRunning []byte
	//go:embed icon_stopped.ico
	iconStopped []byte
	//go:embed icon_busy.ico
	iconBusy []byte
)

var version = "dev"

var (
	logMu sync.Mutex
	logF  *os.File
)

func logf(format string, a ...any) {
	logMu.Lock()
	defer logMu.Unlock()
	if logF == nil {
		p := filepath.Join(appDir(), "vrboot.log")
		if st, err := os.Stat(p); err == nil && st.Size() > 1<<20 {
			os.Rename(p, p+".old")
		}
		logF, _ = os.OpenFile(p, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	}
	if logF != nil {
		fmt.Fprintf(logF, "%s %s\n", time.Now().Format("2006-01-02 15:04:05"), fmt.Sprintf(format, a...))
	}
}

func message(text string) {
	t, _ := windows.UTF16PtrFromString(text)
	c, _ := windows.UTF16PtrFromString("vrboot")
	go windows.MessageBox(0, t, c, windows.MB_OK|windows.MB_ICONINFORMATION|windows.MB_SETFOREGROUND)
}

func main() {
	// One copy per Windows user.
	name, _ := windows.UTF16PtrFromString(`Local\vrboot-pc`)
	if _, err := windows.CreateMutex(nil, false, name); err == windows.ERROR_ALREADY_EXISTS {
		message("vrboot is already running: its icon is next to the clock (click ^ if you don't see it).")
		time.Sleep(15 * time.Second)
		return
	}
	loadConfig()
	logf("vrboot %s started", version)
	cfgMu.Lock()
	first := !cfg.AutostartAsked
	cfg.AutostartAsked = true
	saveConfigLocked()
	cfgMu.Unlock()
	if first {
		setAutostart(true) // on by default; the menu turns it off
	}
	systray.Run(onReady, func() { logf("stopped") })
}

func onReady() {
	vr := &SteamVR{}
	go serveUDP()
	go serveTCP(vr)

	systray.SetIcon(iconStopped)
	systray.SetTitle("vrboot")
	systray.SetTooltip("vrboot: SteamVR from your Steam Frame")

	mState := systray.AddMenuItem("SteamVR: …", "")
	mState.Disable()
	systray.AddSeparator()
	mStart := systray.AddMenuItem("Start SteamVR", "")
	mRestart := systray.AddMenuItem("Restart SteamVR", "")
	mStop := systray.AddMenuItem("Stop SteamVR", "")
	systray.AddSeparator()
	mPair := systray.AddMenuItem("Pair a Steam Frame (show a code)", "")
	mForget := systray.AddMenuItem("Forget paired Frames", "")
	systray.AddSeparator()
	mFirewall := systray.AddMenuItem("Allow the Frame through Windows Firewall", "")
	mAuto := systray.AddMenuItemCheckbox("Start with Windows", "", autostartOn())
	mLog := systray.AddMenuItem("Open the log folder", "")
	mQuit := systray.AddMenuItem("Quit vrboot", "")

	pair.onPair = func(n string) { message("Paired with " + n + ".\n\nOpen vrboot in the Frame's SteamVR dashboard to start or restart SteamVR.") }

	lastIcon := ""
	var refreshMu sync.Mutex // the ticker and the menu both refresh
	refresh := func() {
		refreshMu.Lock()
		defer refreshMu.Unlock()
		s := vr.State()
		if s != lastIcon {
			lastIcon = s
			switch s {
			case "running":
				systray.SetIcon(iconRunning)
			case "stopped":
				systray.SetIcon(iconStopped)
			default:
				systray.SetIcon(iconBusy)
			}
			systray.SetTooltip("vrboot: " + map[string]string{"running": "SteamVR running", "stopped": "SteamVR stopped",
				"starting": "SteamVR starting…", "stopping": "SteamVR stopping…"}[s])
		}
		label := map[string]string{"running": "SteamVR: running", "stopped": "SteamVR: stopped",
			"starting": "SteamVR: starting…", "stopping": "SteamVR: stopping…"}[s]
		if n := frameCount(); n == 0 {
			label += "  ·  no Frame paired"
		}
		mState.SetTitle(label)
		if s == "running" {
			mStart.Disable()
			mRestart.Enable()
			mStop.Enable()
		} else if s == "stopped" {
			mStart.Enable()
			mRestart.Disable()
			mStop.Disable()
		} else {
			mStart.Disable()
			mRestart.Disable()
			mStop.Disable()
		}
	}
	refresh()
	// Windows Firewall blocks vrboot until it is allowed once: say so at start.
	go func() {
		st := firewallState()
		logf("firewall: %s", st)
		if st != "allowed" {
			message("Windows Firewall may block your Steam Frame from reaching vrboot.\n\nClick the vrboot icon next to the clock > \"Allow the Frame through Windows Firewall\" and confirm the administrator prompt (private networks only).")
		}
	}()
	go func() {
		for range time.Tick(2 * time.Second) {
			refresh()
		}
	}()

	go func() {
		for {
			select {
			case <-mStart.ClickedCh:
				vr.Do("start")
				refresh()
			case <-mRestart.ClickedCh:
				vr.Do("restart")
				refresh()
			case <-mStop.ClickedCh:
				vr.Do("stop")
				refresh()
			case <-mPair.ClickedCh:
				code := pair.Start()
				message(fmt.Sprintf("Pairing code:   %s %s\n\nOn the Steam Frame, open vrboot in the SteamVR dashboard and type this code.\nIt works for 2 minutes.", code[:3], code[3:]))
			case <-mForget.ClickedCh:
				forgetFrames()
				message("Paired Frames forgotten. Pair again to use vrboot from a Frame.")
				refresh()
			case <-mAuto.ClickedCh:
				if mAuto.Checked() {
					setAutostart(false)
					mAuto.Uncheck()
				} else {
					setAutostart(true)
					mAuto.Check()
				}
			case <-mFirewall.ClickedCh:
				go func() {
					allowFirewall()
					if firewallState() == "allowed" {
						message("Windows Firewall now lets your Steam Frame reach vrboot (private networks only).")
					}
				}()
			case <-mLog.ClickedCh:
				exec.Command("explorer.exe", appDir()).Start()
			case <-mQuit.ClickedCh:
				systray.Quit()
				return
			}
		}
	}()
}
