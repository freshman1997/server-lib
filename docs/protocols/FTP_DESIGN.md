# FTP 架构与生命周期

> 当前实现状态以 `protocol/ftp`、`server/services/ftp` 和
> `test/protocol/ftp` 为准。本文件描述控制连接、数据连接、runtime 注入
> 和关闭顺序。历史的 `delete this`/原始指针重构方案已删除。

## 1. 模块边界

```text
FtpService (CoreApp Service)
  └── ServerRuntimeHost
        └── FtpServer
              ├── AsyncListenerHost      control listener
              ├── FtpSession              control connection state
              └── FtpFileStream            passive/active data channel state
```

- `FtpService` implements `Service::init/start/stop` and
  `Service::on_attach(const RuntimeContext&)`.
- When `RuntimeContext::services.shared_runtime` is available, the service uses
  `ServerRuntimeHost::start_inline()` and the worker-owned runtime. Standalone
  startup uses the owned-runtime fallback.
- `FtpServer::serve(..., NetworkRuntime&)` accepts an explicit runtime. Its
  `get_runtime()` API returns `NonOwningPtr<NetworkRuntime>`.
- Live connections are held by `ConnectionPtr` or a concrete owner. Runtime
  components borrowed across an API boundary use `NonOwningPtr`.

## 2. Control and data sessions

The control session remains alive while a passive or active data transfer starts,
runs, and closes. A data-channel close only completes the transfer and releases
the data-session owner; it does not terminate the control session. `QUIT`, control
connection close, protocol failure, or service shutdown ends the control session.

`FtpSession` and `FtpFileStreamSession` remain callback-based internal connection
state machines. They are behind the server/session facade and do not define the
top-level service lifecycle.

## 3. Shutdown order

FTP follows the common three-stage shutdown contract:

1. Stop accepting control and data connections.
2. Close active data sessions and drain bounded output while the runtime remains
   active.
3. Stop the runtime and release `FtpServer`, session, and stream owners.

The service `stop()` path is idempotent. It does not call into a session after the
session owner has released it.

## 4. Transfer behavior

- Passive mode owns a listener for the data channel and associates accepted data
  connections with the control session.
- Active mode connects the data channel to the client endpoint through the
  runtime connector.
- File streams use explicit `shared_ptr`/`unique_ptr` ownership and preserve
  transfer completion state independently from the control connection.
- Upload/download completion is reported to the control session before the data
  channel owner is released.

## 5. Verification

The FTP test group covers commands, PORT/EPRT, EPSV, IPv6, active mode, automatic
fallback, end-to-end transfer, and the control/data close regression. Build and
run the focused group with:

```powershell
cmake --build build-full-verify --target ftp_commands ftp_port_command ftp_epsv_eprt ftp_e2e ftp_active_e2e ftp_client_active_mode ftp_auto_fallback ftp_ipv6 test_fix_verification -j 8
ctest --test-dir build-full-verify -R "^(ftp_commands|ftp_port_command|ftp_epsv_eprt|ftp_e2e|ftp_active_e2e|ftp_client_active_mode|ftp_auto_fallback|ftp_ipv6|ftp_fix_verification)$" --output-on-failure
```
