package main

import (
	"bufio"
	"crypto/tls"
	"crypto/x509"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

const puerto = "47800"

var ultima struct {
	sync.Mutex
	dir string
}

func certificados() (*tls.Config, error) {
	ca, err := os.ReadFile(filepath.Join(carpeta, "ca.pem"))
	if err != nil {
		return nil, err
	}
	yo, err := tls.LoadX509KeyPair(filepath.Join(carpeta, "pc.pem"), filepath.Join(carpeta, "pc.key"))
	if err != nil {
		return nil, err
	}
	p := x509.NewCertPool()
	p.AppendCertsFromPEM(ca)
	// Solo vale el portátil: nadie más tiene un certificado con ese nombre firmado por esa clave
	return &tls.Config{RootCAs: p, Certificates: []tls.Certificate{yo}, ServerName: "tahoe-puente-arch", MinVersion: tls.VersionTLS13}, nil
}

func marcar(dir string, plazo time.Duration) (*tls.Conn, error) {
	c, err := certificados()
	if err != nil {
		return nil, err
	}
	return tls.DialWithDialer(&net.Dialer{Timeout: plazo}, "tcp", dir, c)
}

// buscar prueba la última dirección conocida y, si el router la ha cambiado, el resto de la red de casa.
func buscar() (*tls.Conn, error) {
	recuerdo := filepath.Join(carpeta, "portatil.txt")
	dir := *servidor
	if dir == "" {
		b, _ := os.ReadFile(recuerdo)
		dir = strings.TrimSpace(string(b))
	}
	if dir != "" {
		c, err := marcar(dir, 1500*time.Millisecond)
		if err == nil || *servidor != "" {
			return c, err
		}
	}
	hallado := make(chan *tls.Conn, 1)
	var wg sync.WaitGroup
	for _, ip := range vecinos() {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if c, err := marcar(net.JoinHostPort(ip, puerto), 1200*time.Millisecond); err == nil {
				select {
				case hallado <- c:
				default:
					c.Close()
				}
			}
		}()
	}
	go func() { wg.Wait(); close(hallado) }()
	if c := <-hallado; c != nil {
		os.WriteFile(recuerdo, []byte(c.RemoteAddr().String()), 0o600)
		return c, nil
	}
	return nil, errors.New("el portátil no aparece en la red")
}

func vecinos() (l []string) {
	dd, _ := net.InterfaceAddrs()
	for _, d := range dd {
		n, ok := d.(*net.IPNet)
		if !ok || n.IP.To4() == nil || !n.IP.IsPrivate() {
			continue
		}
		if u, _ := n.Mask.Size(); u < 24 || u > 30 {
			continue
		}
		b := n.IP.To4()
		for i := 1; i < 255; i++ {
			if q := net.IPv4(b[0], b[1], b[2], byte(i)); n.Contains(q) && !q.Equal(n.IP) {
				l = append(l, q.String())
			}
		}
	}
	return
}

func mensaje(t byte, d []byte) []byte {
	m := make([]byte, 5, 5+len(d))
	m[0] = t
	binary.LittleEndian.PutUint32(m[1:], uint32(len(d)))
	return append(m, d...)
}

func leerMensaje(r io.Reader) (byte, []byte, error) {
	var c [5]byte
	if _, err := io.ReadFull(r, c[:]); err != nil {
		return 0, nil, err
	}
	n := binary.LittleEndian.Uint32(c[1:])
	if n > 110<<20 {
		return 0, nil, errors.New("mensaje enorme")
	}
	d := make([]byte, n)
	_, err := io.ReadFull(r, d)
	return c[0], d, err
}

// Conexion lleva el teclado, el ratón y la cámara. Las imágenes van por conexiones aparte, para que una no frene a las otras.
type Conexion struct {
	c      *tls.Conn
	r      *bufio.Reader
	mu     sync.Mutex
	hay    *sync.Cond
	cola   []byte
	dx, dy int // movimiento aún sin mandar: se suma en vez de hacer cola
	cam    []byte
	fin    bool
	fuera  chan struct{} // se cierra al terminar
	orden  chan []byte   // para la página que lleva la cámara: encender, apagar y ajustes
}

func conectar(mons []Monitor) (*Conexion, error) {
	t, err := buscar()
	if err != nil {
		return nil, err
	}
	ultima.Lock()
	ultima.dir = t.RemoteAddr().String()
	ultima.Unlock()
	c := &Conexion{c: t, r: bufio.NewReader(t), orden: make(chan []byte, 64), fuera: make(chan struct{})}
	c.hay = sync.NewCond(&c.mu)
	d, _ := json.Marshal(map[string]any{"pantallas": mons})
	t.SetDeadline(time.Now().Add(5 * time.Second))
	if _, err := t.Write(mensaje('H', d)); err != nil {
		t.Close()
		return nil, err
	}
	if k, _, err := leerMensaje(c.r); err != nil || k != 'R' {
		t.Close()
		return nil, fmt.Errorf("el portátil no acepta: %v", err)
	}
	t.SetDeadline(time.Time{})
	go c.mandar()
	go c.pulso()
	return c, nil
}

func (c *Conexion) Cerrar() {
	c.mu.Lock()
	if !c.fin {
		c.fin = true
		close(c.fuera)
	}
	c.mu.Unlock()
	c.hay.Broadcast()
	c.c.Close()
}

func (c *Conexion) cerrada() bool { c.mu.Lock(); defer c.mu.Unlock(); return c.fin }

func (c *Conexion) volcar() {
	if c.dx != 0 || c.dy != 0 {
		var b [4]byte
		binary.LittleEndian.PutUint16(b[:], uint16(int16(max(-32000, min(32000, c.dx)))))
		binary.LittleEndian.PutUint16(b[2:], uint16(int16(max(-32000, min(32000, c.dy)))))
		c.cola = append(c.cola, mensaje('M', b[:])...)
		c.dx, c.dy = 0, 0
	}
}

func (c *Conexion) Mover(dx, dy int) {
	c.mu.Lock()
	c.dx += dx
	c.dy += dy
	c.mu.Unlock()
	c.hay.Signal()
}

func (c *Conexion) Enviar(t byte, d []byte) {
	c.mu.Lock()
	c.volcar() // el movimiento anterior a un clic llega antes que el clic
	c.cola = append(c.cola, mensaje(t, d)...)
	c.mu.Unlock()
	c.hay.Signal()
}

// Imagen de la cámara. Va detrás del teclado; si se acumulan, se corta hasta la siguiente completa.
func (c *Conexion) Imagen(d []byte) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if len(c.cam) > 600_000 {
		return false
	}
	c.cam = append(c.cam, mensaje('C', d)...)
	c.hay.Signal()
	return true
}

func (c *Conexion) mandar() {
	for {
		c.mu.Lock()
		for !c.fin && len(c.cola) == 0 && len(c.cam) == 0 && c.dx == 0 && c.dy == 0 {
			c.hay.Wait()
		}
		if c.fin {
			c.mu.Unlock()
			return
		}
		c.volcar()
		b := append(c.cola, c.cam...)
		c.cola, c.cam = nil, nil
		c.mu.Unlock()
		c.c.SetWriteDeadline(time.Now().Add(5 * time.Second))
		if _, err := c.c.Write(b); err != nil {
			c.Cerrar()
			return
		}
		time.Sleep(time.Millisecond)
	}
}

func (c *Conexion) pulso() {
	for {
		c.mu.Lock()
		fin := c.fin
		c.mu.Unlock()
		if fin {
			return
		}
		var b [8]byte
		binary.LittleEndian.PutUint64(b[:], uint64(time.Now().UnixNano()))
		c.Enviar('P', b[:])
		time.Sleep(time.Second)
	}
}

func (c *Conexion) ordenar(t byte, d []byte) {
	select {
	case c.orden <- mensaje(t, d):
	default:
	}
}

func (c *Conexion) Leer() error {
	for {
		c.c.SetReadDeadline(time.Now().Add(5 * time.Second))
		t, d, err := leerMensaje(c.r)
		if err != nil {
			return err
		}
		switch {
		case t == 'P' && len(d) == 8:
			ms := float64(time.Now().UnixNano()-int64(binary.LittleEndian.Uint64(d))) / 1e6
			app.cambiar(func(e *Estado) { e.RetardoM = ms })
		case t == 'c' && len(d) == 1:
			on := d[0] == 1
			app.cambiar(func(e *Estado) { e.Camara = on })
			c.ordenar(t, d)
		case t == 'a':
			c.ordenar(t, d)
		}
	}
}
