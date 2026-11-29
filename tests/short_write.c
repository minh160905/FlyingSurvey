#undef send
#include <errno.h>
#include <sys/socket.h>

ssize_t test_short_send(int fd, const void *data, size_t len, int flags)
{
    static unsigned calls;
    if (++calls % 4 == 0) {
        errno = EAGAIN;
        return -1;
    }
    return send(fd, data, len > 3 ? 3 : len, flags);
}
