package main

import (
	_ "embed"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"
	"unicode/utf16"
	"unsafe"
)

//go:embed ui/index.html
var indexHTML []byte

const (
	addr     = "127.0.0.1:47820"
	taskName = `cynexc\NFS Controller Fix`
	appName  = "NFS Unbound Controller Fix"
)

type Settings struct {
	Enabled bool   `json:"enabled"`
	Delay   int    `json:"delay"`
	Process string `json:"process"`
	Match   string `json:"match"`
	Popups  bool   `json:"popups"`
	Device  string `json:"device"` // InstanceId; empty = all detected
}

type Device struct {
	FriendlyName string `json:"FriendlyName"`
	InstanceId   string `json:"InstanceId"`
	Class        string `json:"Class"`
}

var (
	mu       sync.Mutex
	cfg      = Settings{Enabled: true, Delay: 40, Process: "NeedForSpeedUnbound.exe", Match: "Xbox|XINPUT|Wireless Controller|DualSense|Gamepad|Game Controller", Popups: true}
	logs     []string
	gameOn   bool
	phase    = "idle" // idle | waiting | fixing
	lastFix  string
	cfgPath  string
	hideAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
)

func logf(f string, a ...any) {
	mu.Lock()
	defer mu.Unlock()
	logs = append(logs, time.Now().Format("15:04:05")+"  "+fmt.Sprintf(f, a...))
	if len(logs) > 60 {
		logs = logs[len(logs)-60:]
	}
}

// ---------- settings ----------
func loadCfg() {
	dir := filepath.Join(os.Getenv("APPDATA"), "cynexc")
	os.MkdirAll(dir, 0755)
	cfgPath = filepath.Join(dir, "nfs-controller-fix.json")
	if b, err := os.ReadFile(cfgPath); err == nil {
		json.Unmarshal(b, &cfg)
	}
}
func saveCfg() {
	b, _ := json.MarshalIndent(cfg, "", "  ")
	os.WriteFile(cfgPath, b, 0644)
}

// ---------- admin ----------
func isAdmin() bool {
	f, err := os.Open(`\\.\PHYSICALDRIVE0`)
	if err != nil {
		return false
	}
	f.Close()
	return true
}
func relaunchAsAdmin() bool {
	exe, _ := os.Executable()
	verb, _ := syscall.UTF16PtrFromString("runas")
	file, _ := syscall.UTF16PtrFromString(exe)
	args, _ := syscall.UTF16PtrFromString(strings.Join(os.Args[1:], " "))
	r, _, _ := syscall.NewLazyDLL("shell32.dll").NewProc("ShellExecuteW").Call(0,
		uintptr(unsafe.Pointer(verb)), uintptr(unsafe.Pointer(file)), uintptr(unsafe.Pointer(args)), 0, 1)
	return r > 32
}

// ---------- process detection ----------
func procRunning(name string) bool {
	snap, err := syscall.CreateToolhelp32Snapshot(syscall.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return false
	}
	defer syscall.CloseHandle(snap)
	var e syscall.ProcessEntry32
	e.Size = uint32(unsafe.Sizeof(e))
	for err = syscall.Process32First(snap, &e); err == nil; err = syscall.Process32Next(snap, &e) {
		if strings.EqualFold(syscall.UTF16ToString(e.ExeFile[:]), name) {
			return true
		}
	}
	return false
}

// ---------- controller control (PowerShell, hidden) ----------
const psFilter = `$m=$env:CX_MATCH; $d=@(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | ?{ $_.Class -in 'XnaComposite','HIDClass','XboxComposite','XboxGipComposite' -and $_.FriendlyName -match $m -and $_.Status -eq 'OK' });`

func ps(script string) ([]byte, error) {
	mu.Lock()
	match, dev := cfg.Match, cfg.Device
	mu.Unlock()
	c := exec.Command("powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", script)
	c.Env = append(os.Environ(), "CX_MATCH="+match, "CX_DEV="+dev)
	c.SysProcAttr = hideAttr
	return c.Output()
}

func listDevices() []Device {
	out, err := ps(psFilter + ` ConvertTo-Json -Compress -InputObject @($d | select FriendlyName,InstanceId,Class)`)
	var d []Device
	if err == nil {
		json.Unmarshal(out, &d)
	}
	return d
}

func replug(reason string) {
	mu.Lock()
	if phase == "fixing" {
		mu.Unlock()
		return
	}
	phase = "fixing"
	mu.Unlock()
	logf("Replugging controller (%s)…", reason)
	out, err := ps(psFilter + ` if($env:CX_DEV){$d=@($d|?{$_.InstanceId -eq $env:CX_DEV})}; if(!$d.Count){'NONE';exit}; $d|%{Disable-PnpDevice -InstanceId $_.InstanceId -Confirm:$false -EA SilentlyContinue}; Start-Sleep 2; $d|%{Enable-PnpDevice -InstanceId $_.InstanceId -Confirm:$false -EA SilentlyContinue}; $d|%{$_.FriendlyName}`)
	res := strings.TrimSpace(string(out))
	switch {
	case err != nil:
		logf("Failed: %v", err)
		Toast("Controller fix failed", "Couldn't replug — try Fix now in the app.", ToastFail)
	case res == "NONE" || res == "":
		logf("Selected controller not found — is it connected? Pick it again in Controllers.")
		Toast("Controller fix failed", "Controller not found. Is it connected?", ToastFail)
	default:
		names := strings.Join(strings.Fields(strings.ReplaceAll(res, "\r\n", " | ")), " ")
		logf("Done ✓ %s", names)
		Toast("Controller fixed ✓", "Re-detected: "+names, ToastOK)
		mu.Lock()
		lastFix = time.Now().Format("15:04:05")
		mu.Unlock()
	}
	mu.Lock()
	phase = "idle"
	mu.Unlock()
}

// ---------- watcher ----------
func watcher() {
	for {
		mu.Lock()
		name, en, delay := cfg.Process, cfg.Enabled, cfg.Delay
		mu.Unlock()
		running := procRunning(name)
		mu.Lock()
		was := gameOn
		gameOn = running
		mu.Unlock()
		if running && !was {
			logf("%s detected.", name)
			if en {
				Toast("NFS Unbound detected", fmt.Sprintf("Controller fix runs in %ds…", delay), ToastWait)
			} else {
				Toast("NFS Unbound detected", "Auto-fix is off — open the app to fix manually.", ToastInfo)
			}
			if en {
				go func() {
					mu.Lock()
					phase = "waiting"
					mu.Unlock()
					logf("Waiting %ds for the main menu…", delay)
					time.Sleep(time.Duration(delay) * time.Second)
					mu.Lock()
					phase = "idle"
					mu.Unlock()
					if procRunning(name) {
						replug("auto")
					}
				}()
			}
		} else if !running && was {
			logf("%s closed.", name)
		}
		time.Sleep(3 * time.Second)
	}
}

// ---------- autostart (Task Scheduler, runs elevated at logon, no UAC prompt) ----------
func autostartOn() bool {
	c := exec.Command("schtasks", "/Query", "/TN", taskName)
	c.SysProcAttr = hideAttr
	return c.Run() == nil
}
func setAutostart(on bool) error {
	var c *exec.Cmd
	if on {
		exe, _ := os.Executable()
		user := os.Getenv("USERDOMAIN") + `\` + os.Getenv("USERNAME")
		xml := `<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
 <RegistrationInfo><Description>` + appName + ` by cynexc</Description></RegistrationInfo>
 <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>` + user + `</UserId><Delay>PT10S</Delay></LogonTrigger></Triggers>
 <Principals><Principal id="Author"><UserId>` + user + `</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>
 <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Enabled>true</Enabled></Settings>
 <Actions Context="Author"><Exec><Command>` + exe + `</Command><Arguments>--background</Arguments></Exec></Actions>
</Task>`
		u := utf16.Encode([]rune(xml))
		b := []byte{0xFF, 0xFE}
		for _, r := range u {
			b = append(b, byte(r), byte(r>>8))
		}
		f := filepath.Join(os.TempDir(), "cx-nfsfix-task.xml")
		if err := os.WriteFile(f, b, 0644); err != nil {
			return err
		}
		defer os.Remove(f)
		c = exec.Command("schtasks", "/Create", "/F", "/TN", taskName, "/XML", f)
	} else {
		c = exec.Command("schtasks", "/Delete", "/F", "/TN", taskName)
	}
	c.SysProcAttr = hideAttr
	out, err := c.CombinedOutput()
	if err != nil {
		return fmt.Errorf("%s", strings.TrimSpace(string(out)))
	}
	return nil
}

// ---------- UI window ----------
func openUI() {
	url := "http://" + addr + "/"
	for _, p := range []string{os.Getenv("ProgramFiles(x86)"), os.Getenv("ProgramFiles")} {
		edge := filepath.Join(p, `Microsoft\Edge\Application\msedge.exe`)
		if _, err := os.Stat(edge); err == nil {
			prof := filepath.Join(os.Getenv("APPDATA"), "cynexc", "ui-profile")
			c := exec.Command(edge, "--app="+url, "--window-size=480,760", "--user-data-dir="+prof, "--no-first-run")
			if c.Start() == nil {
				return
			}
		}
	}
	exec.Command("rundll32", "url.dll,FileProtocolHandler", url).Start()
}

// ---------- HTTP API ----------
func writeJSON(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(v)
}

func serve(ln net.Listener) {
	m := http.NewServeMux()
	m.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Write(indexHTML)
	})
	m.HandleFunc("/api/state", func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		s := map[string]any{"settings": cfg, "game": gameOn, "phase": phase, "lastFix": lastFix, "log": append([]string{}, logs...)}
		mu.Unlock()
		writeJSON(w, s)
	})
	m.HandleFunc("/api/meta", func(w http.ResponseWriter, r *http.Request) {
		writeJSON(w, map[string]any{"autostart": autostartOn(), "devices": listDevices()})
	})
	// POST-only + custom header blocks drive-by requests from other websites
	post := func(h http.HandlerFunc) http.HandlerFunc {
		return func(w http.ResponseWriter, r *http.Request) {
			if r.Method != http.MethodPost || r.Header.Get("X-CX") != "1" {
				http.Error(w, "forbidden", 403)
				return
			}
			h(w, r)
		}
	}
	m.HandleFunc("/api/settings", post(func(w http.ResponseWriter, r *http.Request) {
		var s Settings
		if json.NewDecoder(r.Body).Decode(&s) != nil {
			http.Error(w, "bad", 400)
			return
		}
		if s.Delay < 5 {
			s.Delay = 5
		}
		if s.Delay > 300 {
			s.Delay = 300
		}
		if strings.TrimSpace(s.Process) == "" {
			s.Process = "NeedForSpeedUnbound.exe"
		}
		mu.Lock()
		cfg = s
		saveCfg()
		mu.Unlock()
		writeJSON(w, map[string]bool{"ok": true})
	}))
	m.HandleFunc("/api/replug", post(func(w http.ResponseWriter, r *http.Request) {
		go replug("manual")
		writeJSON(w, map[string]bool{"ok": true})
	}))
	m.HandleFunc("/api/autostart", post(func(w http.ResponseWriter, r *http.Request) {
		var b struct{ On bool }
		json.NewDecoder(r.Body).Decode(&b)
		err := setAutostart(b.On)
		if err != nil {
			logf("Autostart error: %v", err)
		} else if b.On {
			logf("Autostart enabled — runs in background at sign-in.")
		} else {
			logf("Autostart disabled.")
		}
		writeJSON(w, map[string]any{"ok": err == nil, "autostart": autostartOn()})
	}))
	m.HandleFunc("/api/testpopup", post(func(w http.ResponseWriter, r *http.Request) {
		Toast("Popup test", "This is how in-game messages will look.", ToastInfo)
		writeJSON(w, map[string]bool{"ok": true})
	}))
	m.HandleFunc("/api/quit", post(func(w http.ResponseWriter, r *http.Request) {
		writeJSON(w, map[string]bool{"ok": true})
		go func() { time.Sleep(300 * time.Millisecond); os.Exit(0) }()
	}))
	http.Serve(ln, m)
}

func main() {
	background := len(os.Args) > 1 && os.Args[1] == "--background"

	// Already running? just show its window.
	ln, err := net.Listen("tcp", addr)
	if err != nil {
		if !background {
			openUI()
		}
		return
	}
	if !isAdmin() {
		ln.Close()
		relaunchAsAdmin()
		return
	}
	loadCfg()
	logf("Started%s. Watching for %s.", map[bool]string{true: " in background", false: ""}[background], cfg.Process)
	go watcher()
	if !background {
		go func() { time.Sleep(300 * time.Millisecond); openUI() }()
	}
	serve(ln)
}
