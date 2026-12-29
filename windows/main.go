// Puente (Windows side): lends this PC's monitors, keyboard, mouse and camera to the Arch laptop.
//
// main.go     startup and state
// red.go      encrypted connection to the laptop
// ventanas.go control window and one fullscreen window per monitor
// mando.go    keyboard and mouse capture
// web.go      local server feeding the windows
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
	carpeta  = filepath.Join(os.Getenv("LOCALAPPDATA"), "Puente")
	servidor = flag.String("servidor", "", "dirección:puerto del portátil (si no, se busca)")
	oculto   = flag.Bool("oculto", false, "pruebas: ventanas fuera de la vista, sin tocar teclado ni ratón y con una cámara falsa")
	copias   = flag.Bool("copias", false, "pruebas: con -oculto, solo el portapapeles, sin ventanas a la vista")
	segundos = flag.Int("segundos", 0, "pruebas: conectar al abrir y salir pasado este tiempo")
)

// Estado is what the control window displays.
type Estado struct {
	Fase     string  `json:"fase"` // fuera, conectando, dentro
	Aviso    string  `json:"aviso"`
	EnArch   bool    `json:"enArch"` // keyboard and mouse are routed to the laptop
	Camara   bool    `json:"camara"`
	Micro    bool    `json:"micro"`
	Pant     int     `json:"pantallas"`
	RetardoM float64 `json:"retardo"`
}

type App struct {
	mu     sync.Mutex
	estado Estado
	oyen   map[chan Estado]bool
	con    *Conexion
	quiere bool // user wants to stay connected: retry if dropped
	mando  *Mando
}

var app = &App{estado: Estado{Fase: "fuera"}, oyen: map[chan Estado]bool{}}

func (a *App) cambiar(f func(*Estado)) {
	a.mu.Lock()
	defer a.mu.Unlock()
	f(&a.estado)
	for c := range a.oyen {
		select {
		case <-c:
		default:
		}
		c <- a.estado
	}
}

func (a *App) Conectar() {
	a.mu.Lock()
	if a.quiere {
		a.mu.Unlock()
		return
	}
	a.quiere = true
	a.mu.Unlock()
	go a.mantener()
}

func (a *App) Desconectar() {
	a.mu.Lock()
	a.quiere = false
	c := a.con
	a.mu.Unlock()
	if c != nil {
		c.Cerrar()
	}
}

func (a *App) sigue() bool { a.mu.Lock(); defer a.mu.Unlock(); return a.quiere }

// mantener connects and, if dropped unintentionally, retries for half a minute.
func (a *App) mantener() {
	aviso := ""
	limite := time.Now().Add(8 * time.Second)
	for a.sigue() {
		a.cambiar(func(e *Estado) { *e = Estado{Fase: "conectando", Aviso: aviso} })
		mons := monitores()
		if *copias {
			mons = mons[:0]
		}
		c, err := conectar(mons)
		if err == nil {
			a.mu.Lock()
			a.con = c
			seguir := a.quiere
			a.mu.Unlock()
			if seguir {
				enUI(func() { abrirPantallas(mons) })
				a.cambiar(func(e *Estado) { *e = Estado{Fase: "dentro", Pant: len(mons)} })
				if !*oculto || *copias {
					go compartirPortapapeles(c)
				}
				if !*oculto {
					a.mando.Empezar(c, mons)
				}
				err = c.Leer()
				a.mando.Terminar()
				enUI(cerrarPantallas)
			}
			c.Cerrar()
			a.mu.Lock()
			a.con = nil
			a.mu.Unlock()
			aviso = "Se ha cortado. Volviendo a conectar…"
			limite = time.Now().Add(30 * time.Second)
		}
		log.Print("conexión: ", err)
		if a.sigue() && time.Now().After(limite) {
			a.mu.Lock()
			a.quiere = false
			a.mu.Unlock()
			a.cambiar(func(e *Estado) {
				*e = Estado{Fase: "fuera", Aviso: "No encuentro el portátil. ¿Está encendido, con la sesión abierta y en la misma red?"}
			})
			return
		}
		if a.sigue() {
			time.Sleep(700 * time.Millisecond)
		}
	}
	a.cambiar(func(e *Estado) { *e = Estado{Fase: "fuera"} })
}

func main() {
	flag.Parse()
	runtime.LockOSThread()
	os.MkdirAll(carpeta, 0o700)
	if f, err := os.Create(filepath.Join(carpeta, map[bool]string{false: "puente.log", true: "pruebas.log"}[*oculto])); err == nil {
		log.SetOutput(f)
	}
	if !*oculto && yaAbierta() {
		return
	}
	a := app
	a.mando = nuevoMando()
	if !*copias {
		servirWeb()
	}
	if *segundos > 0 {
		a.Conectar()
		time.AfterFunc(time.Duration(*segundos)*time.Second, func() {
			a.Desconectar()
			time.Sleep(1500 * time.Millisecond)
			os.Exit(0)
		})
	}
	ventanas()
	a.Desconectar()
	time.Sleep(150 * time.Millisecond)
}
