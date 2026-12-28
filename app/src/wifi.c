// pontella-wifi rapido|normal: quita o pone el ahorro de energía del wifi. Lleva el permiso cap_net_admin y no hace nada más.
#include <dirent.h>
#include <linux/wireless.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
int main(int c, char **v)
{
    if (c != 2 || (strcmp(v[1], "rapido") && strcmp(v[1], "normal"))) return 2;
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    DIR *d = opendir("/sys/class/net");
    int mal = 1;
    for (struct dirent *e; d && (e = readdir(d));) {
        char r[300];
        snprintf(r, sizeof r, "/sys/class/net/%s/phy80211", e->d_name);
        if (access(r, F_OK) || strlen(e->d_name) >= IFNAMSIZ) continue;
        struct iwreq q;
        memset(&q, 0, sizeof q);
        strcpy(q.ifr_name, e->d_name);
        q.u.power.disabled = !strcmp(v[1], "rapido");
        if (!ioctl(s, SIOCSIWPOWER, &q)) mal = 0; else perror(e->d_name);
    }
    return mal;
}
