// pontella-dosctrl: escribe una línea cada vez que se pulsan los dos Ctrl a la vez. Con «actividad», cuando se está usando un ratón,
// un trackpad o un teclado de este equipo: como mucho cuatro por segundo, para que no se pueda seguir lo que se escribe.
// Va con el grupo «input» para poder leerlos, y por eso no dice nada más: ni qué teclas son. Acaba al cerrarse la entrada.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#define MAX 64
static struct pollfd f[MAX];
static int n = 2, izq[MAX], der[MAX], actividad;
static long desde, suma, ultimo = -1000;
static int tiene(const unsigned char *t, int c) { return t[c / 8] >> (c % 8) & 1; }
static long ahora(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}
// ¿Es alguien usándolo? Un golpe a la mesa mueve el ratón, pero poco
static int uso(const struct input_event *e, long t)
{
    if (e->type == EV_KEY) return e->value;
    if (e->type == EV_ABS) return e->code == ABS_X || e->code == ABS_Y || e->code == ABS_MT_POSITION_X || e->code == ABS_MT_POSITION_Y;
    if (e->type != EV_REL) return 0;
    if (e->code != REL_X && e->code != REL_Y) return 1;
    if (t - desde > 400) { desde = t; suma = 0; }
    suma += labs((long)e->value);
    return suma >= 12;
}
static void abre(const char *nombre)
{
    char r[300];
    unsigned char t[KEY_MAX / 8 + 1] = {0};
    if (strncmp(nombre, "event", 5) || n >= MAX) return;
    snprintf(r, sizeof r, "/dev/input/%s", nombre);
    const int d = open(r, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (d < 0) return;
    if (ioctl(d, EVIOCGBIT(EV_KEY, sizeof t), t) < 0 || !(tiene(t, KEY_LEFTCTRL) || (actividad && (tiene(t, BTN_LEFT) || tiene(t, BTN_TOUCH))))) { close(d); return; }
    f[n] = (struct pollfd){d, POLLIN, 0};
    izq[n] = der[n] = 0;
    ++n;
}
int main(int c, char **v)
{
    actividad = c > 1 && !strcmp(v[1], "actividad");
    f[0] = (struct pollfd){0, POLLIN, 0};
    f[1] = (struct pollfd){inotify_init1(IN_NONBLOCK | IN_CLOEXEC), POLLIN, 0};
    inotify_add_watch(f[1].fd, "/dev/input", IN_ATTRIB); // un teclado nuevo: cuando udev ya le ha puesto los permisos
    DIR *d = opendir("/dev/input");
    for (struct dirent *e; d && (e = readdir(d));) abre(e->d_name);
    if (d) closedir(d);
    for (;;) {
        if (poll(f, (nfds_t)n, -1) < 0) { if (errno == EINTR) continue; return 1; }
        char b[4096] __attribute__((aligned(8)));
        if (f[0].revents && read(0, b, sizeof b) <= 0) return 0;
        for (int i = n - 1; i > 1; --i) {
            if (!f[i].revents) continue;
            const ssize_t m = read(f[i].fd, b, sizeof b);
            if (m <= 0) {
                if (m < 0 && errno == EAGAIN) continue;
                close(f[i].fd);
                --n;
                f[i] = f[n]; izq[i] = izq[n]; der[i] = der[n];
                continue;
            }
            for (const struct input_event *e = (void *)b; (char *)(e + 1) <= b + m; ++e) {
                if (actividad) {
                    const long t = ahora();
                    if (!uso(e, t) || t - ultimo < 250) continue;
                    ultimo = t;
                    if (write(1, "\n", 1) != 1) return 0;
                    continue;
                }
                if (e->type != EV_KEY || e->value == 2) continue;
                if (e->code == KEY_LEFTCTRL) izq[i] = e->value; else if (e->code == KEY_RIGHTCTRL) der[i] = e->value; else continue;
                if (e->value && izq[i] && der[i] && write(1, "\n", 1) != 1) return 0;
            }
        }
        if (f[1].revents) {
            const ssize_t m = read(f[1].fd, b, sizeof b);
            for (ssize_t i = 0; i < m;) {
                const struct inotify_event *e = (void *)(b + i);
                i += (ssize_t)sizeof *e + e->len;
                if (!e->len) continue;
                // Si ya estaba abierto se abriría dos veces: se compara el dispositivo
                char r[300], q[300], s[64];
                int ya = 0;
                snprintf(r, sizeof r, "/dev/input/%s", e->name);
                for (int j = 2; j < n && !ya; ++j) {
                    snprintf(s, sizeof s, "/proc/self/fd/%d", f[j].fd);
                    const ssize_t k = readlink(s, q, sizeof q - 1);
                    if (k > 0) { q[k] = 0; ya = !strcmp(q, r); }
                }
                if (!ya) abre(e->name);
            }
        }
    }
}
