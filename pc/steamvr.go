package main

import (
	"strings"
	"sync"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

// SteamVR's own programs: the only ones vrboot ever ends.
var steamvrExes = []string{"vrserver.exe", "vrmonitor.exe", "vrcompositor.exe", "vrdashboard.exe", "vrwebhelper.exe", "vrstartup.exe"}

const steamvrURL = "steam://rungameid/250820"

// SteamVR is controlled one action at a time; state() reports "starting"/"stopping" while one runs.
type SteamVR struct {
	mu   sync.Mutex
	busy string // "", "starting", "stopping"
}

// processes returns the running processes' names (lower case) with their ids.
func processes() map[string][]uint32 {
	out := map[string][]uint32{}
	snap, err := windows.CreateToolhelp32Snapshot(windows.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return out
	}
	defer windows.CloseHandle(snap)
	var e windows.ProcessEntry32
	e.Size = uint32(unsafe.Sizeof(e))
	for err = windows.Process32First(snap, &e); err == nil; err = windows.Process32Next(snap, &e) {
		name := strings.ToLower(windows.UTF16ToString(e.ExeFile[:]))
		out[name] = append(out[name], e.ProcessID)
	}
	return out
}

func running() bool {
	p := processes()
	return len(p["vrserver.exe"]) > 0 || len(p["vrmonitor.exe"]) > 0
}

func (s *SteamVR) State() string {
	s.mu.Lock()
	b := s.busy
	s.mu.Unlock()
	if b != "" {
		return b
	}
	if running() {
		return "running"
	}
	return "stopped"
}

// Do starts an action in the background and returns at once with the new state.
func (s *SteamVR) Do(action string) string {
	switch action {
	case "start", "stop", "restart":
	default:
		return s.State()
	}
	s.mu.Lock()
	if s.busy != "" {
		s.mu.Unlock()
		return s.busy
	}
	if action == "start" {
		s.busy = "starting"
	} else {
		s.busy = "stopping"
	}
	s.mu.Unlock()
	logf("action %s", action)
	go func() {
		if action != "start" {
			stopSteamVR()
		}
		if action != "stop" {
			s.mu.Lock()
			s.busy = "starting"
			s.mu.Unlock()
			if action == "restart" {
				time.Sleep(3 * time.Second)
			}
			startSteamVR()
		}
		s.mu.Lock()
		s.busy = ""
		s.mu.Unlock()
		logf("action %s done: %s", action, s.State())
	}()
	return s.State()
}

func startSteamVR() {
	if running() {
		return
	}
	verb, _ := windows.UTF16PtrFromString("open")
	url, _ := windows.UTF16PtrFromString(steamvrURL)
	if err := windows.ShellExecute(0, verb, url, nil, nil, windows.SW_SHOWNORMAL); err != nil {
		logf("can't open %s: %v", steamvrURL, err)
		return
	}
	// Wait (up to 60 s) for SteamVR to show up, so "starting" lasts until it is there.
	for i := 0; i < 60 && !running(); i++ {
		time.Sleep(time.Second)
	}
}

// closeWindows asks every top-level window of the given processes to close (what the window's X button does).
func closeWindows(pids []uint32) {
	want := map[uint32]bool{}
	for _, p := range pids {
		want[p] = true
	}
	cb := windows.NewCallback(func(hwnd windows.HWND, _ uintptr) uintptr {
		var pid uint32
		windows.GetWindowThreadProcessId(hwnd, &pid)
		if want[pid] {
			postMessage(hwnd, wmClose)
		}
		return 1
	})
	windows.EnumWindows(cb, nil)
}

func stopSteamVR() {
	if !running() {
		return
	}
	closeWindows(processes()["vrmonitor.exe"])
	for i := 0; i < 10 && running(); i++ {
		time.Sleep(time.Second)
	}
	p := processes()
	for _, exe := range steamvrExes {
		for _, pid := range p[exe] {
			h, err := windows.OpenProcess(windows.PROCESS_TERMINATE, false, pid)
			if err != nil {
				continue
			}
			windows.TerminateProcess(h, 1)
			windows.CloseHandle(h)
			logf("ended %s (%d)", exe, pid)
		}
	}
	for i := 0; i < 10 && running(); i++ {
		time.Sleep(500 * time.Millisecond)
	}
}

const wmClose = 0x0010

var procPostMessage = windows.NewLazySystemDLL("user32.dll").NewProc("PostMessageW")

func postMessage(hwnd windows.HWND, msg uint32) {
	procPostMessage.Call(uintptr(hwnd), uintptr(msg), 0, 0)
}
