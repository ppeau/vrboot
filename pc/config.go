package main

import (
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sync"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"
)

// A paired Frame. Its key is kept encrypted with Windows' DPAPI (only this Windows user can read it back).
type Frame struct {
	ID     string `json:"id"`
	Name   string `json:"name"`
	KeyEnc string `json:"key"`
	Paired string `json:"paired"`
}

type Config struct {
	PCID           string  `json:"pc_id"`
	AutostartAsked bool    `json:"autostart_asked"`
	Frames         []Frame `json:"frames"`
}

var (
	cfgMu sync.Mutex
	cfg   Config
)

func appDir() string {
	d := filepath.Join(os.Getenv("APPDATA"), "vrboot")
	os.MkdirAll(d, 0o700)
	return d
}

func configPath() string { return filepath.Join(appDir(), "config.json") }

func loadConfig() {
	cfgMu.Lock()
	defer cfgMu.Unlock()
	if b, err := os.ReadFile(configPath()); err == nil {
		json.Unmarshal(b, &cfg)
	}
	if len(cfg.PCID) != 16 {
		var id [8]byte
		rand.Read(id[:])
		cfg.PCID = hex.EncodeToString(id[:])
		saveConfigLocked()
	}
}

func saveConfigLocked() {
	b, _ := json.MarshalIndent(cfg, "", "  ")
	tmp := configPath() + ".tmp"
	if os.WriteFile(tmp, b, 0o600) == nil {
		os.Rename(tmp, configPath())
	}
}

func addFrame(id, name string, key []byte) {
	enc, err := protect(key)
	if err != nil {
		logf("can't protect the key: %v", err)
		return
	}
	cfgMu.Lock()
	defer cfgMu.Unlock()
	out := cfg.Frames[:0]
	for _, f := range cfg.Frames {
		if f.ID != id {
			out = append(out, f)
		}
	}
	cfg.Frames = append(out, Frame{ID: id, Name: name, KeyEnc: enc, Paired: time.Now().Format(time.RFC3339)})
	saveConfigLocked()
}

func frameKey(id string) []byte {
	cfgMu.Lock()
	defer cfgMu.Unlock()
	for _, f := range cfg.Frames {
		if f.ID == id {
			k, err := unprotect(f.KeyEnc)
			if err != nil {
				return nil
			}
			return k
		}
	}
	return nil
}

func forgetFrames() {
	cfgMu.Lock()
	defer cfgMu.Unlock()
	cfg.Frames = nil
	saveConfigLocked()
}

func frameCount() int {
	cfgMu.Lock()
	defer cfgMu.Unlock()
	return len(cfg.Frames)
}

// --- DPAPI ---

func protect(b []byte) (string, error) {
	in := windows.DataBlob{Size: uint32(len(b)), Data: &b[0]}
	var out windows.DataBlob
	if err := windows.CryptProtectData(&in, nil, nil, 0, nil, windows.CRYPTPROTECT_UI_FORBIDDEN, &out); err != nil {
		return "", err
	}
	defer windows.LocalFree(windows.Handle(unsafe.Pointer(out.Data)))
	return base64.StdEncoding.EncodeToString(unsafe.Slice(out.Data, out.Size)), nil
}

func unprotect(s string) ([]byte, error) {
	b, err := base64.StdEncoding.DecodeString(s)
	if err != nil || len(b) == 0 {
		return nil, fmt.Errorf("bad key")
	}
	in := windows.DataBlob{Size: uint32(len(b)), Data: &b[0]}
	var out windows.DataBlob
	if err := windows.CryptUnprotectData(&in, nil, nil, 0, nil, windows.CRYPTPROTECT_UI_FORBIDDEN, &out); err != nil {
		return nil, err
	}
	defer windows.LocalFree(windows.Handle(unsafe.Pointer(out.Data)))
	return append([]byte(nil), unsafe.Slice(out.Data, out.Size)...), nil
}

// --- start with Windows (this user's Run key) ---

const runKey = `Software\Microsoft\Windows\CurrentVersion\Run`

func autostartOn() bool {
	k, err := registry.OpenKey(registry.CURRENT_USER, runKey, registry.QUERY_VALUE)
	if err != nil {
		return false
	}
	defer k.Close()
	v, _, err := k.GetStringValue("vrboot")
	if err != nil {
		return false
	}
	exe, _ := os.Executable()
	return v == `"`+exe+`"`
}

func setAutostart(on bool) {
	k, err := registry.OpenKey(registry.CURRENT_USER, runKey, registry.SET_VALUE)
	if err != nil {
		logf("can't open the Run key: %v", err)
		return
	}
	defer k.Close()
	if on {
		exe, _ := os.Executable()
		k.SetStringValue("vrboot", `"`+exe+`"`)
	} else {
		k.DeleteValue("vrboot")
	}
	logf("start with Windows: %v", on)
}
