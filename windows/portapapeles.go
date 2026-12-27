package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/json"
	"image"
	"image/draw"
	"image/png"
	"log"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode/utf16"
	"unsafe"

	"golang.org/x/sys/windows"
)

// Un solo portapapeles para los dos equipos. Va por su propia conexión: una foto grande no frena el ratón.
// El formato de los mensajes está en ../arch/portapapeles.cpp

const topeCopia = 100 << 20

type parte struct {
	Tipo   string `json:"tipo"`
	Nombre string `json:"nombre"`
	Largo  int    `json:"largo"`
	datos  []byte
}

type copia struct {
	Secreto bool     `json:"secreto"`
	Partes  []*parte `json:"partes"`
}

var (
	shell32       = windows.NewLazySystemDLL("shell32.dll")
	pOpenClip     = user32.NewProc("OpenClipboard")
	pCloseClip    = user32.NewProc("CloseClipboard")
	pEmptyClip    = user32.NewProc("EmptyClipboard")
	pGetClip      = user32.NewProc("GetClipboardData")
	pSetClip      = user32.NewProc("SetClipboardData")
	pHayClip      = user32.NewProc("IsClipboardFormatAvailable")
	pRegClip      = user32.NewProc("RegisterClipboardFormatW")
	pOirClip      = user32.NewProc("AddClipboardFormatListener")
	pGlobalAlloc  = kernel32.NewProc("GlobalAlloc")
	pGlobalLock   = kernel32.NewProc("GlobalLock")
	pGlobalUnlock = kernel32.NewProc("GlobalUnlock")
	pGlobalSize   = kernel32.NewProc("GlobalSize")
	pGlobalFree   = kernel32.NewProc("GlobalFree")
	pDragQuery    = shell32.NewProc("DragQueryFileW")
	pCopiarMem    = kernel32.NewProc("RtlMoveMemory")
)

var clip struct {
	sync.Mutex
	sale   chan []byte // hacia Arch; nil si no hay conexión
	ultimo [32]byte    // huella de lo último que ha pasado, para que no rebote
}

func formato(n string) uintptr { f, _, _ := pRegClip.Call(ptr(n)); return f }

func hayClip(f uintptr) bool { r, _, _ := pHayClip.Call(f); return r != 0 }

func abrirClip() bool {
	for range 10 { // otro programa puede tenerlo abierto un instante
		if r, _, _ := pOpenClip.Call(control.hwnd); r != 0 {
			return true
		}
		time.Sleep(8 * time.Millisecond)
	}
	return false
}

func leerClip(f uintptr) []byte {
	h, _, _ := pGetClip.Call(f)
	if h == 0 {
		return nil
	}
	n, _, _ := pGlobalSize.Call(h)
	p, _, _ := pGlobalLock.Call(h)
	if p == 0 || n == 0 || n > topeCopia {
		return nil
	}
	defer pGlobalUnlock.Call(h)
	b := make([]byte, n)
	pCopiarMem.Call(uintptr(unsafe.Pointer(&b[0])), p, n)
	return b
}

func ponerClip(f uintptr, b []byte) {
	if len(b) == 0 {
		return
	}
	h, _, _ := pGlobalAlloc.Call(2, uintptr(len(b)))
	if h == 0 {
		return
	}
	p, _, _ := pGlobalLock.Call(h)
	pCopiarMem.Call(p, uintptr(unsafe.Pointer(&b[0])), uintptr(len(b)))
	pGlobalUnlock.Call(h)
	if r, _, e := pSetClip.Call(f, h); r == 0 {
		log.Print("portapapeles: ", e)
		pGlobalFree.Call(h)
	}
}

func deU16(b []byte) string {
	u := make([]uint16, 0, len(b)/2)
	for i := 0; i+1 < len(b); i += 2 {
		c := binary.LittleEndian.Uint16(b[i:])
		if c == 0 {
			break
		}
		u = append(u, c)
	}
	return string(utf16.Decode(u))
}

func aU16(s string) (b []byte) {
	for _, c := range append(utf16.Encode([]rune(s)), 0) {
		b = binary.LittleEndian.AppendUint16(b, c)
	}
	return
}

// alCopiar (hilo de las ventanas): algo ha cambiado en el portapapeles de Windows.
func alCopiar() {
	clip.Lock()
	sale := clip.sale
	clip.Unlock()
	if sale == nil || !abrirClip() {
		return
	}
	c := copia{Secreto: hayClip(formato("ExcludeClipboardContentFromMonitorProcessing")) || hayClip(formato("Clipboard Viewer Ignore"))}
	var archivos []string
	var dib []byte
	switch {
	case hayClip(formato("TahoePuente")): // lo ha puesto Arch
	case hayClip(15): // archivos
		h, _, _ := pGetClip.Call(15)
		n, _, _ := pDragQuery.Call(h, 0xFFFFFFFF, 0, 0)
		for i := range n {
			k, _, _ := pDragQuery.Call(h, i, 0, 0)
			u := make([]uint16, k+1)
			pDragQuery.Call(h, i, uintptr(unsafe.Pointer(&u[0])), k+1)
			archivos = append(archivos, windows.UTF16ToString(u))
		}
	case hayClip(13):
		if t := deU16(leerClip(13)); t != "" {
			c.Partes = append(c.Partes, &parte{Tipo: "texto", datos: []byte(strings.ReplaceAll(t, "\r\n", "\n"))})
			if h := trozoHTML(leerClip(formato("HTML Format"))); h != nil {
				c.Partes = append(c.Partes, &parte{Tipo: "html", datos: h})
			}
		}
	case hayClip(formato("PNG")):
		b := leerClip(formato("PNG"))
		if i := bytes.LastIndex(b, []byte("IEND")); i > 0 && len(b) >= i+8 {
			c.Partes = append(c.Partes, &parte{Tipo: "png", datos: b[:i+8]}) // Windows redondea el tamaño
		}
	case hayClip(8):
		dib = leerClip(8)
	}
	pCloseClip.Call()
	go func() { // leer archivos y comprimir puede tardar: fuera del hilo de las ventanas
		total := int64(0)
		for _, a := range archivos {
			i, err := os.Stat(a)
			if err != nil || !i.Mode().IsRegular() || total+i.Size() > topeCopia {
				return
			}
			total += i.Size()
		}
		for _, a := range archivos {
			b, err := os.ReadFile(a)
			if err != nil {
				return
			}
			c.Partes = append(c.Partes, &parte{Tipo: "archivo", Nombre: filepath.Base(a), datos: b})
		}
		if i := deDIB(dib); i != nil {
			var b bytes.Buffer
			(&png.Encoder{CompressionLevel: png.BestSpeed}).Encode(&b, i)
			c.Partes = append(c.Partes, &parte{Tipo: "png", datos: b.Bytes()})
		}
		if len(c.Partes) == 0 || !c.nueva() {
			return
		}
		select {
		case sale <- c.juntar():
		case <-time.After(20 * time.Second):
		}
	}()
}

// nueva apunta la huella y dice si es distinta de lo último que ha pasado.
func (c *copia) nueva() bool {
	h := sha256.New()
	for _, p := range c.Partes {
		h.Write([]byte(p.Tipo))
		h.Write(p.datos)
	}
	clip.Lock()
	defer clip.Unlock()
	s := [32]byte(h.Sum(nil))
	if s == clip.ultimo {
		return false
	}
	clip.ultimo = s
	return true
}

func (c *copia) juntar() []byte {
	for _, p := range c.Partes {
		p.Largo = len(p.datos)
	}
	j, _ := json.Marshal(c)
	b := append(binary.LittleEndian.AppendUint32(nil, uint32(len(j))), j...)
	for _, p := range c.Partes {
		b = append(b, p.datos...)
	}
	return b
}

func separar(d []byte) *copia {
	if len(d) < 4 {
		return nil
	}
	n := int(binary.LittleEndian.Uint32(d))
	c := &copia{}
	if d = d[4:]; n > len(d) || json.Unmarshal(d[:n], c) != nil {
		return nil
	}
	d = d[n:]
	for _, p := range c.Partes {
		if p.Largo < 0 || p.Largo > len(d) {
			return nil
		}
		p.datos, d = d[:p.Largo], d[p.Largo:]
	}
	return c
}

// recibir pone en Windows lo copiado en Arch.
func (c *copia) recibir() {
	c.nueva()
	type dato struct {
		f uintptr
		b []byte
	}
	var l []dato
	var rutas []string
	base := filepath.Join(carpeta, "portapapeles")
	if v, err := os.ReadDir(base); err == nil { // lo de hace más de un día se borra
		for _, e := range v {
			if i, err := e.Info(); err == nil && time.Since(i.ModTime()) > 24*time.Hour {
				os.RemoveAll(filepath.Join(base, e.Name()))
			}
		}
	}
	aqui := filepath.Join(base, strconv.FormatInt(time.Now().UnixMilli(), 10))
	for _, p := range c.Partes {
		switch p.Tipo {
		case "texto":
			l = append(l, dato{13, aU16(strings.ReplaceAll(strings.ReplaceAll(string(p.datos), "\r\n", "\n"), "\n", "\r\n"))})
		case "html":
			l = append(l, dato{formato("HTML Format"), envolverHTML(p.datos)})
		case "png":
			l = append(l, dato{formato("PNG"), p.datos})
			if i, err := png.Decode(bytes.NewReader(p.datos)); err == nil {
				l = append(l, dato{8, aDIB(i)})
			}
		case "archivo":
			n := nombreValido(p.Nombre)
			os.MkdirAll(aqui, 0o700)
			if r := filepath.Join(aqui, n); n != "" && os.WriteFile(r, p.datos, 0o600) == nil {
				rutas = append(rutas, r)
			}
		}
	}
	if len(rutas) > 0 {
		b := make([]byte, 20) // DROPFILES
		b[0], b[16] = 20, 1
		for _, r := range rutas {
			b = append(b, aU16(r)...)
		}
		l = append(l, dato{15, append(b, 0, 0)})
	}
	if len(l) == 0 {
		return
	}
	enUI(func() {
		if !abrirClip() {
			return
		}
		defer pCloseClip.Call()
		pEmptyClip.Call()
		ponerClip(formato("TahoePuente"), []byte{1})
		if c.Secreto { // que no quede en el historial (Win+V) ni en la nube
			ponerClip(formato("ExcludeClipboardContentFromMonitorProcessing"), []byte{1})
			ponerClip(formato("CanIncludeInClipboardHistory"), make([]byte, 4))
			ponerClip(formato("CanUploadToCloudClipboard"), make([]byte, 4))
		}
		for _, d := range l {
			ponerClip(d.f, d.b)
		}
	})
}

// nombreValido quita lo que Windows no admite en un nombre y cualquier intento de salir de la carpeta.
func nombreValido(n string) string {
	n = strings.Map(func(r rune) rune {
		if r < 32 || strings.ContainsRune(`<>:"/\|?*`, r) {
			return '_'
		}
		return r
	}, n)
	return strings.TrimRight(n, ". ")
}

func trozoHTML(b []byte) []byte {
	i, f := bytes.Index(b, []byte("<!--StartFragment-->")), bytes.Index(b, []byte("<!--EndFragment-->"))
	if i < 0 || f < i {
		return nil
	}
	return append([]byte(`<meta charset="utf-8">`), b[i+20:f]...)
}

func envolverHTML(h []byte) []byte {
	const c = "Version:0.9\r\nStartHTML:%A\r\nEndHTML:%B\r\nStartFragment:%C\r\nEndFragment:%D\r\n"
	a, z := "<html><body><!--StartFragment-->", "<!--EndFragment--></body></html>"
	n := len(c) + 4*8
	f := func(v int) string { s := strconv.Itoa(v); return strings.Repeat("0", 10-len(s)) + s }
	s := strings.NewReplacer("%A", f(n), "%B", f(n+len(a)+len(h)+len(z)), "%C", f(n+len(a)), "%D", f(n+len(a)+len(h))).Replace(c)
	return append([]byte(s+a+string(h)+z), 0)
}

// deDIB: mapa de bits de Windows de 24 o 32 bits, como los que dejan las capturas.
func deDIB(b []byte) image.Image {
	if len(b) < 40 {
		return nil
	}
	le := binary.LittleEndian
	cab, w, h, bits, comp, col := int(le.Uint32(b)), int(int32(le.Uint32(b[4:]))), int(int32(le.Uint32(b[8:]))), int(le.Uint16(b[14:])), le.Uint32(b[16:]), int(le.Uint32(b[32:]))
	alReves := h > 0
	if h < 0 {
		h = -h
	}
	if w <= 0 || h == 0 || w > 32768 || h > 32768 || (bits != 24 && bits != 32) || (comp != 0 && comp != 3) || col > 256 || cab < 40 || cab > 200 {
		log.Printf("portapapeles: imagen de %d bits sin traducir", bits)
		return nil
	}
	o := cab + col*4
	if comp == 3 && cab == 40 {
		o += 12
	}
	paso, k := (w*bits+31)/32*4, bits/8
	if o+paso*h > len(b) {
		return nil
	}
	m := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := range h {
		f := y
		if alReves {
			f = h - 1 - y
		}
		s, d := b[o+f*paso:], m.Pix[y*m.Stride:]
		for x := range w {
			d[x*4], d[x*4+1], d[x*4+2], d[x*4+3] = s[x*k+2], s[x*k+1], s[x*k], 255
		}
	}
	return m
}

func aDIB(i image.Image) []byte {
	r := i.Bounds()
	w, h := r.Dx(), r.Dy()
	m := image.NewRGBA(image.Rect(0, 0, w, h))
	draw.Draw(m, m.Bounds(), image.White, image.Point{}, draw.Src) // sin transparencia: sobre blanco
	draw.Draw(m, m.Bounds(), i, r.Min, draw.Over)
	paso := (w*3 + 3) &^ 3
	b := make([]byte, 40+paso*h)
	le := binary.LittleEndian
	le.PutUint32(b, 40)
	le.PutUint32(b[4:], uint32(w))
	le.PutUint32(b[8:], uint32(h))
	le.PutUint16(b[12:], 1)
	le.PutUint16(b[14:], 24)
	le.PutUint32(b[20:], uint32(paso*h))
	for y := range h {
		s, d := m.Pix[y*m.Stride:], b[40+(h-1-y)*paso:]
		for x := range w {
			d[x*3], d[x*3+1], d[x*3+2] = s[x*4+2], s[x*4+1], s[x*4]
		}
	}
	return b
}

// compartirPortapapeles dura lo que la conexión principal; si se corta sola, se rehace.
func compartirPortapapeles(c *Conexion) {
	for !c.cerrada() {
		ultima.Lock()
		dir := ultima.dir
		ultima.Unlock()
		if t, err := marcar(dir, 2*time.Second); err == nil {
			t.Write(mensaje('L', nil))
			sale, fin := make(chan []byte), make(chan struct{})
			clip.Lock()
			clip.sale = sale
			clip.Unlock()
			enUI(alCopiar) // lo que ya estuviera copiado
			go func() {
				for {
					select {
					case <-fin:
						return
					case <-c.fuera:
						t.Close()
						return
					case d := <-sale:
						if _, err := t.Write(mensaje('p', d)); err != nil {
							t.Close()
						}
					}
				}
			}()
			for {
				k, d, err := leerMensaje(t)
				if err != nil {
					break
				}
				if k == 'p' {
					if v := separar(d); v != nil {
						v.recibir()
					}
				}
			}
			clip.Lock()
			clip.sale = nil
			clip.Unlock()
			close(fin)
			t.Close()
		}
		time.Sleep(500 * time.Millisecond)
	}
}
