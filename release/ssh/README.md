# release/ssh

This directory contains release-oriented runnable targets for SSH server and CLI.

Deployment documents:

- `README.md`: release package, VS Code, SFTP, systemd, and musl overview
- `USER_DEPLOYMENT.md`: step-by-step deployment as a normal Linux user

## Binaries

- `release_ssh_server`: SSH server entry with config, env, and CLI option support
- `release_ssh_cli`: OpenSSH-shaped client CLI for probe, exec, shell, publickey auth, and forwarding smoke use

Default build output:

- `build/release/ssh/release_ssh_server`
- `build/release/ssh/release_ssh_cli`

For a normal-user installation, follow `USER_DEPLOYMENT.md`.

The build also creates a deployment archive:

```text
build/release/packages/yuan-ssh-Linux-x86_64-release.tar.gz
build-musl-release/release/packages/yuan-ssh-Linux-x86_64-musl-static.tar.gz
```

The archive includes the server/client binaries, `config.json`, host key,
startup/shutdown/health-check scripts, `yuan-ssh.service`, and this README.
Extract it on the target machine and edit `config.json` before starting:

```bash
tar -xzf yuan-ssh-Linux-x86_64-musl-static.tar.gz -C /opt
cd /opt/yuan-ssh-Linux-x86_64-musl-static
./start.sh
```

## Server Config

Default config file:

- `release/ssh/config.json`

Key fields:

- `port`
- `bind_address`
- `host_key_path`
- `username` / `password`
- `linux_user` (Linux account used by shell, exec, and SFTP)
- `authorized_keys_path`
- `enable_publickey_auth`
- `enable_password_auth`
- `enable_sftp`
- `enable_port_forwarding`

For VS Code Remote-SSH, `enable_port_forwarding` must be `true`. VS Code
starts its server on a remote loopback port and reaches it through SSH
forwarding. Ordinary SSH and SFTP can work while VS Code fails if this field
is `false`.

Environment overrides (subset):

- `YUAN_SSH_CONFIG`
- `YUAN_SSH_BIND_ADDRESS`
- `YUAN_SSH_PORT`
- `YUAN_SSH_HOST_KEY`
- `YUAN_SSH_USER`
- `YUAN_SSH_PASSWORD`
- `YUAN_SSH_ENABLE_PUBLICKEY_AUTH`
- `YUAN_SSH_ENABLE_PASSWORD_AUTH`
- `YUAN_SSH_AUTHORIZED_KEYS`
- `YUAN_SSH_LINUX_USER`
- `YUAN_SSH_ENABLE_SFTP`
- `YUAN_SSH_ENABLE_PORT_FORWARD`

Server options:

```bash
build/release/ssh/release_ssh_server --config release/ssh/config.json --port 2222
build/release/ssh/release_ssh_server -f release/ssh/config.json --sftp yes
```

## Quick Run

Start server:

```bash
build/release/ssh/release_ssh_server --config release/ssh/config.json
```

On Linux, `linux_user` maps the SSH service to one local account. The
server must either be started as that account or as root. When started as
root it drops privileges to that account before accepting connections; all
exec, PTY, and SFTP operations then run with that account's UID, GID, home,
and supplementary groups.

For a deployment account, set for example:

```json
{
  "username": "vscode-ssh",
  "linux_user": "vscode-ssh",
  "authorized_keys_path": "/home/vscode-ssh/.ssh/authorized_keys",
  "enable_password_auth": false
}
```

The release package also installs `yuan-ssh.service` as a systemd template
starting point. Review its paths and `User=`/`Group=` values before enabling it.

Or use the release helper scripts after building:

```bash
build/release/ssh/start.sh
build/release/ssh/stop.sh
```

Probe with bundled CLI:

```bash
build/release/ssh/release_ssh_cli --probe -p 2222 127.0.0.1
```

The bundled CLI intentionally accepts OpenSSH-shaped syntax:

```bash
release_ssh_cli [options] [user@]host [command]
release_ssh_cli --probe -p 2222 yuan@127.0.0.1
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 yuan@127.0.0.1 "whoami"
release_ssh_cli -o Port=2222 -o User=yuan --probe 127.0.0.1
release_ssh_cli --stderr-prefix -p 2222 -i ~/.ssh/id_ed25519 yuan@127.0.0.1 "echo out & dir nosuchfile"
```

Interactive shell:

```bash
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 yuan@127.0.0.1
```

Public key authentication:

```bash
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 yuan@127.0.0.1 "whoami"
```

Forwarding examples:

```bash
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 -L 127.0.0.1:8080:127.0.0.1:80 yuan@127.0.0.1
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 -D 127.0.0.1:1080 yuan@127.0.0.1
release_ssh_cli -p 2222 -i ~/.ssh/id_ed25519 -R 127.0.0.1:9000:127.0.0.1:80 yuan@127.0.0.1
```

## Health Check

Script:

- `release/ssh/health_check.sh`

Run:

```bash
bash release/ssh/health_check.sh
```

Optional env to avoid machine-specific assumptions:

- `BUILD_DIR`
- `SERVER_BIN`
- `CLI_BIN`
- `SSH_HOST`
- `SSH_PORT`
- `SSH_USER`
- `SSH_KEY_PATH`
- `LOG_FILE`
- `KNOWN_HOSTS_FILE`

Example:

```bash
SSH_HOST=127.0.0.1 SSH_PORT=2222 bash release/ssh/health_check.sh
```

For a public-key deployment, provide the key explicitly:

```bash
SSH_HOST=127.0.0.1 \
SSH_PORT=22222 \
SSH_USER=vscode-ssh \
SSH_KEY_PATH=$HOME/.ssh/id_ed25519 \
SERVER_BIN=/opt/yuan-ssh/release_ssh_server \
CLI_BIN=/opt/yuan-ssh/release_ssh_cli \
bash /opt/yuan-ssh/health_check.sh
```

The check verifies the binaries, server process, configured listening port,
SSH version exchange, and an authenticated `id -un` command.

## VS Code Remote-SSH

VS Code requires both `exec` and SSH port forwarding. Use a configuration like:

```json
{
  "bind_address": "0.0.0.0",
  "port": 22222,
  "host_key_path": "hostkey/ssh_host_ed25519_key",
  "sftp_root_dir": "/home/vscode-ssh",
  "username": "vscode-ssh",
  "linux_user": "vscode-ssh",
  "authorized_keys_path": "/home/vscode-ssh/.ssh/authorized_keys",
  "enable_publickey_auth": true,
  "enable_password_auth": false,
  "enable_sftp": true,
  "enable_port_forwarding": true
}
```

On Windows, edit `%USERPROFILE%\.ssh\config`:

```sshconfig
Host yuan-linux
    HostName 192.168.96.128
    Port 22222
    User vscode-ssh
    IdentityFile C:\Users\jackeyuan\.ssh\id_ed25519
    IdentitiesOnly yes
    PreferredAuthentications publickey
    PubkeyAuthentication yes
    ServerAliveInterval 30
    ServerAliveCountMax 3
```

Test from PowerShell before opening VS Code:

```powershell
ssh -vvv -i "$env:USERPROFILE\.ssh\id_ed25519" `
  -o IdentitiesOnly=yes `
  -o PreferredAuthentications=publickey `
  -p 22222 `
  vscode-ssh@192.168.96.128
```

The output should contain:

```text
Offering public key
Server accepts key
Authentication succeeded (publickey)
```

The `ED25519 key fingerprint` shown on first connection is the server host
key. It is independent of an RSA or Ed25519 client login key.

Then run in VS Code:

```text
Remote-SSH: Connect to Host...
```

VS Code installs `.vscode-server` under the mapped Linux user's home and
starts a remote server on `127.0.0.1`. A successful bootstrap log contains:

```text
listeningOn==127.0.0.1:<port>==
```

If the log contains:

```text
TCP port forwarding appears to be disabled
```

set `enable_port_forwarding` to `true`, restart `release_ssh_server`, and
connect again. If an old failed VS Code installation remains, run:

```text
Remote-SSH: Kill VS Code Server on Host...
```

once and reconnect.

## SFTP and file transfer

The configured `sftp_root_dir` is exposed as `/` to SFTP clients:

```bash
sftp -P 22222 -i ~/.ssh/id_ed25519 vscode-ssh@server
```

The server supports file upload/download, directories, metadata, rename, and
safe root-boundary checks. Linux builds use `openat2()` when available and
reject symlink/magic-link paths that escape the SFTP root. `sz`/`rz` are not a
reliable built-in transfer path; use SFTP or VS Code file operations.

## systemd deployment

Install the supplied unit after reviewing its paths and account:

```bash
sudo install -m 644 /opt/yuan-ssh/yuan-ssh.service \
  /etc/systemd/system/yuan-ssh.service
sudo mkdir -p /etc/yuan-ssh
sudo cp /opt/yuan-ssh/config.json /etc/yuan-ssh/config.json
sudo systemctl daemon-reload
sudo systemctl enable --now yuan-ssh
sudo systemctl status yuan-ssh
sudo journalctl -u yuan-ssh -f
```

The unit expects:

```ini
User=vscode-ssh
Group=vscode-ssh
WorkingDirectory=/opt/yuan-ssh
ExecStart=/opt/yuan-ssh/release_ssh_server --config /etc/yuan-ssh/config.json
```

The service account must be able to read `host_key_path` and
`authorized_keys_path`, and must have read/write/execute access to
`sftp_root_dir`.

## Build For Other Linux Machines

Default `build_release.sh` output is glibc-based and dynamically links the system
libc and C++ runtime. It is suitable for the build distribution and similar
Linux distributions, but it is not a CentOS 7 portable package.

For maximum portability, build a musl static package:

```bash
bash build_release_musl.sh
```

If the host does not have a musl toolchain installed, Docker can provide the
build environment:

```bash
bash build_release_musl_docker.sh
```

This uses an Alpine Linux container, installs the build dependencies, builds
OpenSSL and the SSH release statically with Alpine's musl compiler, and writes
the result back to `build-musl-release/release/ssh` on the host.

Requirements:

- `x86_64-linux-musl-gcc`
- `x86_64-linux-musl-g++`
- OpenSSL build prerequisites (`perl`, `make`, and a working musl toolchain)

When the musl compiler is not already in `PATH`, `build_release_musl.sh`
automatically downloads and SHA-256 verifies a pinned x86_64 musl toolchain
into `.cache/x86_64-linux-musl-cross`. Disable this behavior with
`AUTO_DOWNLOAD_MUSL=0`, or override the source with:

```bash
MUSL_TOOLCHAIN_URL=https://your-mirror/x86_64-linux-musl-cross.tgz \
MUSL_TOOLCHAIN_SHA256=<sha256> \
bash build_release_musl.sh
```

Toolchain file:

- `cmake/toolchains/linux-musl-static.cmake`

Musl output directory:

- `build-musl-release/release/ssh`

The musl script builds a separate static OpenSSL under
`build-musl-release/openssl/install` and then uses that OpenSSL for the SSH
release targets. It verifies both output binaries with `file` and `ldd`; the
script fails if either binary is dynamically linked.

The resulting files can be copied to CentOS 7 without requiring the target's
glibc or libstdc++ versions:

```bash
scp build-musl-release/release/ssh/release_ssh_server \
    build-musl-release/release/ssh/release_ssh_cli \
    build-musl-release/release/ssh/config.json \
    build-musl-release/release/ssh/start.sh \
    build-musl-release/release/ssh/stop.sh \
    build-musl-release/release/ssh/health_check.sh \
    build-musl-release/release/ssh/yuan-ssh.service \
    user@centos7:/opt/yuan-ssh/
```

`linux-musl-static.cmake` is an x86_64 toolchain file. Set `MUSL_CC` and
`MUSL_CXX` when the cross compiler uses different names or absolute paths:

```bash
MUSL_CC=/opt/musl/bin/x86_64-linux-musl-gcc \
MUSL_CXX=/opt/musl/bin/x86_64-linux-musl-g++ \
JOBS=8 bash build_release_musl.sh
```

## Windows (MinGW)

SSH targets are available on Windows when building with MinGW.

Configure and build:

```bash
cmake -S . -B build-win-mingw-ssh -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DYUAN_ENABLE_SSH=ON -DYUAN_ENABLE_SSH_SFTP=ON
cmake --build build-win-mingw-ssh --target release_ssh_cli release_ssh_server -j 8
```

Output binaries:

- `build-win-mingw-ssh/release/ssh/release_ssh_cli.exe`
- `build-win-mingw-ssh/release/ssh/release_ssh_server.exe`

Quick verify:

```bash
build-win-mingw-ssh/release/ssh/release_ssh_cli.exe --version
```

## Current CLI Scope

`release_ssh_cli` currently supports:

- TCP connect and SSH version probe via `--probe`
- key exchange negotiation
- password authentication
- publickey authentication from `-i`
- known_hosts verification/update with strict host key policy options
- non-interactive `exec` command channels
- interactive shell mode when no command is provided
- PTY allocation for interactive TTY stdin, including terminal size, terminal modes, window-change, and SIGINT forwarding on Linux
- no-PTY shell mode for piped stdin, matching OpenSSH's default behavior for non-TTY stdin
- local forwarding via `-L`
- dynamic SOCKS5 forwarding via `-D`
- remote forwarding via `-R`
- OpenSSH-shaped options: `-p`, `-l`, `-i`, `-o`, `-F`, `-q`, `-v`, `-V`

Known limits:

- `-F` is accepted for OpenSSH-shaped compatibility, but full ssh_config file parsing is intentionally limited.
- The bundled CLI is a release smoke/utility client, not a full OpenSSH replacement.
- SFTP is supported by the server and validated with OpenSSH `sftp`; the bundled CLI does not implement an interactive SFTP client.
- ZMODEM/lrzsz (`sz`/`rz`) is not built in. PTY sessions pass bytes through, but use SFTP or forwarding for reliable file transfer.

For deeper interoperability validation, use OpenSSH client tools (`ssh`, `sftp`) against `release_ssh_server`.
