#pragma once

/* Read the certificate chain and private key from the same file descriptor.
 * Keep the buffer bounded and erase it on both failure and success. */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void sqFreePEM(char *pem, size_t length)
{
#ifdef __APPLE__
    memset_s(pem, length, 0, length);
#else
    OPENSSL_cleanse(pem, length);
#endif
    free(pem);
}

static char *sqReadPEM(const char *path, size_t *length)
{
    /* A FIFO must not stall the VM before the regular-file check. */
#ifdef _WIN32
    int fd = open(path, O_RDONLY | O_BINARY | O_NOINHERIT);
#else
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
#endif
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        st.st_size > 256 * 1024) {
        close(fd);
        return NULL;
    }
    size_t size = (size_t)st.st_size;
    char *pem = malloc(size + 1);
    size_t used = 0;
    while (pem && used < size) {
        ssize_t n = read(fd, pem + used, size - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
    }
    close(fd);
    *length = size;
    if (!pem) return NULL;
    if (used != size || memchr(pem, 0, size)) {
        sqFreePEM(pem, size);
        return NULL;
    }
    pem[size] = 0;
    return pem;
}
