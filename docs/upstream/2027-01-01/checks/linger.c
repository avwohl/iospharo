#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

/* Use the local port of the socket that the test bound. */
int readLinger(int port, int seconds) {
    for (int fd = 0; fd < getdtablesize(); fd++) {
        struct sockaddr_in addr = {0};
        socklen_t len = sizeof(addr);
        if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0 ||
            addr.sin_family != AF_INET || ntohs(addr.sin_port) != port)
            continue;
        struct linger value;
        len = sizeof(value);
        if (getsockopt(fd, SOL_SOCKET, seconds ? SO_LINGER_SEC : SO_LINGER, &value, &len))
            return -2;
        return value.l_onoff ? value.l_linger : -3;
    }
    return -1;
}
