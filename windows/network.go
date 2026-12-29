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

const defaultPort = "47800"

var lastAddr struct {
	sync.Mutex
	addr string
}

func tlsConfig() (*tls.Config, error) {
	ca, err := os.ReadFile(filepath.Join(dataDir, "ca.pem"))
	if err != nil {
		return nil, err
	}
	selfCert, err := tls.LoadX509KeyPair(filepath.Join(dataDir, "pc.pem"), filepath.Join(dataDir, "pc.key"))
	if err != nil {
		return nil, err
	}
	p := x509.NewCertPool()
	p.AppendCertsFromPEM(ca)
	// Only the laptop is accepted: no one else has a certificate with that name signed by that key
	return &tls.Config{RootCAs: p, Certificates: []tls.Certificate{selfCert}, ServerName: "tahoe-puente-arch", MinVersion: tls.VersionTLS13}, nil
}

func dial(addr string, timeout time.Duration) (*tls.Conn, error) {
	c, err := tlsConfig()
	if err != nil {
		return nil, err
	}
	return tls.DialWithDialer(&net.Dialer{Timeout: timeout}, "tcp", addr, c)
}

// discover tries the last known address and, if the router changed it, the rest of the home network.
func discover() (*tls.Conn, error) {
	// Saved address filename kept for compatibility
	saved := filepath.Join(dataDir, "portatil.txt")
	addr := serverAddr
	if addr == "" {
		b, _ := os.ReadFile(saved)
		addr = strings.TrimSpace(string(b))
	}
	if addr != "" {
		c, err := dial(addr, 1500*time.Millisecond)
		if err == nil || serverAddr != "" {
			return c, err
		}
	}
	found := make(chan *tls.Conn, 1)
	var wg sync.WaitGroup
	for _, ip := range neighbors() {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if c, err := dial(net.JoinHostPort(ip, defaultPort), 1200*time.Millisecond); err == nil {
				select {
				case found <- c:
				default:
					c.Close()
				}
			}
		}()
	}
	go func() { wg.Wait(); close(found) }()
	if c := <-found; c != nil {
		os.WriteFile(saved, []byte(c.RemoteAddr().String()), 0o600)
		return c, nil
	}
	return nil, errors.New("laptop not found on the network")
}

func neighbors() (l []string) {
	addrs, _ := net.InterfaceAddrs()
	for _, d := range addrs {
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

func packMsg(t byte, d []byte) []byte {
	m := make([]byte, 5, 5+len(d))
	m[0] = t
	binary.LittleEndian.PutUint32(m[1:], uint32(len(d)))
	return append(m, d...)
}

func readMsg(r io.Reader) (byte, []byte, error) {
	var c [5]byte
	if _, err := io.ReadFull(r, c[:]); err != nil {
		return 0, nil, err
	}
	n := binary.LittleEndian.Uint32(c[1:])
	if n > 110<<20 {
		return 0, nil, errors.New("oversized message")
	}
	d := make([]byte, n)
	_, err := io.ReadFull(r, d)
	return c[0], d, err
}

// Conn carries keyboard, mouse and camera. Video streams use separate connections so one doesn't stall the others.
type Conn struct {
	c      *tls.Conn
	r      *bufio.Reader
	mu     sync.Mutex
	ready  *sync.Cond
	queue  []byte
	dx, dy int // unsent movement: summed instead of queued
	cam    []byte
	stop   bool
	done   chan struct{} // closed on shutdown
	cmd    chan []byte   // for the page driving the camera: on, off and controls
}

func connect(mons []Monitor) (*Conn, error) {
	t, err := discover()
	if err != nil {
		return nil, err
	}
	lastAddr.Lock()
	lastAddr.addr = t.RemoteAddr().String()
	lastAddr.Unlock()
	c := &Conn{c: t, r: bufio.NewReader(t), cmd: make(chan []byte, 64), done: make(chan struct{})}
	c.ready = sync.NewCond(&c.mu)
	// Wire JSON key "pantallas" kept for compatibility with the Arch server
	d, _ := json.Marshal(map[string]any{"pantallas": mons})
	t.SetDeadline(time.Now().Add(5 * time.Second))
	if _, err := t.Write(packMsg('H', d)); err != nil {
		t.Close()
		return nil, err
	}
	if k, _, err := readMsg(c.r); err != nil || k != 'R' {
		t.Close()
		return nil, fmt.Errorf("laptop refused: %v", err)
	}
	t.SetDeadline(time.Time{})
	go c.sendLoop()
	go c.heartbeat()
	return c, nil
}

func (c *Conn) Close() {
	c.mu.Lock()
	if !c.stop {
		c.stop = true
		close(c.done)
	}
	c.mu.Unlock()
	c.ready.Broadcast()
	c.c.Close()
}

func (c *Conn) closed() bool { c.mu.Lock(); defer c.mu.Unlock(); return c.stop }

func (c *Conn) flushMove() {
	if c.dx != 0 || c.dy != 0 {
		var b [4]byte
		binary.LittleEndian.PutUint16(b[:], uint16(int16(max(-32000, min(32000, c.dx)))))
		binary.LittleEndian.PutUint16(b[2:], uint16(int16(max(-32000, min(32000, c.dy)))))
		c.queue = append(c.queue, packMsg('M', b[:])...)
		c.dx, c.dy = 0, 0
	}
}

func (c *Conn) Move(dx, dy int) {
	c.mu.Lock()
	c.dx += dx
	c.dy += dy
	c.mu.Unlock()
	c.ready.Signal()
}

func (c *Conn) Send(t byte, d []byte) {
	c.mu.Lock()
	c.flushMove() // movement before a click arrives before the click
	c.queue = append(c.queue, packMsg(t, d)...)
	c.mu.Unlock()
	c.ready.Signal()
}

// SendFrame queues a camera frame. Goes behind keyboard; if frames pile up, drop until the next keyframe.
func (c *Conn) SendFrame(d []byte) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if len(c.cam) > 600_000 {
		return false
	}
	c.cam = append(c.cam, packMsg('C', d)...)
	c.ready.Signal()
	return true
}

func (c *Conn) sendLoop() {
	for {
		c.mu.Lock()
		for !c.stop && len(c.queue) == 0 && len(c.cam) == 0 && c.dx == 0 && c.dy == 0 {
			c.ready.Wait()
		}
		if c.stop {
			c.mu.Unlock()
			return
		}
		c.flushMove()
		b := append(c.queue, c.cam...)
		c.queue, c.cam = nil, nil
		c.mu.Unlock()
		c.c.SetWriteDeadline(time.Now().Add(5 * time.Second))
		if _, err := c.c.Write(b); err != nil {
			c.Close()
			return
		}
		time.Sleep(time.Millisecond)
	}
}

func (c *Conn) heartbeat() {
	for {
		c.mu.Lock()
		stop := c.stop
		c.mu.Unlock()
		if stop {
			return
		}
		var b [8]byte
		binary.LittleEndian.PutUint64(b[:], uint64(time.Now().UnixNano()))
		c.Send('P', b[:])
		time.Sleep(time.Second)
	}
}

func (c *Conn) enqueueCmd(t byte, d []byte) {
	select {
	case c.cmd <- packMsg(t, d):
	default:
	}
}

func (c *Conn) ReadLoop() error {
	for {
		c.c.SetReadDeadline(time.Now().Add(5 * time.Second))
		t, d, err := readMsg(c.r)
		if err != nil {
			return err
		}
		switch {
		case t == 'P' && len(d) == 8:
			ms := float64(time.Now().UnixNano()-int64(binary.LittleEndian.Uint64(d))) / 1e6
			app.update(func(e *State) { e.LatencyMs = ms })
		case t == 'c' && len(d) == 1:
			on := d[0] == 1
			app.update(func(e *State) { e.Camera = on })
			c.enqueueCmd(t, d)
		case t == 'a':
			c.enqueueCmd(t, d)
		}
	}
}
