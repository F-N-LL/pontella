// Puente (Windows side): lends this PC's monitors, keyboard, mouse and camera to the Arch laptop.
//
// main.go       startup and state
// network.go    encrypted connection to the laptop
// windows.go    control window and one fullscreen window per monitor
// input.go      keyboard and mouse capture
// web.go        local server feeding the windows
package main

import (
	"flag"
	"log"
	"os"
	"path/filepath"
	"runtime"
	"sync"
	"time"
)

var (
	dataDir     = filepath.Join(os.Getenv("LOCALAPPDATA"), "Puente")
	serverAddr  string
	hiddenMode  bool
	clipOnly    bool
	runSeconds  int
)

func init() {
	flag.StringVar(&serverAddr, "server", "", "laptop address:port (otherwise auto-discovered)")
	flag.BoolVar(&hiddenMode, "hidden", false, "tests: off-screen windows, no input hooks, fake camera")
	flag.BoolVar(&clipOnly, "clipboard", false, "tests: with -hidden, clipboard only, no visible windows")
	flag.IntVar(&runSeconds, "seconds", 0, "tests: connect on startup and exit after this many seconds")
	// Spanish CLI flag aliases kept for compatibility
	flag.StringVar(&serverAddr, "servidor", "", "alias for -server")
	flag.BoolVar(&hiddenMode, "oculto", false, "alias for -hidden")
	flag.BoolVar(&clipOnly, "copias", false, "alias for -clipboard")
	flag.IntVar(&runSeconds, "segundos", 0, "alias for -seconds")
}

// State is what the control window displays.
type State struct {
	Phase     string  `json:"phase"` // off, connecting, connected
	Notice    string  `json:"notice"`
	OnArch    bool    `json:"onArch"` // keyboard and mouse are routed to the laptop
	Camera    bool    `json:"camera"`
	Mic       bool    `json:"mic"`
	Displays  int     `json:"displays"`
	LatencyMs float64 `json:"latency"`
}

type App struct {
	mu        sync.Mutex
	state     State
	listeners map[chan State]bool
	conn      *Conn
	wanted    bool // user wants to stay connected: retry if dropped
	input     *Input
}

var app = &App{state: State{Phase: "off"}, listeners: map[chan State]bool{}}

func (a *App) update(f func(*State)) {
	a.mu.Lock()
	defer a.mu.Unlock()
	f(&a.state)
	for c := range a.listeners {
		select {
		case <-c:
		default:
		}
		c <- a.state
	}
}

func (a *App) Connect() {
	a.mu.Lock()
	if a.wanted {
		a.mu.Unlock()
		return
	}
	a.wanted = true
	a.mu.Unlock()
	go a.keepConnected()
}

func (a *App) Disconnect() {
	a.mu.Lock()
	a.wanted = false
	c := a.conn
	a.mu.Unlock()
	if c != nil {
		c.Close()
	}
}

func (a *App) isWanted() bool { a.mu.Lock(); defer a.mu.Unlock(); return a.wanted }

// keepConnected connects and, if dropped unintentionally, retries for half a minute.
func (a *App) keepConnected() {
	notice := ""
	deadline := time.Now().Add(8 * time.Second)
	for a.isWanted() {
		a.update(func(e *State) { *e = State{Phase: "connecting", Notice: notice} })
		mons := monitors()
		if clipOnly {
			mons = mons[:0]
		}
		c, err := connect(mons)
		if err == nil {
			a.mu.Lock()
			a.conn = c
			keep := a.wanted
			a.mu.Unlock()
			if keep {
				onUI(func() { openScreens(mons) })
				a.update(func(e *State) { *e = State{Phase: "connected", Displays: len(mons)} })
				if !hiddenMode || clipOnly {
					go shareClipboard(c)
				}
				if !hiddenMode {
					a.input.Start(c, mons)
				}
				err = c.ReadLoop()
				a.input.Stop()
				onUI(closeScreens)
			}
			c.Close()
			a.mu.Lock()
			a.conn = nil
			a.mu.Unlock()
			notice = "Se ha cortado. Volviendo a conectar…"
			deadline = time.Now().Add(30 * time.Second)
		}
		log.Print("connection: ", err)
		if a.isWanted() && time.Now().After(deadline) {
			a.mu.Lock()
			a.wanted = false
			a.mu.Unlock()
			a.update(func(e *State) {
				*e = State{Phase: "off", Notice: "No encuentro el portátil. ¿Está encendido, con la sesión abierta y en la misma red?"}
			})
			return
		}
		if a.isWanted() {
			time.Sleep(700 * time.Millisecond)
		}
	}
	a.update(func(e *State) { *e = State{Phase: "off"} })
}

func main() {
	flag.Parse()
	runtime.LockOSThread()
	os.MkdirAll(dataDir, 0o700)
	if f, err := os.Create(filepath.Join(dataDir, map[bool]string{false: "puente.log", true: "tests.log"}[hiddenMode])); err == nil {
		log.SetOutput(f)
	}
	if !hiddenMode && alreadyOpen() {
		return
	}
	a := app
	a.input = newInput()
	if !clipOnly {
		serveWeb()
	}
	if runSeconds > 0 {
		a.Connect()
		time.AfterFunc(time.Duration(runSeconds)*time.Second, func() {
			a.Disconnect()
			time.Sleep(1500 * time.Millisecond)
			os.Exit(0)
		})
	}
	runWindows()
	a.Disconnect()
	time.Sleep(150 * time.Millisecond)
}
