package main

import (
	"fmt"
	"log"
	"os"
	"path/filepath"
	"sync"
	"syscall"
	"unsafe"

	"github.com/wailsapp/go-webview2/pkg/edge"
	"golang.org/x/sys/windows"
)

var (
	user32   = windows.NewLazySystemDLL("user32.dll")
	kernel32 = windows.NewLazySystemDLL("kernel32.dll")
	dwmapi   = windows.NewLazySystemDLL("dwmapi.dll")

	pGetMessage = user32.NewProc("GetMessageW")
	pPeek       = user32.NewProc("PeekMessageW")
	pTranslate  = user32.NewProc("TranslateMessage")
	pDispatch   = user32.NewProc("DispatchMessageW")
	pPost       = user32.NewProc("PostMessageW")
	pDefProc    = user32.NewProc("DefWindowProcW")
	pRegister   = user32.NewProc("RegisterClassExW")
	pCreate     = user32.NewProc("CreateWindowExW")
	pDestroy    = user32.NewProc("DestroyWindow")
	pShow       = user32.NewProc("ShowWindow")
	pSetPos     = user32.NewProc("SetWindowPos")
	pForeground = user32.NewProc("SetForegroundWindow")
	pFind       = user32.NewProc("FindWindowW")
	pQuit       = user32.NewProc("PostQuitMessage")
	pEnumMon    = user32.NewProc("EnumDisplayMonitors")
	pMonInfo    = user32.NewProc("GetMonitorInfoW")
	pDpiCtx     = user32.NewProc("SetProcessDpiAwarenessContext")
	pDpi        = user32.NewProc("GetDpiForSystem")
	pLoadImage  = user32.NewProc("LoadImageW")
	pLoadCursor = user32.NewProc("LoadCursorW")
	pDespierto  = kernel32.NewProc("SetThreadExecutionState")
	pDwmAttr    = dwmapi.NewProc("DwmSetWindowAttribute")
)

type msg struct {
	Hwnd           uintptr
	Message        uint32
	WParam, LParam uintptr
	Time           uint32
	Pt             punto
	_              uint32
}

type claseW struct {
	Size, Style        uint32
	Proc               uintptr
	ClsExtra, WndExtra int32
	Inst, Icon, Cursor uintptr
	Fondo              uintptr
	Menu, Nombre       *uint16
	IconSm             uintptr
}

// Monitor en píxeles, con el principal en 0,0
type Monitor struct {
	X int `json:"x"`
	Y int `json:"y"`
	W int `json:"w"`
	H int `json:"h"`
}

type ventana struct {
	hwnd uintptr
	web  *edge.Chromium
	mon  Monitor
}

const wmTarea = 0x8000 + 7

var (
	control   *ventana
	pantallas []*ventana
	tareas    struct {
		sync.Mutex
		l []func()
	}
	porHwnd = map[uintptr]*ventana{}
	yaVa    bool
)

func u16(s string) *uint16 { p, _ := windows.UTF16PtrFromString(s); return p }
func ptr(s string) uintptr { return uintptr(unsafe.Pointer(u16(s))) }
func neg(v int) uintptr    { return uintptr(int64(v)) }

// enUI ejecuta algo en el hilo de las ventanas.
func enUI(f func()) {
	tareas.Lock()
	tareas.l = append(tareas.l, f)
	tareas.Unlock()
	if control != nil {
		pPost.Call(control.hwnd, wmTarea, 0, 0)
	}
}

func hacerTareas() {
	for {
		tareas.Lock()
		if len(tareas.l) == 0 {
			tareas.Unlock()
			return
		}
		f := tareas.l[0]
		tareas.l = tareas.l[1:]
		tareas.Unlock()
		f()
	}
}

func yaAbierta() bool {
	h, _, _ := pFind.Call(ptr("PuenteControl"), 0)
	if h != 0 {
		pShow.Call(h, 9)
		pForeground.Call(h)
	}
	return h != 0
}

var cbMon = syscall.NewCallback(func(h, _, _ uintptr, l *[]Monitor) uintptr {
	var i struct {
		Size       uint32
		Mon, Libre [4]int32
		Flags      uint32
	}
	i.Size = uint32(unsafe.Sizeof(i))
	pMonInfo.Call(h, uintptr(unsafe.Pointer(&i)))
	m := Monitor{int(i.Mon[0]), int(i.Mon[1]), int(i.Mon[2] - i.Mon[0]), int(i.Mon[3] - i.Mon[1])}
	if i.Flags&1 != 0 {
		*l = append([]Monitor{m}, *l...)
	} else {
		*l = append(*l, m)
	}
	return 1
})

func monitores() []Monitor {
	l := new([]Monitor)
	pEnumMon.Call(0, 0, cbMon, uintptr(unsafe.Pointer(l)))
	return *l
}

func proc(h uintptr, m uint32, w, l uintptr) uintptr {
	v := porHwnd[h]
	switch m {
	case wmTarea:
		if yaVa {
			hacerTareas()
		}
		return 0
	case 0x031D: // WM_CLIPBOARDUPDATE
		alCopiar()
		return 0
	case 0x0005: // WM_SIZE
		if v != nil && v.web != nil && w != 1 {
			v.web.Resize()
		}
		return 0
	case 0x0010: // WM_CLOSE
		if v != nil && v == control {
			pQuit.Call(0)
		}
		return 0 // las pantallas solo se cierran desconectando
	}
	r, _, _ := pDefProc.Call(h, uintptr(m), w, l)
	return r
}

func crear(clase, titulo string, ex, estilo uint32, x, y, w, h int, url string) *ventana {
	hw, _, e := pCreate.Call(uintptr(ex), ptr(clase), ptr(titulo), uintptr(estilo), neg(x), neg(y), uintptr(w), uintptr(h), 0, 0, 0, 0)
	if hw == 0 {
		log.Print("ventana: ", e)
		return nil
	}
	if *copias {
		return &ventana{hwnd: hw}
	}
	v := &ventana{hwnd: hw, web: edge.NewChromium()}
	porHwnd[hw] = v
	v.web.SetErrorCallback(func(err error) { log.Print("webview: ", err) })
	v.web.DataPath = filepath.Join(carpeta, "web")
	v.web.AdditionalBrowserArgs = []string{"--disable-background-timer-throttling", "--disable-renderer-backgrounding", "--disable-backgrounding-occluded-windows",
		"--disable-features=CalculateNativeWinOcclusion,msSmartScreenProtection", "--autoplay-policy=no-user-gesture-required"}
	if *oculto {
		v.web.DataPath += "-pruebas"
		v.web.AdditionalBrowserArgs = append(v.web.AdditionalBrowserArgs, "--use-fake-device-for-media-stream")
	}
	v.web.SetPermission(edge.CoreWebView2PermissionKindCamera, edge.CoreWebView2PermissionStateAllow)
	v.web.SetPermission(edge.CoreWebView2PermissionKindMicrophone, edge.CoreWebView2PermissionStateAllow)
	v.web.Embed(hw)
	if s, err := v.web.GetSettings(); err == nil {
		s.PutAreDefaultContextMenusEnabled(false)
		s.PutIsStatusBarEnabled(false)
		s.PutIsZoomControlEnabled(false)
	}
	v.web.SetBackgroundColour(0, 0, 0, 255)
	v.web.Resize()
	v.web.Show() // se crea con la ventana aún escondida y, si no se dice, no pinta
	v.web.Navigate(url)
	return v
}

func abrirPantallas(mons []Monitor) {
	cerrarPantallas()
	for i, m := range mons {
		x, ex := m.X, uint32(0x80|0x8) // TOOLWINDOW: fuera de Alt+Tab; TOPMOST: por encima de la barra de tareas
		if *oculto {
			x, ex = m.X-30000, 0x80|0x08000000
		}
		v := crear("PuentePantalla", fmt.Sprintf("Puente %d", i+1), ex, 0x80000000|0x02000000, x, m.Y, m.W, m.H, fmt.Sprintf("%s/pantalla?n=%d&k=%s&mudo=%t", base, i, clave, *oculto))
		if v == nil {
			continue
		}
		v.mon = m
		pantallas = append(pantallas, v)
		if *oculto {
			pShow.Call(v.hwnd, 4)
		}
	}
	if app.mando.enArch() {
		mostrarPantallas(true)
	}
	pDespierto.Call(0x80000000 | 2 | 1)
}

func mostrarPantallas(si bool) {
	for _, v := range pantallas {
		if si {
			pSetPos.Call(v.hwnd, ^uintptr(0), neg(v.mon.X), neg(v.mon.Y), uintptr(v.mon.W), uintptr(v.mon.H), 0x40|0x10)
		} else {
			pShow.Call(v.hwnd, 0)
		}
	}
	if si && len(pantallas) > 0 {
		pForeground.Call(pantallas[0].hwnd)
	} else if control != nil && !si {
		pShow.Call(control.hwnd, 9)
		pForeground.Call(control.hwnd)
	}
}

func cerrarPantallas() {
	for _, v := range pantallas {
		v.web.Navigate("about:blank") // corta el vídeo y la cámara aunque el navegador tarde en cerrarse
		v.web.ShuttingDown()
		delete(porHwnd, v.hwnd)
		pDestroy.Call(v.hwnd)
	}
	pantallas = nil
	pDespierto.Call(0x80000000)
}

func ventanas() {
	pDpiCtx.Call(^uintptr(3)) // por monitor, v2
	flecha, _, _ := pLoadCursor.Call(0, 32512)
	exe, _ := os.Executable()
	icono, _, _ := pLoadImage.Call(0, ptr(filepath.Join(filepath.Dir(exe), "puente.ico")), 1, 0, 0, 0x10|0x40)
	cb := syscall.NewCallback(proc)
	for _, n := range []string{"PuenteControl", "PuentePantalla"} {
		c := claseW{Proc: cb, Nombre: u16(n), Icon: icono, IconSm: icono, Cursor: flecha}
		c.Size = uint32(unsafe.Sizeof(c))
		b, _, _ := windows.NewLazySystemDLL("gdi32.dll").NewProc("GetStockObject").Call(4)
		c.Fondo = b
		pRegister.Call(uintptr(unsafe.Pointer(&c)))
	}
	d, _, _ := pDpi.Call()
	w, h := 440*int(d)/96, 560*int(d)/96
	m := append(monitores(), Monitor{W: 1920, H: 1080})[0]
	x := m.X + (m.W-w)/2
	if *oculto {
		x -= 30000
	}
	control = crear("PuenteControl", "Puente", 0, 0x00CA0000, x, m.Y+(m.H-h)/2, w, h, base+"/control?k="+clave)
	if control == nil {
		return
	}
	si := uint32(1)
	pDwmAttr.Call(control.hwnd, 20, uintptr(unsafe.Pointer(&si)), 4)
	if *oculto {
		pShow.Call(control.hwnd, 4)
	} else {
		pShow.Call(control.hwnd, 1)
		pForeground.Call(control.hwnd)
	}
	pOirClip.Call(control.hwnd)
	yaVa = true
	hacerTareas()
	var g msg
	for {
		if r, _, _ := pGetMessage.Call(uintptr(unsafe.Pointer(&g)), 0, 0, 0); int32(r) <= 0 {
			return
		}
		pTranslate.Call(uintptr(unsafe.Pointer(&g)))
		pDispatch.Call(uintptr(unsafe.Pointer(&g)))
	}
}
