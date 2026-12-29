package main

import (
	"bufio"
	"crypto/rand"
	"embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net"
	"net/http"
	"strconv"
	"sync"
	"time"
)

//go:embed control.html screen.html
var pages embed.FS

var (
	baseURL string
	token   string
)

func serveWeb() {
	b := make([]byte, 24)
	rand.Read(b)
	token = hex.EncodeToString(b)
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		log.Fatal(err)
	}
	baseURL = "http://" + l.Addr().String()
	m := http.NewServeMux()
	servePage := func(n string) http.HandlerFunc {
		return func(w http.ResponseWriter, _ *http.Request) {
			d, _ := pages.ReadFile(n)
			w.Header().Set("Content-Type", "text/html; charset=utf-8")
			w.Write(d)
		}
	}
	m.HandleFunc("GET /control", servePage("control.html"))
	m.HandleFunc("GET /screen", servePage("screen.html"))
	m.HandleFunc("GET /state", stateStream)
	m.HandleFunc("GET /video", videoStream)
	m.HandleFunc("GET /audio", audioStream)
	m.HandleFunc("POST /voice", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 1<<15))
		audioConn.Lock()
		defer audioConn.Unlock()
		if err == nil && audioConn.t != nil {
			audioConn.t.SetWriteDeadline(time.Now().Add(2 * time.Second))
			audioConn.t.Write(packMsg('n', d))
		}
	})
	m.HandleFunc("POST /camera", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 4<<20))
		app.mu.Lock()
		c := app.conn
		app.mu.Unlock()
		if err != nil || c == nil || !c.SendFrame(d) {
			w.WriteHeader(http.StatusTooManyRequests) // the page will send a keyframe
			return
		}
		w.WriteHeader(http.StatusNoContent)
	})
	m.HandleFunc("POST /report", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 1<<16))
		app.mu.Lock()
		c := app.conn
		app.mu.Unlock()
		if err == nil && c != nil {
			c.Send('I', d)
		}
	})
	m.HandleFunc("POST /metrics", func(w http.ResponseWriter, r *http.Request) {
		d, _ := io.ReadAll(io.LimitReader(r.Body, 4096))
		log.Printf("metrics: %s", d)
	})
	m.HandleFunc("POST /action", func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Query().Get("a") {
		case "connect":
			app.Connect()
		case "disconnect":
			app.Disconnect()
		case "arch":
			app.input.Switch(true)
		case "cursor":
			app.input.hideCursor()
		}
	})
	// Any web page open in the browser could hit this URL: refuse without the key
	go http.Serve(l, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Query().Get("k") != token || r.Host != l.Addr().String() {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Cache-Control", "no-store")
		m.ServeHTTP(w, r)
	}))
}

func stateStream(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "text/event-stream")
	c := make(chan State, 1)
	app.mu.Lock()
	app.listeners[c] = true
	c <- app.state
	app.mu.Unlock()
	defer func() { app.mu.Lock(); delete(app.listeners, c); app.mu.Unlock() }()
	for {
		select {
		case <-r.Context().Done():
			return
		case e := <-c:
			d, _ := json.Marshal(e)
			w.Write([]byte("data: " + string(d) + "\n\n"))
			w.(http.Flusher).Flush()
		}
	}
}

var audioConn struct {
	sync.Mutex
	t net.Conn
}

// audioStream streams Arch's audio to the page and tells it when to open the microphone.
func audioStream(w http.ResponseWriter, r *http.Request) {
	lastAddr.Lock()
	addr := lastAddr.addr
	lastAddr.Unlock()
	t, err := dial(addr, 2*time.Second)
	if err != nil {
		http.Error(w, "no laptop", http.StatusBadGateway)
		return
	}
	defer t.Close()
	t.Write(packMsg('S', nil))
	audioConn.Lock()
	audioConn.t = t
	audioConn.Unlock()
	defer func() {
		audioConn.Lock()
		if audioConn.t == net.Conn(t) {
			audioConn.t = nil
		}
		audioConn.Unlock()
		app.update(func(e *State) { e.Mic = false })
	}()
	w.Header().Set("Content-Type", "application/octet-stream")
	go func() { <-r.Context().Done(); t.Close() }()
	b := bufio.NewReader(t)
	for {
		k, d, err := readMsg(b)
		if err != nil {
			return
		}
		if k == 'm' && len(d) == 1 {
			app.update(func(e *State) { e.Mic = d[0] == 1 })
		}
		if _, err := w.Write(packMsg(k, d)); err != nil {
			return
		}
		w.(http.Flusher).Flush()
	}
}

// videoStream feeds each window its monitor's frames and, on the first one, camera commands too.
func videoStream(w http.ResponseWriter, r *http.Request) {
	n, _ := strconv.Atoi(r.URL.Query().Get("n"))
	lastAddr.Lock()
	addr := lastAddr.addr
	lastAddr.Unlock()
	t, err := dial(addr, 2*time.Second)
	if err != nil {
		http.Error(w, "no laptop", http.StatusBadGateway)
		return
	}
	defer t.Close()
	t.Write(packMsg('V', []byte{byte(n)}))
	w.Header().Set("Content-Type", "application/octet-stream")
	var mu sync.Mutex
	forward := func(k byte, d []byte) error {
		mu.Lock()
		defer mu.Unlock()
		if _, err := w.Write(packMsg(k, d)); err != nil {
			return err
		}
		w.(http.Flusher).Flush()
		return nil
	}
	forward('0', nil)
	done := make(chan struct{})
	var wg sync.WaitGroup
	defer wg.Wait()
	defer close(done)
	if n == 0 {
		app.mu.Lock()
		c, on := app.conn, app.state.Camera
		app.mu.Unlock()
		if c != nil {
			wg.Add(1)
			go func() {
				defer wg.Done()
				if on {
					forward('c', []byte{1})
				}
				for {
					select {
					case <-done:
						return
					case m := <-c.cmd:
						forward(m[0], m[5:])
					}
				}
			}()
		}
	}
	go func() { <-r.Context().Done(); t.Close() }()
	b := bufio.NewReaderSize(t, 1<<18)
	for {
		k, d, err := readMsg(b)
		if err == nil {
			err = forward(k, d)
		}
		if err != nil {
			if !errors.Is(err, io.EOF) {
				log.Printf("monitor %d: %v", n, err)
			}
			return
		}
	}
}
