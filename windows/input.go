package main

import (
	"encoding/binary"
	"log"
	"runtime"
	"sync"
	"syscall"
	"time"
	"unsafe"
)

// Input grabs the keyboard and mouse while working on the laptop.
// Pressing both Ctrl keys together returns them to Windows, and again sends them back to Arch.
type Input struct {
	mu      sync.Mutex
	conn    *Conn
	active  bool
	keys    map[uint16]bool // held down on Arch
	buttons map[uint16]bool
	lctrl   bool
	rctrl   bool
	center  point
}

type point struct{ X, Y int32 }

type keyLL struct {
	VK, Scan, Flags, Time uint32
	Extra                 uintptr
}

type mouseLL struct {
	Pt                  point
	Data, Flags, Time   uint32
	Extra               uintptr
}

var evdevExt = map[uint32]uint16{0x1C: 96, 0x1D: 97, 0x35: 98, 0x37: 99, 0x38: 100, 0x47: 102, 0x48: 103, 0x49: 104, 0x4B: 105, 0x4D: 106, 0x4F: 107,
	0x50: 108, 0x51: 109, 0x52: 110, 0x53: 111, 0x5B: 125, 0x5C: 126, 0x5D: 127, 0x36: 54, 0x45: 69, 0x46: 119,
	0x10: 165, 0x19: 163, 0x20: 113, 0x21: 140, 0x22: 164, 0x24: 166, 0x2E: 114, 0x30: 115}
var evdevVK = map[uint32]uint16{0x13: 119, 0x90: 69, 0x2C: 99, 0xAD: 113, 0xAE: 114, 0xAF: 115, 0xB0: 163, 0xB1: 165, 0xB2: 166, 0xB3: 164}

// toEvdev translates physical key positions: keyboard layout (ñ, accents) is handled by Arch.
func toEvdev(vk, scan uint32, ext bool) uint16 {
	if c, ok := evdevVK[vk]; ok {
		return c
	}
	if ext {
		return evdevExt[scan]
	}
	if scan >= 1 && scan <= 0x58 {
		return uint16(scan)
	}
	return 0
}

func newInput() *Input {
	return &Input{keys: map[uint16]bool{}, buttons: map[uint16]bool{}}
}

var (
	pSetHook       = user32.NewProc("SetWindowsHookExW")
	pUnhook        = user32.NewProc("UnhookWindowsHookEx")
	pNextHook      = user32.NewProc("CallNextHookEx")
	pGetCursor     = user32.NewProc("GetCursorPos")
	pSetCursor     = user32.NewProc("SetCursorPos")
	pInputDesk     = user32.NewProc("OpenInputDesktop")
	pCloseDesk     = user32.NewProc("CloseDesktop")
	pPostThread    = user32.NewProc("PostThreadMessageW")
	pCurrentThread = kernel32.NewProc("GetCurrentThreadId")
)

var (
	inputThread uintptr
	cbKey       = syscall.NewCallback(func(n int32, w uintptr, l *keyLL) uintptr {
		if n >= 0 && app.input.onKey(l) {
			return 1
		}
		r, _, _ := pNextHook.Call(0, uintptr(n), w, uintptr(unsafe.Pointer(l)))
		return r
	})
	cbMouse = syscall.NewCallback(func(n int32, w uintptr, l *mouseLL) uintptr {
		if n >= 0 && app.input.onMouse(uint32(w), l) {
			return 1
		}
		r, _, _ := pNextHook.Call(0, uintptr(n), w, uintptr(unsafe.Pointer(l)))
		return r
	})
)

func (m *Input) Start(c *Conn, mons []Monitor) {
	m.mu.Lock()
	m.conn = c
	m.center = point{int32(mons[0].X + mons[0].W/2), int32(mons[0].Y + mons[0].H/2)}
	m.mu.Unlock()
	done := make(chan uintptr)
	go func() { // on its own thread: a busy window must not delay the mouse
		runtime.LockOSThread()
		defer runtime.UnlockOSThread()
		h, _, _ := pCurrentThread.Call()
		k, _, e1 := pSetHook.Call(13, cbKey, 0, 0)
		r, _, e2 := pSetHook.Call(14, cbMouse, 0, 0)
		if k == 0 || r == 0 {
			log.Print("hooks: ", e1, e2)
		}
		var g msg
		pPeek.Call(uintptr(unsafe.Pointer(&g)), 0, 0, 0, 0) // creates the thread's message queue
		done <- h
		for {
			if v, _, _ := pGetMessage.Call(uintptr(unsafe.Pointer(&g)), 0, 0, 0); int32(v) <= 0 {
				break
			}
		}
		pUnhook.Call(k)
		pUnhook.Call(r)
	}()
	inputThread = <-done
	m.Switch(true)
	go m.watch(c)
}

func (m *Input) Stop() {
	m.mu.Lock()
	had := m.conn != nil
	m.conn = nil
	m.active = false
	clear(m.keys)
	clear(m.buttons)
	m.mu.Unlock()
	if had {
		pPostThread.Call(inputThread, 0x12, 0, 0) // WM_QUIT
	}
}

// watch releases control if Windows locks (Win+L) or shows a UAC prompt: keys don't arrive there.
func (m *Input) watch(c *Conn) {
	for {
		time.Sleep(300 * time.Millisecond)
		m.mu.Lock()
		same, act := m.conn == c, m.active
		m.mu.Unlock()
		if !same {
			return
		}
		if !act {
			continue
		}
		if d, _, _ := pInputDesk.Call(0, 0, 1); d == 0 {
			m.Switch(false)
		} else {
			pCloseDesk.Call(d)
		}
	}
}

// Switch routes keyboard and mouse to the laptop or returns them to Windows.
func (m *Input) Switch(toArch bool) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.switchLocked(toArch)
}

func (m *Input) switchLocked(toArch bool) {
	if m.conn == nil || m.active == toArch {
		return
	}
	m.active = toArch
	if !toArch {
		for c := range m.keys {
			m.conn.Send('K', keyMsg(c, false))
		}
		for c := range m.buttons {
			m.conn.Send('B', keyMsg(c, false))
		}
		clear(m.keys)
		clear(m.buttons)
	}
	m.conn.Send('T', boolByte(toArch)) // Arch moves the pointer to where it is visible
	center := m.center
	onUI(func() {
		showScreens(toArch)
		if toArch {
			pSetCursor.Call(uintptr(center.X), uintptr(center.Y))
		}
	})
	go app.update(func(e *State) { e.OnArch = toArch })
}

// hideCursor nudges the Windows cursor by one pixel: the page only hides it once the mouse moves over it, and on connect there was no page yet.
func (m *Input) hideCursor() {
	m.mu.Lock()
	defer m.mu.Unlock()
	if !m.active {
		return
	}
	var p point
	pGetCursor.Call(uintptr(unsafe.Pointer(&p)))
	x := m.center.X
	if p.X == x {
		x++
	}
	pSetCursor.Call(uintptr(x), uintptr(m.center.Y))
}

func keyMsg(c uint16, down bool) []byte {
	return append(binary.LittleEndian.AppendUint16(nil, c), boolByte(down)...)
}

func boolByte(on bool) []byte {
	if on {
		return []byte{1}
	}
	return []byte{0}
}

func (m *Input) onKey(l *keyLL) bool {
	if l.Scan == 0x21D {
		return m.onArch() // the synthetic Ctrl that Windows adds for AltGr
	}
	ext, down := l.Flags&1 != 0, l.Flags&0x80 == 0
	c := toEvdev(l.VK, l.Scan&0xff, ext)
	m.mu.Lock()
	defer m.mu.Unlock()
	switch c {
	case 29:
		m.lctrl = down
	case 97:
		m.rctrl = down
	}
	if down && (c == 29 || c == 97) && m.lctrl && m.rctrl {
		m.switchLocked(!m.active)
		return true
	}
	if !down {
		if !m.keys[c] { // was pressed while on Windows: let Windows see it released
			return false
		}
		delete(m.keys, c)
		m.conn.Send('K', keyMsg(c, false))
		return true
	}
	if !m.active {
		return false
	}
	if c != 0 && !m.keys[c] { // key repeat is handled by Arch
		m.keys[c] = true
		m.conn.Send('K', keyMsg(c, true))
	}
	return true
}

func (m *Input) onArch() bool { m.mu.Lock(); defer m.mu.Unlock(); return m.active }

func (m *Input) onMouse(w uint32, l *mouseLL) bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	btn, down := uint16(0), false
	switch w {
	case 0x201, 0x202:
		btn, down = 272, w == 0x201
	case 0x204, 0x205:
		btn, down = 273, w == 0x204
	case 0x207, 0x208:
		btn, down = 274, w == 0x207
	case 0x20B, 0x20C:
		btn, down = 274+uint16(l.Data>>16), w == 0x20B
	}
	if btn != 0 && !down {
		if !m.buttons[btn] {
			return false
		}
		delete(m.buttons, btn)
		m.conn.Send('B', keyMsg(btn, false))
		return true
	}
	if !m.active {
		return false
	}
	switch {
	case w == 0x200:
		// The Windows cursor stays still; the delta is how far it moved, with the user's pointer speed already applied
		var p point
		pGetCursor.Call(uintptr(unsafe.Pointer(&p)))
		if dx, dy := int(l.Pt.X-p.X), int(l.Pt.Y-p.Y); dx != 0 || dy != 0 {
			m.conn.Move(dx, dy)
		}
	case btn != 0:
		m.buttons[btn] = true
		m.conn.Send('B', keyMsg(btn, true))
	case w == 0x20A, w == 0x20E:
		var b [4]byte
		i := 0
		if w == 0x20E {
			i = 2
		}
		binary.LittleEndian.PutUint16(b[i:], uint16(l.Data>>16))
		m.conn.Send('W', b[:])
	}
	return true
}
