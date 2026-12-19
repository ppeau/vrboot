package main

import (
	"fmt"
	"os"
	"os/exec"
	"strings"
	"syscall"
)

// Windows Firewall: vrboot must accept the Frame's connections on private networks (home Wi-Fi / Ethernet).
// When Windows' own "Allow access?" prompt is closed, Windows adds rules that block vrboot.exe, and a block rule wins
// over any allow rule. allowFirewall replaces vrboot's rules with one allow rule for private networks, port 47821
// only; it needs the administrator prompt (UAC), which the user confirms.

func hiddenCmd(name string, args ...string) *exec.Cmd {
	c := exec.Command(name, args...)
	c.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000} // CREATE_NO_WINDOW
	return c
}

// firewallState: "allowed", "blocked" or "unknown".
func firewallState() string {
	exe, _ := os.Executable()
	ps := fmt.Sprintf(`$r = Get-NetFirewallApplicationFilter -Program '%s' -ErrorAction SilentlyContinue | Get-NetFirewallRule | Where-Object { $_.Enabled -eq 'True' -and $_.Direction -eq 'Inbound' }; if ($r | Where-Object { $_.Action -eq 'Block' }) { 'blocked' } elseif ($r | Where-Object { $_.Action -eq 'Allow' }) { 'allowed' } else { 'unknown' }`, strings.ReplaceAll(exe, "'", "''"))
	out, err := hiddenCmd("powershell.exe", "-NoProfile", "-NonInteractive", "-Command", ps).Output()
	if err != nil {
		return "unknown"
	}
	return strings.TrimSpace(string(out))
}

func allowFirewall() {
	exe, _ := os.Executable()
	e := strings.ReplaceAll(exe, "'", "''")
	inner := fmt.Sprintf(`Get-NetFirewallApplicationFilter -Program '%s' -ErrorAction SilentlyContinue | Get-NetFirewallRule | Remove-NetFirewallRule; `+
		`New-NetFirewallRule -DisplayName 'vrboot (Steam Frame, TCP)' -Direction Inbound -Action Allow -Profile Private -Program '%s' -Protocol TCP -LocalPort 47821 | Out-Null; `+
		`New-NetFirewallRule -DisplayName 'vrboot (Steam Frame, UDP)' -Direction Inbound -Action Allow -Profile Private -Program '%s' -Protocol UDP -LocalPort 47821 | Out-Null`, e, e, e)
	outer := fmt.Sprintf(`Start-Process powershell.exe -Verb RunAs -WindowStyle Hidden -Wait -ArgumentList '-NoProfile','-Command',"%s"`,
		strings.ReplaceAll(inner, `"`, "`\""))
	if err := hiddenCmd("powershell.exe", "-NoProfile", "-Command", outer).Run(); err != nil {
		logf("firewall: not changed (%v)", err)
		return
	}
	logf("firewall: %s", firewallState())
}
