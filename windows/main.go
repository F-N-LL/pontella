// Puente (lado Windows): presta los monitores, el teclado, el ratón y la cámara de este PC al portátil con Arch.
//
// main.go     arranque y estado
// red.go      conexión cifrada con el portátil
// ventanas.go ventana de control y una ventana a pantalla completa por monitor
// mando.go    captura del teclado y el ratón
// web.go      servidor local que alimenta las ventanas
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

// Estado es lo que enseña la ventana de control.
type Estado struct {
	Fase     string  `json:"fase"` // fuera, conectando, dentro
	Aviso    string  `json:"aviso"`
	EnArch   bool    `json:"enArch"` // el teclado y el ratón están en el portátil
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
	quiere bool // el usuario quiere estar conectado: si se corta, se reintenta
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

// mantener conecta y, si se corta sin querer, lo vuelve a intentar durante medio minuto.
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
