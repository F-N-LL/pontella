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

// Mando se queda con el teclado y el ratón mientras se trabaja en el portátil.
// Las dos teclas Ctrl a la vez los devuelven a Windows, y otra vez los devuelven a Arch.
type Mando struct {
	mu      sync.Mutex
	con     *Conexion
	activo  bool
	teclas  map[uint16]bool // pulsadas en Arch
	botones map[uint16]bool
	ctrlI   bool
	ctrlD   bool
	centro  punto
}

type punto struct{ X, Y int32 }

type teclaLL struct {
	VK, Scan, Flags, Tiempo uint32
	Extra                   uintptr
}

type ratonLL struct {
	Pt                   punto
	Datos, Flags, Tiempo uint32
	Extra                uintptr
}

var evdevExt = map[uint32]uint16{0x1C: 96, 0x1D: 97, 0x35: 98, 0x37: 99, 0x38: 100, 0x47: 102, 0x48: 103, 0x49: 104, 0x4B: 105, 0x4D: 106, 0x4F: 107,
	0x50: 108, 0x51: 109, 0x52: 110, 0x53: 111, 0x5B: 125, 0x5C: 126, 0x5D: 127, 0x36: 54, 0x45: 69, 0x46: 119,
	0x10: 165, 0x19: 163, 0x20: 113, 0x21: 140, 0x22: 164, 0x24: 166, 0x2E: 114, 0x30: 115}
var evdevVK = map[uint32]uint16{0x13: 119, 0x90: 69, 0x2C: 99, 0xAD: 113, 0xAE: 114, 0xAF: 115, 0xB0: 163, 0xB1: 165, 0xB2: 166, 0xB3: 164}

// aEvdev traduce la posición física de la tecla: la distribución (la ñ, los acentos) la pone Arch.
func aEvdev(vk, scan uint32, ext bool) uint16 {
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

func nuevoMando() *Mando {
	return &Mando{teclas: map[uint16]bool{}, botones: map[uint16]bool{}}
}

var (
	pSetHook    = user32.NewProc("SetWindowsHookExW")
	pUnhook     = user32.NewProc("UnhookWindowsHookEx")
	pNextHook   = user32.NewProc("CallNextHookEx")
	pGetCursor  = user32.NewProc("GetCursorPos")
	pSetCursor  = user32.NewProc("SetCursorPos")
	pInputDesk  = user32.NewProc("OpenInputDesktop")
	pCloseDesk  = user32.NewProc("CloseDesktop")
	pPostThread = user32.NewProc("PostThreadMessageW")
	pHiloActual = kernel32.NewProc("GetCurrentThreadId")
)

var (
	hiloMando uintptr
	cbTecla   = syscall.NewCallback(func(n int32, w uintptr, l *teclaLL) uintptr {
		if n >= 0 && app.mando.tecla(l) {
			return 1
		}
		r, _, _ := pNextHook.Call(0, uintptr(n), w, uintptr(unsafe.Pointer(l)))
		return r
	})
	cbRaton = syscall.NewCallback(func(n int32, w uintptr, l *ratonLL) uintptr {
		if n >= 0 && app.mando.raton(uint32(w), l) {
			return 1
		}
		r, _, _ := pNextHook.Call(0, uintptr(n), w, uintptr(unsafe.Pointer(l)))
		return r
	})
)

func (m *Mando) Empezar(c *Conexion, mons []Monitor) {
	m.mu.Lock()
	m.con = c
	m.centro = punto{int32(mons[0].X + mons[0].W/2), int32(mons[0].Y + mons[0].H/2)}
	m.mu.Unlock()
	listo := make(chan uintptr)
	go func() { // en un hilo propio: que una ventana ocupada no retrase el ratón
		runtime.LockOSThread()
		defer runtime.UnlockOSThread()
		h, _, _ := pHiloActual.Call()
		k, _, e1 := pSetHook.Call(13, cbTecla, 0, 0)
		r, _, e2 := pSetHook.Call(14, cbRaton, 0, 0)
		if k == 0 || r == 0 {
			log.Print("ganchos: ", e1, e2)
		}
		var g msg
		pPeek.Call(uintptr(unsafe.Pointer(&g)), 0, 0, 0, 0) // crea la cola de mensajes del hilo
		listo <- h
		for {
			if v, _, _ := pGetMessage.Call(uintptr(unsafe.Pointer(&g)), 0, 0, 0); int32(v) <= 0 {
				break
			}
		}
		pUnhook.Call(k)
		pUnhook.Call(r)
	}()
	hiloMando = <-listo
	m.Cambiar(true)
	go m.vigilar(c)
}

func (m *Mando) Terminar() {
	m.mu.Lock()
	hay := m.con != nil
	m.con = nil
	m.activo = false
	clear(m.teclas)
	clear(m.botones)
	m.mu.Unlock()
	if hay {
		pPostThread.Call(hiloMando, 0x12, 0, 0) // WM_QUIT
	}
}

// vigilar suelta el mando si Windows se bloquea (Win+L) o pide permiso de administrador: ahí no llegan las teclas.
func (m *Mando) vigilar(c *Conexion) {
	for {
		time.Sleep(300 * time.Millisecond)
		m.mu.Lock()
		sigue, act := m.con == c, m.activo
		m.mu.Unlock()
		if !sigue {
			return
		}
		if !act {
			continue
		}
		if d, _, _ := pInputDesk.Call(0, 0, 1); d == 0 {
			m.Cambiar(false)
		} else {
			pCloseDesk.Call(d)
		}
	}
}

// Cambiar lleva el teclado y el ratón al portátil o los devuelve a Windows.
func (m *Mando) Cambiar(aArch bool) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.cambiar(aArch)
}

func (m *Mando) cambiar(aArch bool) {
	if m.con == nil || m.activo == aArch {
		return
	}
	m.activo = aArch
	if !aArch {
		for c := range m.teclas {
			m.con.Enviar('K', pulsa(c, false))
		}
		for c := range m.botones {
			m.con.Enviar('B', pulsa(c, false))
		}
		clear(m.teclas)
		clear(m.botones)
	}
	m.con.Enviar('T', octeto(aArch)) // Arch lleva el puntero a donde se ve
	centro := m.centro
	enUI(func() {
		mostrarPantallas(aArch)
		if aArch {
			pSetCursor.Call(uintptr(centro.X), uintptr(centro.Y))
		}
	})
	go app.cambiar(func(e *Estado) { e.EnArch = aArch })
}

// esconder mueve un píxel la flecha de Windows: la página solo la quita cuando el ratón se mueve sobre ella, y al conectar aún no había página.
func (m *Mando) esconder() {
	m.mu.Lock()
	defer m.mu.Unlock()
	if !m.activo {
		return
	}
	var p punto
	pGetCursor.Call(uintptr(unsafe.Pointer(&p)))
	x := m.centro.X
	if p.X == x {
		x++
	}
	pSetCursor.Call(uintptr(x), uintptr(m.centro.Y))
}

func pulsa(c uint16, si bool) []byte {
	return append(binary.LittleEndian.AppendUint16(nil, c), octeto(si)...)
}

func octeto(si bool) []byte {
	if si {
		return []byte{1}
	}
	return []byte{0}
}

func (m *Mando) tecla(l *teclaLL) bool {
	if l.Scan == 0x21D {
		return m.enArch() // el Ctrl de mentira que Windows añade a AltGr
	}
	ext, si := l.Flags&1 != 0, l.Flags&0x80 == 0
	c := aEvdev(l.VK, l.Scan&0xff, ext)
	m.mu.Lock()
	defer m.mu.Unlock()
	switch c {
	case 29:
		m.ctrlI = si
	case 97:
		m.ctrlD = si
	}
	if si && (c == 29 || c == 97) && m.ctrlI && m.ctrlD {
		m.cambiar(!m.activo)
		return true
	}
	if !si {
		if !m.teclas[c] { // se pulsó estando en Windows: que Windows vea cómo se suelta
			return false
		}
		delete(m.teclas, c)
		m.con.Enviar('K', pulsa(c, false))
		return true
	}
	if !m.activo {
		return false
	}
	if c != 0 && !m.teclas[c] { // las repeticiones las hace Arch
		m.teclas[c] = true
		m.con.Enviar('K', pulsa(c, true))
	}
	return true
}

func (m *Mando) enArch() bool { m.mu.Lock(); defer m.mu.Unlock(); return m.activo }

func (m *Mando) raton(w uint32, l *ratonLL) bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	boton, si := uint16(0), false
	switch w {
	case 0x201, 0x202:
		boton, si = 272, w == 0x201
	case 0x204, 0x205:
		boton, si = 273, w == 0x204
	case 0x207, 0x208:
		boton, si = 274, w == 0x207
	case 0x20B, 0x20C:
		boton, si = 274+uint16(l.Datos>>16), w == 0x20B
	}
	if boton != 0 && !si {
		if !m.botones[boton] {
			return false
		}
		delete(m.botones, boton)
		m.con.Enviar('B', pulsa(boton, false))
		return true
	}
	if !m.activo {
		return false
	}
	switch {
	case w == 0x200:
		// El cursor de Windows está quieto; la diferencia es lo que se ha movido, con la velocidad que ya tenía puesta
		var p punto
		pGetCursor.Call(uintptr(unsafe.Pointer(&p)))
		if dx, dy := int(l.Pt.X-p.X), int(l.Pt.Y-p.Y); dx != 0 || dy != 0 {
			m.con.Mover(dx, dy)
		}
	case boton != 0:
		m.botones[boton] = true
		m.con.Enviar('B', pulsa(boton, true))
	case w == 0x20A, w == 0x20E:
		var b [4]byte
		i := 0
		if w == 0x20E {
			i = 2
		}
		binary.LittleEndian.PutUint16(b[i:], uint16(l.Datos>>16))
		m.con.Enviar('W', b[:])
	}
	return true
}
