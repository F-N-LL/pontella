// pontella-wifi rapido|normal: disables or enables Wi-Fi power saving. Holds cap_net_admin and does nothing else.
#include <dirent.h>
#include <linux/wireless.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    // "rapido" argument kept for compatibility with installed pontella-wifi helper
    if (argc != 2 || (strcmp(argv[1], "rapido") && strcmp(argv[1], "normal"))) return 2;
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    DIR *d = opendir("/sys/class/net");
    int err = 1;
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[300];
        snprintf(path, sizeof path, "/sys/class/net/%s/phy80211", e->d_name);
        if (access(path, F_OK) || strlen(e->d_name) >= IFNAMSIZ) continue;
        struct iwreq q;
        memset(&q, 0, sizeof q);
        strcpy(q.ifr_name, e->d_name);
        q.u.power.disabled = !strcmp(argv[1], "rapido");
        if (!ioctl(s, SIOCSIWPOWER, &q)) err = 0; else perror(e->d_name);
    }
    return err;
}
