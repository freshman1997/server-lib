#ifndef NET_FTP_SERVER_SERVER_COMMAND_H
#define NET_FTP_SERVER_SERVER_COMMAND_H
#include <memory>
#include <string>
#include <unordered_map>

#include "common/def.h"

namespace yuan::net::ftp
{
    class FtpSession;

    enum class CommandType : short {
        cmd_acct,
        cmd_abort,
        cmd_allo,
        cmd_appe,
        cmd_cdup,
        cmd_dele,
        cmd_cwd,
        cmd_help,
        cmd_list,
        cmd_user,
        cmd_stor,
        cmd_retr,
        cmd_pasv,
        cmd_mkd,
        cmd_rmd,
        cmd_rnfr,
        cmd_rnto,
        cmd_port,
        cmd_stat,
        cmd_stou,
        cmd_rein,
        cmd_site,
        cmd_pass,
        cmd_syst,
        cmd_type,
        cmd_noop,
        cmd_mode,
        cmd_stru,
        cmd_quit,
        cmd_pwd,
        cmd_size,
        cmd_rest,
        cmd_nlist,
        cmd_epsv,
        cmd_eprt,
        cmd_feat,
        cmd_opts,
    };

    class Command
    {
    public:
        virtual ~Command()
        {
        }
        virtual FtpCommandResponse execute(FtpSession *session, const std::string &args) = 0;
        virtual CommandType get_command_type() = 0;
        virtual std::string get_command_name() = 0;
    };

    class CommandFactory : public std::enable_shared_from_this<CommandFactory>
    {
    public:
        static std::shared_ptr<CommandFactory> get_instance()
        {
            static auto instance = std::make_shared<CommandFactory>();
            return instance;
        }

        ~CommandFactory();
        Command *find_command(const std::string &cmd);
        bool register_command(Command *cmdImpl);

    private:
        std::unordered_map<std::string, std::unique_ptr<Command> > commands;
    };

    void ensure_all_commands_registered();
}

#endif
