// TCP log server; socket pattern from OpenOrbis samples/networking (GPL-3.0).
#include "net_log.h"
#include "log.h"
#include "common.h"
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <orbis/libkernel.h>

static const int PORT = 9025;

static void* server_main(void*) {
    int srv = -1;
    for (int attempt = 1;; attempt++) {
        srv = socket(AF_INET, SOCK_STREAM, 0);
        if (srv >= 0) {
            int one = 1;
            setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            sockaddr_in a;
            memset(&a, 0, sizeof a);
            a.sin_len = sizeof a;
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            a.sin_port = htons(PORT);
            if (bind(srv, (sockaddr*)&a, sizeof a) == 0 && listen(srv, 4) == 0) {
                logf("TCP log server listening on port %d", PORT);
                break;
            }
            logf("TCP log server bind/listen failed (errno %d), attempt %d", errno, attempt);
            close(srv);
        } else {
            logf("TCP log server socket() failed (errno %d), attempt %d", errno, attempt);
        }
        if (attempt >= 10) { logf("TCP log server gave up"); return nullptr; }
        sceKernelSleep(2);
    }
    for (;;) {
        sockaddr_in c; socklen_t cl = sizeof c;
        int fd = accept(srv, (sockaddr*)&c, &cl);
        if (fd < 0) { sceKernelUsleep(100000); continue; }
        timeval tv; tv.tv_sec = 5; tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        std::string s = log_snapshot();
        const char* p = s.data(); size_t n = s.size();
        while (n) {
            ssize_t w = write(fd, p, n > 16384 ? 16384 : n);
            if (w <= 0) break;
            p += w; n -= (size_t)w;
        }
        close(fd);
    }
    return nullptr;
}

void net_log_start() {
    pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 * MIB);
    pthread_t t;
    int rc = pthread_create(&t, &at, server_main, nullptr);
    if (rc != 0) logf("net log thread create FAILED rc=0x%08x", HEX(rc));
}
