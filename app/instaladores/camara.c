// pontella-camara: anuncia otra vez a PipeWire la cámara virtual de Pontella (la retira y la vuelve a poner). Va con el grupo «video»,
// el único que puede escribir en su «uevent» (70-pontella-camara.rules). No admite argumentos ni hace nada más.
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define V "/sys/devices/virtual/video4linux"
int main(void)
{
    DIR *d = opendir(V);
    for (struct dirent *e; d && (e = readdir(d));) {
        char r[400], n[64] = {0};
        if (strncmp(e->d_name, "video", 5)) continue;
        snprintf(r, sizeof r, V "/%s/name", e->d_name);
        int f = open(r, O_RDONLY | O_CLOEXEC);
        if (f < 0) continue;
        const ssize_t m = read(f, n, sizeof n - 1);
        close(f);
        if (m <= 0 || (!strstr(n, "Pontella") && !strstr(n, "(PC)"))) continue; // «(PC)»: la que creó el Puente anterior
        // access() mira los permisos de quien llama, no los del grupo prestado: solo vale para quien ya puede usar la cámara
        snprintf(r, sizeof r, "/dev/%s", e->d_name);
        if (access(r, R_OK | W_OK)) continue;
        snprintf(r, sizeof r, V "/%s/uevent", e->d_name);
        if ((f = open(r, O_WRONLY | O_CLOEXEC)) < 0) return 1;
        const int quitada = write(f, "remove", 6) == 6;
        usleep(700000); // PipeWire necesita verla desaparecer
        return !(quitada && write(f, "add", 3) == 3);
    }
    return 1;
}
