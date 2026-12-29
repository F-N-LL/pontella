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

// One shared clipboard for both computers. Uses its own connection: a large photo won't stall the mouse.
// Message format is in ../arch/clipboard.cpp

const maxClipSize = 100 << 20

// Wire JSON keys kept in Spanish for compatibility with the Arch side
type clipPart struct {
	Type string `json:"tipo"`
	Name string `json:"nombre"`
	Len  int    `json:"largo"`
	data []byte
}

type clipData struct {
	Secret bool        `json:"secreto"`
	Parts  []*clipPart `json:"partes"`
}

var (
	shell32       = windows.NewLazySystemDLL("shell32.dll")
	pOpenClip     = user32.NewProc("OpenClipboard")
	pCloseClip    = user32.NewProc("CloseClipboard")
	pEmptyClip    = user32.NewProc("EmptyClipboard")
	pGetClip      = user32.NewProc("GetClipboardData")
	pSetClip      = user32.NewProc("SetClipboardData")
	pHasClip      = user32.NewProc("IsClipboardFormatAvailable")
	pRegClip      = user32.NewProc("RegisterClipboardFormatW")
	pListenClip   = user32.NewProc("AddClipboardFormatListener")
	pGlobalAlloc  = kernel32.NewProc("GlobalAlloc")
	pGlobalLock   = kernel32.NewProc("GlobalLock")
	pGlobalUnlock = kernel32.NewProc("GlobalUnlock")
	pGlobalSize   = kernel32.NewProc("GlobalSize")
	pGlobalFree   = kernel32.NewProc("GlobalFree")
	pDragQuery    = shell32.NewProc("DragQueryFileW")
	pCopyMem      = kernel32.NewProc("RtlMoveMemory")
)

var clip struct {
	sync.Mutex
	out      chan []byte // toward Arch; nil if disconnected
	lastHash [32]byte    // hash of the last transfer, to prevent bounce-back
}

func clipFormat(n string) uintptr { f, _, _ := pRegClip.Call(ptr(n)); return f }

func hasClip(f uintptr) bool { r, _, _ := pHasClip.Call(f); return r != 0 }

func openClip() bool {
	for range 10 { // another program may hold it open for an instant
		if r, _, _ := pOpenClip.Call(controlWin.hwnd); r != 0 {
			return true
		}
		time.Sleep(8 * time.Millisecond)
	}
	return false
}

func readClip(f uintptr) []byte {
	h, _, _ := pGetClip.Call(f)
	if h == 0 {
		return nil
	}
	n, _, _ := pGlobalSize.Call(h)
	p, _, _ := pGlobalLock.Call(h)
	if p == 0 || n == 0 || n > maxClipSize {
		return nil
	}
	defer pGlobalUnlock.Call(h)
	b := make([]byte, n)
	pCopyMem.Call(uintptr(unsafe.Pointer(&b[0])), p, n)
	return b
}

func setClip(f uintptr, b []byte) {
	if len(b) == 0 {
		return
	}
	h, _, _ := pGlobalAlloc.Call(2, uintptr(len(b)))
	if h == 0 {
		return
	}
	p, _, _ := pGlobalLock.Call(h)
	pCopyMem.Call(p, uintptr(unsafe.Pointer(&b[0])), uintptr(len(b)))
	pGlobalUnlock.Call(h)
	if r, _, e := pSetClip.Call(f, h); r == 0 {
		log.Print("clipboard: ", e)
		pGlobalFree.Call(h)
	}
}

func fromUTF16(b []byte) string {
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

func toUTF16(s string) (b []byte) {
	for _, c := range append(utf16.Encode([]rune(s)), 0) {
		b = binary.LittleEndian.AppendUint16(b, c)
	}
	return
}

// onClipboardUpdate (window thread): something changed on the Windows clipboard.
func onClipboardUpdate() {
	clip.Lock()
	out := clip.out
	clip.Unlock()
	if out == nil || !openClip() {
		return
	}
	c := clipData{Secret: hasClip(clipFormat("ExcludeClipboardContentFromMonitorProcessing")) || hasClip(clipFormat("Clipboard Viewer Ignore"))}
	var files []string
	var dib []byte
	switch {
	case hasClip(clipFormat("TahoePuente")): // placed by Arch
	case hasClip(15): // files
		h, _, _ := pGetClip.Call(15)
		n, _, _ := pDragQuery.Call(h, 0xFFFFFFFF, 0, 0)
		for i := range n {
			k, _, _ := pDragQuery.Call(h, i, 0, 0)
			u := make([]uint16, k+1)
			pDragQuery.Call(h, i, uintptr(unsafe.Pointer(&u[0])), k+1)
			files = append(files, windows.UTF16ToString(u))
		}
	case hasClip(13):
		if t := fromUTF16(readClip(13)); t != "" {
			c.Parts = append(c.Parts, &clipPart{Type: "texto", data: []byte(strings.ReplaceAll(t, "\r\n", "\n"))})
			if h := extractHTML(readClip(clipFormat("HTML Format"))); h != nil {
				c.Parts = append(c.Parts, &clipPart{Type: "html", data: h})
			}
		}
	case hasClip(clipFormat("PNG")):
		b := readClip(clipFormat("PNG"))
		if i := bytes.LastIndex(b, []byte("IEND")); i > 0 && len(b) >= i+8 {
			c.Parts = append(c.Parts, &clipPart{Type: "png", data: b[:i+8]}) // Windows rounds the size
		}
	case hasClip(8):
		dib = readClip(8)
	}
	pCloseClip.Call()
	go func() { // reading files and compressing can take time: do it off the window thread
		total := int64(0)
		for _, a := range files {
			i, err := os.Stat(a)
			if err != nil || !i.Mode().IsRegular() || total+i.Size() > maxClipSize {
				return
			}
			total += i.Size()
		}
		for _, a := range files {
			b, err := os.ReadFile(a)
			if err != nil {
				return
			}
			c.Parts = append(c.Parts, &clipPart{Type: "archivo", Name: filepath.Base(a), data: b})
		}
		if i := fromDIB(dib); i != nil {
			var b bytes.Buffer
			(&png.Encoder{CompressionLevel: png.BestSpeed}).Encode(&b, i)
			c.Parts = append(c.Parts, &clipPart{Type: "png", data: b.Bytes()})
		}
		if len(c.Parts) == 0 || !c.isNew() {
			return
		}
		select {
		case out <- c.pack():
		case <-time.After(20 * time.Second):
		}
	}()
}

// isNew records the hash and reports whether it differs from the last transfer.
func (c *clipData) isNew() bool {
	h := sha256.New()
	for _, p := range c.Parts {
		h.Write([]byte(p.Type))
		h.Write(p.data)
	}
	clip.Lock()
	defer clip.Unlock()
	s := [32]byte(h.Sum(nil))
	if s == clip.lastHash {
		return false
	}
	clip.lastHash = s
	return true
}

func (c *clipData) pack() []byte {
	for _, p := range c.Parts {
		p.Len = len(p.data)
	}
	j, _ := json.Marshal(c)
	b := append(binary.LittleEndian.AppendUint32(nil, uint32(len(j))), j...)
	for _, p := range c.Parts {
		b = append(b, p.data...)
	}
	return b
}

func unpackClip(d []byte) *clipData {
	if len(d) < 4 {
		return nil
	}
	n := int(binary.LittleEndian.Uint32(d))
	c := &clipData{}
	if d = d[4:]; n > len(d) || json.Unmarshal(d[:n], c) != nil {
		return nil
	}
	d = d[n:]
	for _, p := range c.Parts {
		if p.Len < 0 || p.Len > len(d) {
			return nil
		}
		p.data, d = d[:p.Len], d[p.Len:]
	}
	return c
}

// receive puts what was copied on Arch into Windows.
func (c *clipData) receive() {
	c.isNew()
	type item struct {
		f uintptr
		b []byte
	}
	var l []item
	var paths []string
	// Cache directory name kept for compatibility
	base := filepath.Join(dataDir, "portapapeles")
	if v, err := os.ReadDir(base); err == nil { // older than a day is deleted
		for _, e := range v {
			if i, err := e.Info(); err == nil && time.Since(i.ModTime()) > 24*time.Hour {
				os.RemoveAll(filepath.Join(base, e.Name()))
			}
		}
	}
	dest := filepath.Join(base, strconv.FormatInt(time.Now().UnixMilli(), 10))
	for _, p := range c.Parts {
		switch p.Type {
		case "texto":
			l = append(l, item{13, toUTF16(strings.ReplaceAll(strings.ReplaceAll(string(p.data), "\r\n", "\n"), "\n", "\r\n"))})
		case "html":
			l = append(l, item{clipFormat("HTML Format"), wrapHTML(p.data)})
		case "png":
			l = append(l, item{clipFormat("PNG"), p.data})
			if i, err := png.Decode(bytes.NewReader(p.data)); err == nil {
				l = append(l, item{8, toDIB(i)})
			}
		case "archivo":
			n := sanitizeName(p.Name)
			os.MkdirAll(dest, 0o700)
			if r := filepath.Join(dest, n); n != "" && os.WriteFile(r, p.data, 0o600) == nil {
				paths = append(paths, r)
			}
		}
	}
	if len(paths) > 0 {
		b := make([]byte, 20) // DROPFILES
		b[0], b[16] = 20, 1
		for _, r := range paths {
			b = append(b, toUTF16(r)...)
		}
		l = append(l, item{15, append(b, 0, 0)})
	}
	if len(l) == 0 {
		return
	}
	onUI(func() {
		if !openClip() {
			return
		}
		defer pCloseClip.Call()
		pEmptyClip.Call()
		setClip(clipFormat("TahoePuente"), []byte{1})
		if c.Secret { // keep out of history (Win+V) and the cloud
			setClip(clipFormat("ExcludeClipboardContentFromMonitorProcessing"), []byte{1})
			setClip(clipFormat("CanIncludeInClipboardHistory"), make([]byte, 4))
			setClip(clipFormat("CanUploadToCloudClipboard"), make([]byte, 4))
		}
		for _, d := range l {
			setClip(d.f, d.b)
		}
	})
}

// sanitizeName strips characters Windows forbids in names and any attempt to escape the folder.
func sanitizeName(n string) string {
	n = strings.Map(func(r rune) rune {
		if r < 32 || strings.ContainsRune(`<>:"/\|?*`, r) {
			return '_'
		}
		return r
	}, n)
	return strings.TrimRight(n, ". ")
}

func extractHTML(b []byte) []byte {
	i, f := bytes.Index(b, []byte("<!--StartFragment-->")), bytes.Index(b, []byte("<!--EndFragment-->"))
	if i < 0 || f < i {
		return nil
	}
	return append([]byte(`<meta charset="utf-8">`), b[i+20:f]...)
}

func wrapHTML(h []byte) []byte {
	const c = "Version:0.9\r\nStartHTML:%A\r\nEndHTML:%B\r\nStartFragment:%C\r\nEndFragment:%D\r\n"
	a, z := "<html><body><!--StartFragment-->", "<!--EndFragment--></body></html>"
	n := len(c) + 4*8
	f := func(v int) string { s := strconv.Itoa(v); return strings.Repeat("0", 10-len(s)) + s }
	s := strings.NewReplacer("%A", f(n), "%B", f(n+len(a)+len(h)+len(z)), "%C", f(n+len(a)), "%D", f(n+len(a)+len(h))).Replace(c)
	return append([]byte(s+a+string(h)+z), 0)
}

// fromDIB: 24- or 32-bit Windows bitmap, such as screenshots.
func fromDIB(b []byte) image.Image {
	if len(b) < 40 {
		return nil
	}
	le := binary.LittleEndian
	hdr, w, h, bits, comp, col := int(le.Uint32(b)), int(int32(le.Uint32(b[4:]))), int(int32(le.Uint32(b[8:]))), int(le.Uint16(b[14:])), le.Uint32(b[16:]), int(le.Uint32(b[32:]))
	bottomUp := h > 0
	if h < 0 {
		h = -h
	}
	if w <= 0 || h == 0 || w > 32768 || h > 32768 || (bits != 24 && bits != 32) || (comp != 0 && comp != 3) || col > 256 || hdr < 40 || hdr > 200 {
		log.Printf("clipboard: unsupported %d-bit image", bits)
		return nil
	}
	o := hdr + col*4
	if comp == 3 && hdr == 40 {
		o += 12
	}
	stride, k := (w*bits+31)/32*4, bits/8
	if o+stride*h > len(b) {
		return nil
	}
	m := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := range h {
		row := y
		if bottomUp {
			row = h - 1 - y
		}
		s, d := b[o+row*stride:], m.Pix[y*m.Stride:]
		for x := range w {
			d[x*4], d[x*4+1], d[x*4+2], d[x*4+3] = s[x*k+2], s[x*k+1], s[x*k], 255
		}
	}
	return m
}

func toDIB(i image.Image) []byte {
	r := i.Bounds()
	w, h := r.Dx(), r.Dy()
	m := image.NewRGBA(image.Rect(0, 0, w, h))
	draw.Draw(m, m.Bounds(), image.White, image.Point{}, draw.Src) // no transparency: over white
	draw.Draw(m, m.Bounds(), i, r.Min, draw.Over)
	stride := (w*3 + 3) &^ 3
	b := make([]byte, 40+stride*h)
	le := binary.LittleEndian
	le.PutUint32(b, 40)
	le.PutUint32(b[4:], uint32(w))
	le.PutUint32(b[8:], uint32(h))
	le.PutUint16(b[12:], 1)
	le.PutUint16(b[14:], 24)
	le.PutUint32(b[20:], uint32(stride*h))
	for y := range h {
		s, d := m.Pix[y*m.Stride:], b[40+(h-1-y)*stride:]
		for x := range w {
			d[x*3], d[x*3+1], d[x*3+2] = s[x*4+2], s[x*4+1], s[x*4]
		}
	}
	return b
}

// shareClipboard lasts as long as the main connection; if it drops on its own, reconnects.
func shareClipboard(c *Conn) {
	for !c.closed() {
		lastAddr.Lock()
		addr := lastAddr.addr
		lastAddr.Unlock()
		if t, err := dial(addr, 2*time.Second); err == nil {
			t.Write(packMsg('L', nil))
			out, done := make(chan []byte), make(chan struct{})
			clip.Lock()
			clip.out = out
			clip.Unlock()
			onUI(onClipboardUpdate) // whatever was already copied
			go func() {
				for {
					select {
					case <-done:
						return
					case <-c.done:
						t.Close()
						return
					case d := <-out:
						if _, err := t.Write(packMsg('p', d)); err != nil {
							t.Close()
						}
					}
				}
			}()
			for {
				k, d, err := readMsg(t)
				if err != nil {
					break
				}
				if k == 'p' {
					if v := unpackClip(d); v != nil {
						v.receive()
					}
				}
			}
			clip.Lock()
			clip.out = nil
			clip.Unlock()
			close(done)
			t.Close()
		}
		time.Sleep(500 * time.Millisecond)
	}
}
