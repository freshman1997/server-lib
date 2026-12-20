# 普通 Linux 用户部署指南

本指南适用于不使用 root、直接使用普通 Linux 用户运行 Yuan SSH 的场景。
普通用户部署支持 SSH 公钥登录、exec、PTY、SFTP 和 VS Code Remote-SSH。

下面示例使用：

```text
Linux 用户：yuan
SSH 用户：yuan
SSH 端口：22222
安装目录：/home/yuan/yuan-ssh
SFTP 根目录：/home/yuan
```

请将示例中的 `yuan` 替换为实际 Linux 用户名。

## 1. 准备部署目录

把 musl 静态发布包拷贝到目标 Linux 后解压：

```bash
mkdir -p "$HOME/yuan-ssh"
tar -xzf yuan-ssh-Linux-x86_64-musl-static.tar.gz \
  -C "$HOME/yuan-ssh" \
  --strip-components=1
cd "$HOME/yuan-ssh"
```

确认服务端是静态程序：

```bash
file ./release_ssh_server
ldd ./release_ssh_server
```

预期输出包含：

```text
statically linked
not a dynamic executable
```

## 2. 配置 SSH 公钥

在 Windows 上查看公钥：

```powershell
Get-Content "$env:USERPROFILE\.ssh\id_rsa.pub"
```

或者使用 Ed25519：

```powershell
Get-Content "$env:USERPROFILE\.ssh\id_ed25519.pub"
```

在 Linux 普通用户下创建 SSH 目录：

```bash
mkdir -p "$HOME/.ssh"
chmod 700 "$HOME/.ssh"
```

将 Windows 公钥完整地放入：

```bash
$HOME/.ssh/authorized_keys
```

设置权限：

```bash
chmod 600 "$HOME/.ssh/authorized_keys"
```

检查公钥指纹：

```bash
ssh-keygen -lf "$HOME/.ssh/authorized_keys"
```

Windows 私钥对应的指纹必须和这里的某一行一致。

## 3. 配置普通用户 SSH 服务

编辑：

```bash
nano "$HOME/yuan-ssh/config.json"
```

推荐配置：

```json
{
  "bind_address": "0.0.0.0",
  "port": 22222,
  "app_name": "yuan-ssh-user",
  "host_key_path": "hostkey/ssh_host_ed25519_key",
  "banner": "Yuan SSH user deployment",
  "software_version": "YuanSSH_Musl_User_1.0",
  "sftp_root_dir": "/home/yuan",
  "username": "yuan",
  "linux_user": "yuan",
  "authorized_keys_path": "/home/yuan/.ssh/authorized_keys",
  "password": "",
  "enable_publickey_auth": true,
  "enable_password_auth": false,
  "enable_sftp": true,
  "enable_port_forwarding": true,
  "auth_failure_delay_ms": 250
}
```

### 字段说明

| 字段 | 普通用户部署建议 |
|---|---|
| `bind_address` | `0.0.0.0` 允许局域网访问；只本机测试可用 `127.0.0.1` |
| `port` | 使用大于 `1024` 的端口，例如 `22222` |
| `username` | SSH 登录用户名，普通用户部署时设置为当前 Linux 用户 |
| `linux_user` | 设置为当前 Linux 用户；也可以留空表示使用启动进程用户 |
| `sftp_root_dir` | 设置为当前用户可访问的目录，例如 `/home/yuan` |
| `authorized_keys_path` | 设置为当前用户的 authorized_keys 文件 |
| `enable_password_auth` | 建议保持 `false` |
| `enable_port_forwarding` | VS Code Remote-SSH 必须为 `true` |

普通用户不能直接监听 22 端口。使用：

```text
22222、22022、10022
```

不要使用：

```text
22
```

## 4. 检查目录权限

```bash
chmod 700 "$HOME/.ssh"
chmod 600 "$HOME/.ssh/authorized_keys"
chmod 600 "$HOME/yuan-ssh/config.json"
chmod 600 "$HOME/yuan-ssh/hostkey/ssh_host_ed25519_key"
test -r "$HOME/yuan-ssh/config.json"
test -r "$HOME/yuan-ssh/hostkey/ssh_host_ed25519_key"
test -r "$HOME/.ssh/authorized_keys"
test -r "$HOME" && test -x "$HOME"
```

普通用户启动时，服务不会执行 UID/GID 切换；它会检查配置的 `linux_user`
是否和当前进程用户一致。

## 5. 启动服务

直接启动：

```bash
cd "$HOME/yuan-ssh"
./release_ssh_server --config "$HOME/yuan-ssh/config.json"
```

后台启动：

```bash
cd "$HOME/yuan-ssh"
./start.sh
```

查看状态：

```bash
ss -ltn | grep ':22222'
tail -f "$HOME/yuan-ssh/server.log"
```

停止：

```bash
./stop.sh
```

启动成功时日志包含：

```text
release_ssh_server listening on 0.0.0.0:22222
auth methods: publickey=on, password=off
linux user: yuan
```

## 6. 本机验证

```bash
ssh -i "$HOME/.ssh/id_ed25519" \
  -p 22222 \
  -o IdentitiesOnly=yes \
  -o StrictHostKeyChecking=no \
  yuan@127.0.0.1 \
  'id -un; printf "$HOME\n"; pwd'
```

预期：

```text
yuan
/home/yuan
/home/yuan
```

验证 SFTP：

```bash
sftp -P 22222 \
  -i "$HOME/.ssh/id_ed25519" \
  -o IdentitiesOnly=yes \
  yuan@127.0.0.1
```

## 7. Windows SSH 配置

编辑 Windows 文件：

```text
C:\Users\jackeyuan\.ssh\config
```

RSA 私钥示例：

```sshconfig
Host yuan-linux-local
    HostName 192.168.96.128
    Port 22222
    User yuan
    IdentityFile C:\Users\jackeyuan\.ssh\id_rsa
    IdentitiesOnly yes
    PreferredAuthentications publickey
    PubkeyAuthentication yes
    ServerAliveInterval 30
    ServerAliveCountMax 3
```

Ed25519 私钥示例：

```sshconfig
Host yuan-linux-local
    HostName 192.168.96.128
    Port 22222
    User yuan
    IdentityFile C:\Users\jackeyuan\.ssh\id_ed25519
    IdentitiesOnly yes
    PreferredAuthentications publickey
    PubkeyAuthentication yes
```

PowerShell 测试：

```powershell
ssh -vvv `
  -i "$env:USERPROFILE\.ssh\id_rsa" `
  -o IdentitiesOnly=yes `
  -o PreferredAuthentications=publickey `
  -p 22222 `
  yuan@192.168.96.128
```

日志中应看到：

```text
Offering public key
Server accepts key
Authentication succeeded (publickey)
```

首次连接看到的：

```text
ED25519 key fingerprint
```

是服务器 host key 指纹，不是客户端登录密钥类型。

## 8. VS Code Remote-SSH

1. Windows 安装 `Remote - SSH` 扩展。
2. 先确认 PowerShell 的 SSH 命令可以登录。
3. 确认服务端配置中：

```json
"enable_port_forwarding": true
```

4. 在 VS Code 执行：

```text
Remote-SSH: Connect to Host...
```

5. 选择：

```text
yuan-linux-local
```

VS Code 会通过 SSH `exec` 启动：

```text
/home/yuan/.vscode-server/
```

并通过 SSH 转发访问远程 loopback 端口。日志中看到：

```text
listeningOn==127.0.0.1:<port>==
```

表示远程 VS Code Server 已成功启动。

如果日志出现：

```text
TCP port forwarding appears to be disabled
administratively prohibited: Channel open denied
```

请将 `enable_port_forwarding` 改为 `true`，重启服务后再连接。

## 9. 普通用户 systemd user service

普通用户不能写入：

```text
/etc/systemd/system/
```

可以使用 user service：

```bash
mkdir -p "$HOME/.config/systemd/user"
cp "$HOME/yuan-ssh/yuan-ssh.service" \
  "$HOME/.config/systemd/user/yuan-ssh.service"
```

编辑 user service，改成普通用户路径：

```ini
[Unit]
Description=Yuan SSH user service
After=network.target

[Service]
Type=simple
WorkingDirectory=/home/yuan/yuan-ssh
ExecStart=/home/yuan/yuan-ssh/release_ssh_server --config /home/yuan/yuan-ssh/config.json
Restart=on-failure
RestartSec=2s
NoNewPrivileges=true
PrivateTmp=true
LimitNOFILE=65536

[Install]
WantedBy=default.target
```

启动：

```bash
systemctl --user daemon-reload
systemctl --user enable --now yuan-ssh
systemctl --user status yuan-ssh
```

如果希望用户退出登录后服务继续运行：

```bash
loginctl enable-linger yuan
```

## 10. 健康检查

```bash
SSH_HOST=127.0.0.1 \
SSH_PORT=22222 \
SSH_USER=yuan \
SSH_KEY_PATH="$HOME/.ssh/id_ed25519" \
SERVER_BIN="$HOME/yuan-ssh/release_ssh_server" \
CLI_BIN="$HOME/yuan-ssh/release_ssh_cli" \
bash "$HOME/yuan-ssh/health_check.sh"
```

## 11. 常见问题

### `Permission denied (publickey)`

确认 Windows 私钥对应的公钥已经完整写入：

```bash
$HOME/.ssh/authorized_keys
```

确认权限：

```bash
chmod 700 "$HOME/.ssh"
chmod 600 "$HOME/.ssh/authorized_keys"
```

Windows 使用 RSA 时，确认 SSH 配置中的 `IdentityFile` 指向实际 RSA 私钥，
并设置：

```sshconfig
IdentitiesOnly yes
```

### 普通 SSH 可以登录，但 VS Code 失败

确认：

```json
"enable_port_forwarding": true
```

然后重启 server。VS Code 需要动态转发，普通 SSH 登录本身不需要它。

### 端口无法监听

普通用户不能监听 1024 以下端口。改用：

```json
"port": 22222
```

### SFTP 找不到文件

SFTP 根目录会映射为 `/`。例如：

```text
sftp_root_dir=/home/yuan
/home/yuan/test.txt -> SFTP 中的 /test.txt
```
