#ifndef NET_FTP_HANDLER_ENTRY_H
#define NET_FTP_HANDLER_ENTRY_H
#include "base/non_owning_ptr.h"
namespace yuan::net
{
    class NetworkRuntime;
}

namespace yuan::net::ftp
{
    class FtpSession;

    class FtpApp
    {
    public:
        virtual bool is_ok() = 0;

        virtual NonOwningPtr<NetworkRuntime> get_runtime() = 0;

        virtual void on_session_closed(FtpSession *session) = 0;

        virtual void quit() = 0;
    };
}

#endif
