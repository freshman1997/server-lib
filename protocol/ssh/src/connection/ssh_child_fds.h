#ifndef __NET_SSH_CONNECTION_SSH_CHILD_FDS_H__
#define __NET_SSH_CONNECTION_SSH_CHILD_FDS_H__

#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

namespace yuan::net::ssh::detail
{
    // Called after redirecting stdio and before exec. In particular, a shell
    // (or its descendants) must never keep the server's sockets open.
    inline void close_inherited_fds(long open_fd_limit)
    {
#ifdef SYS_close_range
        if (::syscall(SYS_close_range, STDERR_FILENO + 1u, ~0u, 0u) == 0) {
            return;
        }
#endif
        for (int fd = STDERR_FILENO + 1; fd < open_fd_limit; ++fd) {
            ::close(fd);
        }
    }
}

#endif
