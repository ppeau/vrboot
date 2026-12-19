package main

import (
	"bufio"
	"crypto/ecdh"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha512"
	"encoding/hex"
	"fmt"
	"math/big"
	"net"
	"os"
	"strings"
	"sync"
	"time"
)

const port = 47821

// Pairing: a 6-digit code the user reads on the PC, valid 2 minutes, 5 wrong tries at most.
type pairing struct {
	mu      sync.Mutex
	code    string
	until   time.Time
	tries   int
	onPair  func(name string)
	onClose func()
}

var pair pairing

func (p *pairing) Start() string {
	n, _ := rand.Int(rand.Reader, big.NewInt(1000000))
	p.mu.Lock()
	defer p.mu.Unlock()
	p.code = fmt.Sprintf("%06d", n.Int64())
	p.until = time.Now().Add(2 * time.Minute)
	p.tries = 0
	logf("pairing open for 2 minutes")
	return p.code
}

// Active returns the code while pairing is open.
func (p *pairing) Active() (string, bool) {
	p.mu.Lock()
	defer p.mu.Unlock()
	if p.code == "" || time.Now().After(p.until) {
		p.code = ""
		return "", false
	}
	return p.code, true
}

func (p *pairing) Stop() {
	p.mu.Lock()
	p.code = ""
	p.mu.Unlock()
}

func privateAddr(a net.Addr) bool {
	var ip net.IP
	switch v := a.(type) {
	case *net.TCPAddr:
		ip = v.IP
	case *net.UDPAddr:
		ip = v.IP
	}
	return ip != nil && (ip.IsPrivate() || ip.IsLoopback() || ip.IsLinkLocalUnicast())
}

func pcName() string {
	n, _ := os.Hostname()
	n = strings.Map(func(r rune) rune {
		if r <= ' ' || r > '~' {
			return '-'
		}
		return r
	}, n)
	if n == "" {
		n = "PC"
	}
	if len(n) > 40 {
		n = n[:40]
	}
	return n
}

func mac(key []byte, parts ...[]byte) []byte {
	h := hmac.New(sha512.New, key)
	for i, p := range parts {
		if i > 0 {
			h.Write([]byte{0})
		}
		h.Write(p)
	}
	return h.Sum(nil)
}

func serveUDP() {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{Port: port})
	if err != nil {
		logf("can't listen on UDP %d: %v", port, err)
		return
	}
	buf := make([]byte, 512)
	for {
		n, from, err := c.ReadFromUDP(buf)
		if err != nil {
			continue
		}
		if !privateAddr(from) || !strings.HasPrefix(string(buf[:n]), "vrboot discover 1") {
			continue
		}
		_, open := pair.Active()
		p := "0"
		if open {
			p = "1"
		}
		cfgMu.Lock()
		id := cfg.PCID
		cfgMu.Unlock()
		c.WriteToUDP([]byte(fmt.Sprintf("vrboot pc 1 %s %s %s\n", id, p, pcName())), from)
	}
}

func serveTCP(vr *SteamVR) {
	l, err := net.Listen("tcp4", fmt.Sprintf(":%d", port))
	if err != nil {
		logf("can't listen on TCP %d: %v", port, err)
		return
	}
	for {
		c, err := l.Accept()
		if err != nil {
			continue
		}
		if !privateAddr(c.RemoteAddr()) {
			c.Close()
			continue
		}
		go handle(c, vr)
	}
}

func handle(c net.Conn, vr *SteamVR) {
	defer c.Close()
	c.SetDeadline(time.Now().Add(10 * time.Second))
	r := bufio.NewReaderSize(c, 1024)
	read := func() []string {
		line, err := r.ReadString('\n')
		if err != nil || len(line) > 1024 {
			return nil
		}
		return strings.Fields(line)
	}
	send := func(s string) { c.Write([]byte(s + "\n")) }

	f := read()
	if len(f) < 3 || f[1] != "1" {
		return
	}
	switch f[0] {
	case "pair":
		handlePair(f, read, send)
	case "hello":
		handleCommand(f[2], read, send, vr)
	}
}

func handlePair(f []string, read func() []string, send func(string)) {
	if len(f) < 4 {
		return
	}
	code, open := pair.Active()
	if !open {
		send("err not_pairing")
		return
	}
	frameID := f[2]
	framePub, err := hex.DecodeString(f[3])
	name := "Steam-Frame"
	if len(f) >= 5 {
		name = f[4]
	}
	if err != nil || len(framePub) != 32 || len(frameID) != 16 {
		send("err bad_request")
		return
	}
	curve := ecdh.X25519()
	priv, _ := curve.GenerateKey(rand.Reader)
	fpub, err := curve.NewPublicKey(framePub)
	if err != nil {
		send("err bad_request")
		return
	}
	shared, err := priv.ECDH(fpub)
	if err != nil {
		send("err bad_request")
		return
	}
	pcPub := priv.PublicKey().Bytes()
	send("pub " + hex.EncodeToString(pcPub))

	g := read()
	if len(g) != 2 || g[0] != "proof" {
		return
	}
	proof, _ := hex.DecodeString(g[1])
	want := mac(shared, []byte("vrboot-pair-frame"), []byte(code), framePub, pcPub)
	if !hmac.Equal(proof, want) {
		pair.mu.Lock()
		pair.tries++
		if pair.tries >= 5 {
			pair.code = ""
			logf("pairing closed: 5 wrong codes")
		}
		pair.mu.Unlock()
		send("err bad_code")
		return
	}
	key := mac(shared, []byte("vrboot-key"), []byte(code), framePub, pcPub)[:32]
	addFrame(frameID, name, key)
	pair.Stop()
	send("ok " + hex.EncodeToString(mac(shared, []byte("vrboot-pair-pc"), []byte(code), framePub, pcPub)))
	logf("paired with %s (%s)", name, frameID)
	if pair.onPair != nil {
		pair.onPair(name)
	}
}

func handleCommand(frameID string, read func() []string, send func(string), vr *SteamVR) {
	key := frameKey(frameID)
	if key == nil {
		send("err not_paired")
		return
	}
	nonce := make([]byte, 16)
	rand.Read(nonce)
	send("nonce " + hex.EncodeToString(nonce))
	g := read()
	if len(g) != 3 || g[0] != "do" {
		return
	}
	action := g[1]
	got, _ := hex.DecodeString(g[2])
	if !hmac.Equal(got, mac(key, []byte("vrboot-cmd"), nonce, []byte(action))) {
		send("err bad_mac")
		logf("refused a command with a wrong key from %s", frameID)
		return
	}
	switch action {
	case "status":
		send("ok " + vr.State())
	case "start", "stop", "restart":
		send("ok " + vr.Do(action))
	default:
		send("err bad_action")
	}
}
