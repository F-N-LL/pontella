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

//go:embed control.html pantalla.html
var paginas embed.FS

var (
	base  string
	clave string
)

func servirWeb() {
	b := make([]byte, 24)
	rand.Read(b)
	clave = hex.EncodeToString(b)
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		log.Fatal(err)
	}
	base = "http://" + l.Addr().String()
	m := http.NewServeMux()
	pagina := func(n string) http.HandlerFunc {
		return func(w http.ResponseWriter, _ *http.Request) {
			d, _ := paginas.ReadFile(n)
			w.Header().Set("Content-Type", "text/html; charset=utf-8")
			w.Write(d)
		}
	}
	m.HandleFunc("GET /control", pagina("control.html"))
	m.HandleFunc("GET /pantalla", pagina("pantalla.html"))
	m.HandleFunc("GET /estado", estado)
	m.HandleFunc("GET /video", video)
	m.HandleFunc("GET /sonido", sonido)
	m.HandleFunc("POST /voz", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 1<<15))
		oidos.Lock()
		defer oidos.Unlock()
		if err == nil && oidos.t != nil {
			oidos.t.SetWriteDeadline(time.Now().Add(2 * time.Second))
			oidos.t.Write(mensaje('n', d))
		}
	})
	m.HandleFunc("POST /camara", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 4<<20))
		app.mu.Lock()
		c := app.con
		app.mu.Unlock()
		if err != nil || c == nil || !c.Imagen(d) {
			w.WriteHeader(http.StatusTooManyRequests) // la página mandará una imagen completa
			return
		}
		w.WriteHeader(http.StatusNoContent)
	})
	m.HandleFunc("POST /informe", func(w http.ResponseWriter, r *http.Request) {
		d, err := io.ReadAll(io.LimitReader(r.Body, 1<<16))
		app.mu.Lock()
		c := app.con
		app.mu.Unlock()
		if err == nil && c != nil {
			c.Enviar('I', d)
		}
	})
	m.HandleFunc("POST /medida", func(w http.ResponseWriter, r *http.Request) {
		d, _ := io.ReadAll(io.LimitReader(r.Body, 4096))
		log.Printf("medida: %s", d)
	})
	m.HandleFunc("POST /accion", func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Query().Get("a") {
		case "conectar":
			app.Conectar()
		case "desconectar":
			app.Desconectar()
		case "arch":
			app.mando.Cambiar(true)
		case "flecha":
			app.mando.esconder()
		}
	})
	// Cualquier web abierta en el navegador podría llamar a esta dirección: sin la clave no se contesta
	go http.Serve(l, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Query().Get("k") != clave || r.Host != l.Addr().String() {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Cache-Control", "no-store")
		m.ServeHTTP(w, r)
	}))
}

func estado(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "text/event-stream")
	c := make(chan Estado, 1)
	app.mu.Lock()
	app.oyen[c] = true
	c <- app.estado
	app.mu.Unlock()
	defer func() { app.mu.Lock(); delete(app.oyen, c); app.mu.Unlock() }()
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

var oidos struct {
	sync.Mutex
	t net.Conn
}

// sonido lleva a la página lo que suena en Arch y le dice cuándo abrir el micrófono.
func sonido(w http.ResponseWriter, r *http.Request) {
	ultima.Lock()
	dir := ultima.dir
	ultima.Unlock()
	t, err := marcar(dir, 2*time.Second)
	if err != nil {
		http.Error(w, "sin portátil", http.StatusBadGateway)
		return
	}
	defer t.Close()
	t.Write(mensaje('S', nil))
	oidos.Lock()
	oidos.t = t
	oidos.Unlock()
	defer func() {
		oidos.Lock()
		if oidos.t == net.Conn(t) {
			oidos.t = nil
		}
		oidos.Unlock()
		app.cambiar(func(e *Estado) { e.Micro = false })
	}()
	w.Header().Set("Content-Type", "application/octet-stream")
	go func() { <-r.Context().Done(); t.Close() }()
	b := bufio.NewReader(t)
	for {
		k, d, err := leerMensaje(b)
		if err != nil {
			return
		}
		if k == 'm' && len(d) == 1 {
			app.cambiar(func(e *Estado) { e.Micro = d[0] == 1 })
		}
		if _, err := w.Write(mensaje(k, d)); err != nil {
			return
		}
		w.(http.Flusher).Flush()
	}
}

// video pasa a la ventana la imagen de su monitor y, a la primera, también las órdenes de la cámara.
func video(w http.ResponseWriter, r *http.Request) {
	n, _ := strconv.Atoi(r.URL.Query().Get("n"))
	ultima.Lock()
	dir := ultima.dir
	ultima.Unlock()
	t, err := marcar(dir, 2*time.Second)
	if err != nil {
		http.Error(w, "sin portátil", http.StatusBadGateway)
		return
	}
	defer t.Close()
	t.Write(mensaje('V', []byte{byte(n)}))
	w.Header().Set("Content-Type", "application/octet-stream")
	var mu sync.Mutex
	pasar := func(k byte, d []byte) error {
		mu.Lock()
		defer mu.Unlock()
		if _, err := w.Write(mensaje(k, d)); err != nil {
			return err
		}
		w.(http.Flusher).Flush()
		return nil
	}
	pasar('0', nil)
	fin := make(chan struct{})
	var wg sync.WaitGroup
	defer wg.Wait()
	defer close(fin)
	if n == 0 {
		app.mu.Lock()
		c, on := app.con, app.estado.Camara
		app.mu.Unlock()
		if c != nil {
			wg.Add(1)
			go func() {
				defer wg.Done()
				if on {
					pasar('c', []byte{1})
				}
				for {
					select {
					case <-fin:
						return
					case m := <-c.orden:
						pasar(m[0], m[5:])
					}
				}
			}()
		}
	}
	go func() { <-r.Context().Done(); t.Close() }()
	b := bufio.NewReaderSize(t, 1<<18)
	for {
		k, d, err := leerMensaje(b)
		if err == nil {
			err = pasar(k, d)
		}
		if err != nil {
			if !errors.Is(err, io.EOF) {
				log.Printf("monitor %d: %v", n, err)
			}
			return
		}
	}
}
