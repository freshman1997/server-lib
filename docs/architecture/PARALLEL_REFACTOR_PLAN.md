# 全仓重构进度与并行拆分执行手册

> 文档用途：供多个并行会话按模块领取任务、独立改造与验证；汇总与跨模块架构决策统一回到主控会话裁决。  
> 基线日期：2026-12-20  
> 核心架构决策基准：`docs/architecture/CORE_REFACTOR_DECISIONS.md`

---

## 1. 当前总体进度

### 已完成并验证通过

| 模块 | 状态 | 验证结果 |
|---|---|---|
| `core/base` (`CoreBase`) | 已完成 | `test/core` 35/35 CTest 全部通过 |
| `core/runtime` (`CoreRuntime`) | 已完成 | `test/core` 35/35 CTest 全部通过（含单调递增 `Connection::connection_id_` 修复） |
| `core/app` (`CoreApp`) | 已完成 | `test/core` 35/35 CTest 全部通过 |
| `logger/net` | 已完成 | `test_net_logger.exe` 通过 |
| `libs/` (`YuanRpc`, `YuanMysql`) | 已完成 | `rpc_wire_protocol`、`rpc_local_bus` 通过 |
| `libs/redis_cli` (`redisCli`, `yredis`) | **阶段 1 编译迁移已完成；需阶段 2 深度重构** | `redis_cli_parsing` 通过；存在事件循环并发冲突、假异步、健康检查线程自引用泄漏、RESP/值模型过重等架构问题，见 **Track F** |
| `protocol/`（全部 18 个协议库） | **阶段 1 编译迁移已完成** | 18 个库均可基于 `CoreBase`/`CoreRuntime` 编译通过；已更新 8 个 `test/protocol/` 文件；阶段 2 深度架构重构待并行推进 |
| `plugins/` (`PluginCore`, `PluginLua`, `PluginTypeScript`, `PluginHost`, `HelloWorld`, `LineEchoProtocol`) | **95% 完成** | 全部构建通过；`test/plugin` 3/4 通过（`plugin_contracts`、`plugin_host_smoke`、`lua_plugin`），仅剩 1 个已知根因的 `plugin_governance` SIGSEGV |

### 当前唯一阻塞点（已定位根因）
- `test_plugin_governance.exe` 在 `test_protocol_service_handler_fault_events` 卸载 `LineEchoProtocol.plugin` 后触发 SIGSEGV。
- **GDB 定位的精确根因**：`PluginProtocolServiceAdapter::stop()` 调用 `stop_protocol_listener()` 后紧接着 `host_->stop()` 执行 `FreeLibrary(LineEchoProtocol.plugin)`；但 `AsyncListenerHost::close()` 未清空 `state_->conn_handler`（其 lambda 捕获了来自 `LineEchoProtocol.plugin` DLL 的 `std::function<std::unique_ptr<PluginStreamProtocolHandler>(...)>`）。若 `state_` 或协程/连接对象在 `FreeLibrary` 后才析构，调用 `std::_Function_base::~_Function_base()` 会跳转到已卸载 DLL 中的 `_M_manager` 代码地址导致段错误。
- **修复方向**：见下方 **Track A**。

### 尚未迁移/重构的模块
- `plugins/bridge`（依赖 `ServerServices`）
- `server/`（`server/proxy`、`server/services`、`server/nas`、`server/match`）及根 `main.cpp` / `CMakeLists.txt` 的 `Test` 目标
- `release/`（11 个子工程）
- `protocol/` 阶段 2 深度架构整理（去重复、收拢公共 host/relay/runner 原语、消除裸指针与单例残留）
- `libs/redis_cli/` 阶段 2 深度架构重构（同步/异步模型、连接池、RESP 编解码与值类型、目录与公共头规范化，见 **Track F**）
- `test/` 剩余测试套件（`test/protocol`、`test/proxy`、`test/nas`、`test/network`、`test/benchmark`）

---

## 2. 全局硬性约束（所有并行会话必须遵守）

1. **不保留历史兼容层**：直接迁移至新头文件路径、新 CMake target 与新 API，不新增 shim/wrapper/typedef 兼容旧接口。
2. **`core/` 默认只读冻结**：除非主控会话明确批准（例如 Track A 中的 `AsyncListenerHost::close()` 修复），各并行会话不得擅自修改 `core/base`、`core/runtime`、`core/app` 的公共 API。
3. **目录隔离原则**：每个并行会话只改自己负责的目录，**不要**同时修改根目录 `CMakeLists.txt` 或其他 Track 的目录，避免合并冲突。
4. **环境与构建约定**：
   - 平台：Windows + MinGW + PowerShell（禁止使用 `&&`，请使用 `; if ($LASTEXITCODE -eq 0) { ... }`）。
   - 建议每个并行会话使用**独立的构建目录**（如 `build-track-a`、`build-track-b`），或使用 git worktree，避免共用 `build-core-refactor/` 互相覆盖 CMake 缓存。
   - 关键字段避坑：`AppConfig` 使用 `worker_count`（不是 `worker_threads`）；`AsyncConnectionContext` 提供 `connection()`（不是 `native_handle()`）。

---

## 3. 核心 API 与路径迁移速查表

各并行会话统一按此表替换（完整依据见 `docs/architecture/CORE_REFACTOR_DECISIONS.md`）：

### 3.1 CMake Target 变更
- `Core` → `CoreRuntime`
- `App` → `CoreApp`
- `CoreBase` 保持不变

### 3.2 头文件路径变更
- `core/app` 全部增加 `app/` 前缀：
  - `application.h` → `app/application.h`
  - `bootstrap.h` → `app/bootstrap.h`
  - `service.h` → `app/service.h`
  - `runtime_context.h` → `app/runtime_context.h`
  - `service_registry.h` → `app/service_registry.h`
  - `service_descriptor.h` → `app/service_descriptor.h`
  - `app_events.h` → `app/app_events.h`
- `core/base` 路径重整：
  - `buffer/*` → `base/buffer/*`
  - `thread/thread_pool.h` → `base/thread/thread_pool.h`
  - `eventbus/*` → `base/eventbus/*`
  - `base/utils/{base64,base128,utf,string_converter}.h` → `base/encoding/*.h`
  - `base/utils/string_util.h` → `base/string/string_util.h`
  - `base/utils/{compressed_trie,simple_search}.h` → `base/container/*.h`
  - `base/spinlock.h` → `base/sync/spinlock.h`
  - `base/algorithm/scope_guard.h` → `base/scope_guard.h`
  - `platform/native_platform.h` → `base/platform.h`
  - `endian/endian.hpp` → `base/endian.h`
  - `api/api.h` → `base/api.h`
  - **已删除**：`base/owner_ptr.h`、`singleton/singleton.h`、`base/error.h`、`thread/runnable.h`
- `coroutine` 合并：
  - `stream_io_awaitable.h` / `datagram_io_awaitable.h` / `connect_awaitable.h` / `accept_awaitable.h` → `coroutine/io_awaitable.h`
  - `coroutine/runtime.h` → `coroutine/runtime_view.h`
  - **已删除**：`coroutine/sync_wait.h`、`coroutine/scheduler.h`

### 3.3 高频 API 变更
- `yuan::base::owner_ptr(x)` → `x.get()`
- `NetworkRuntime::RuntimeView` → `yuan::coroutine::RuntimeView`
- `runtime.read/write/flush/close(...)` → `yuan::coroutine::async_read/write/flush/close(runtime, ...)`
- `ConnectionHandle` / `ConnectionView` → `ConnectionPtr`（`std::shared_ptr<Connection>`）或 `Connection&`
- `make_non_owning_handler(...)` → 真实 `std::shared_ptr<ConnectionHandler>`
- `Socket` 为可移动值类型；`set_none_block` → `set_non_blocking`；`create_stream_acceptor(std::move(sock))` 返回 `std::unique_ptr`
- `RuntimeContextAwareService` 已删除 → 直接在 `Service` 子类覆写 `void on_attach(const RuntimeContext &context) override;`
- `void Service::start()` → `bool Service::start() override;`（返回启动是否成功）
- `RuntimeContext` 平铺字段改为 4 组：
  - `context.config.{app_name, run_mode, worker_count, supervisor, metrics}`
  - `context.worker.{worker_index, worker_count, is_worker_process}`
  - `context.service.{service_name, service_index, instance_index, instance_count, listener_reuse_port}`
  - `context.services.{event_bus, service_registry, event_type_registry, shared_runtime}`
- `Application::add_typed_service<T>(...)` / `ServiceRegistry::register_typed_service` 已删除 → 统一使用 `Application::add_service(...)` + `ServiceRegistry::find_service_as<T>(name)`
- `Bootstrap` 运行状态查询统一通过 `const auto snapshot = bootstrap.supervisor_snapshot();` 获取。

---

## 4. 并行任务拆分（6 个独立 Track）

> 推荐并行顺序：**Track A、Track B、Track C（独立子项目部分）、Track D、Track F** 可立即同时开启；**Track B** 完成后解锁 **Track C（依赖 ServerService 的部分）**、**Track A 的 `plugins/bridge`** 和 **Track E 全量测试**；**Track F** API 拍板并完成后同步适配 `plugins/host` 与 `server/nas` 两处调用方。

### Track A：`plugins/` 收尾（修复 `plugin_governance` 崩溃）+ `plugins/bridge` 检查

- **负责目录/文件**：
  - `core/runtime/include/net/async/async_listener_host.h`（仅限 `close()` 生命周期修复，已预批准）
  - `plugins/host/src/plugin_protocol_service_adapter.cpp`
  - `plugins/bridge/**`（待 Track B 合并后最终联编）
  - `test/plugin/**`
- **核心任务**：
  1. 修复 `test_plugin_governance.exe` 卸载 `LineEchoProtocol.plugin` 后的 SIGSEGV：
     - 在 `AsyncListenerHost::close()` 中，确保在事件循环线程上及时清空 `state_->conn_handler = {};` 与 `state_->default_handler.reset();`，避免捕获了插件 DLL 回调的 `std::function` 延迟到 `FreeLibrary` 之后才析构。
     - 检查 `PluginProtocolServiceAdapter::stop_protocol_listener()`：确认 `datagram_acceptor_` 及其 `PluginDatagramConnectionHandler`（内含 `datagram_factory`）、`listener_`、`connection_tracker_` 内所有持有插件回调的对象都在 `host_->stop()`（执行 `FreeLibrary`）**之前**彻底销毁或排空。
  2. 顺带排查 `plugin_protocol_service_adapter.cpp:2440` 中若干用例触发 `still has active connections after shutdown drain timeout` 的原因（确认是测试客户端未断开还是关闭信号未唤醒读协程）。
  3. 检查 `plugins/bridge/src/plugin_http_bridge.cpp` 及 `plugins/bridge/CMakeLists.txt`，列出其对 `ServerServices`/`HttpProto`/`CoreApp` 的迁移改动。
- **验收命令**：
  ```powershell
  cmake --build build-core-refactor --target test_plugin_contracts test_plugin_governance test_lua_plugin -j 8; if ($LASTEXITCODE -eq 0) { ctest --test-dir build-core-refactor -R "plugin" --output-on-failure }
  ```
  **验收标准**：`test/plugin` 4/4 全部 Passed，无 SegFault。

---

### Track B：`server/` 全模块重构与迁移 + `main.cpp`

- **负责目录/文件**：
  - `server/proxy/**`
  - `server/services/**`
  - `server/nas/**`
  - `server/match/**`
  - `main.cpp`
  - `CMakeLists.txt`（仅第 184 行 `Test` 目标的 `App Core` → `CoreApp CoreRuntime`）
- **核心任务**：
  1. **`server/proxy`**：
     - `server/proxy/CMakeLists.txt`：`App Core` → `CoreApp CoreRuntime`。
     - 梳理 `ServerRuntimeHost`（目前位于 `server/proxy/include/server_runtime_host.h`，`server/services/include/server_runtime_host.h` 有透传 shim）：更新 `ServerRuntimeHost` 适配 `CoreApp`/`CoreRuntime`（`on_attach`、分组 `RuntimeContext`）。*（架构决策点：是否将 `ServerRuntimeHost` 抽离到独立公共头/库以消除 `ServerServices` 对 `ServerProxy` 的反向依赖？请给出评估并交主控会话拍板，本 Track 可先完成迁移编译通过。）*
     - 迁移 `ProxyService`、`ForwardProxyService`：`void start()` → `bool start()`，`set_runtime_context()` → `on_attach()`。
  2. **`server/services`**：
     - 迁移全部 12+ 个服务类：`BitTorrentService`、`BitTorrentHttpAdmin`、`DnsService`、`HttpService`、`MqttService`、`Socks5Service`、`WebSocketService`、`RtspService`、`FtpService`、`SshService`、`SmbService`、`NasService`、`NasSmbAdapter`。
     - 统一替换头文件为 `app/service.h`、`app/runtime_context.h`；`void start() override` → `bool start() override`；`set_runtime_context(const RuntimeContext&) override` → `on_attach(const RuntimeContext&) override`；更新所有 `RuntimeContext` 平铺字段访问为分组字段。
  3. **`server/nas`**：
     - 检查 `NasCore` 源码中对 `CoreBase`、`HttpProto`、`WebDavProto`、`redisCli` 的引用，修复任何旧头文件或旧 API。
  4. **`server/match`**：
     - `server/match/CMakeLists.txt`：`App Core` → `CoreApp CoreRuntime`。
     - `server/match/include/match_config.h`：移除 `#include "singleton/singleton.h"` 与 `Singleton<>` 继承（改为普通配置类或局部静态访问器）。
     - `server/match/include/match_service.h` / `src/` / `main.cpp`：迁移 `Service` 签名、`app/application.h`、`app/bootstrap.h`、`add_service` 与分组 `RuntimeContext`。
  5. **根目录 `main.cpp` 与 `CMakeLists.txt`**：
     - 更新 `main.cpp` 头文件、`context.config.*`、`add_service`、`supervisor_snapshot()`，删除未使用的 `g_should_exit` / `signal_handler` 死代码。
- **验收命令**：
  ```powershell
  cmake -S . -B build-track-b -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DYUAN_BUILD_SERVERS=ON -DYUAN_BUILD_EXAMPLE=ON -DYUAN_BUILD_RELEASE=OFF -DYUAN_BUILD_PLUGINS=OFF -DYUAN_TEST_BUILD_CORE=OFF -DYUAN_TEST_BUILD_PLUGIN=OFF -DYUAN_TEST_BUILD_PROTOCOL=OFF -DYUAN_TEST_BUILD_PROXY=ON -DYUAN_TEST_BUILD_NAS=ON -DYUAN_TEST_BUILD_NETWORK=OFF -DYUAN_TEST_BUILD_BENCHMARK=OFF
  cmake --build build-track-b -j 8; if ($LASTEXITCODE -eq 0) { ctest --test-dir build-track-b --output-on-failure }
  ```

---

### Track C：`release/` 11 个发布应用迁移

- **负责目录/文件**：
  - `release/**`（11 个子目录：`filesync`, `dns`, `proxy`, `mini_nginx`, `bt_downloader`, `nas`, `ftp`, `ssh`, `mqtt`, `rtsp`, `webrtc`）
- **分批策略（减少等待 Track B）**：
  - **第一批（不依赖 `server/`，可立即独立编译验证）**：`filesync`、`dns`、`ftp`、`ssh`、`rtsp`、`webrtc`。
  - **第二批（依赖 `ServerProxy`/`ServerService*`，可先改代码，待 Track B 合并后联编）**：`proxy`、`mini_nginx`、`bt_downloader`、`nas`、`mqtt`。
- **核心任务**：
  1. 更新全部 11 个子目录的 `CMakeLists.txt`：`Core` → `CoreRuntime`，`App` → `CoreApp`。
  2. 更新所有 `.h`/`.cpp` 中的头文件前缀（`app/application.h`、`app/bootstrap.h`、`app/runtime_context.h`、`base/*`、`coroutine/*`）。
  3. 迁移 API：`RuntimeContext` 分组字段、`add_service` 替代 `add_typed_service`、`bootstrap.supervisor_snapshot()` 替代已移除的平铺方法、`Socket`/`ConnectionPtr`/`RuntimeView` 新签名。
  4. 顺带排查各 `release/*` 中明显的架构坏味道（如重复的 CLI 信号处理、裸指针生命周期、残留 `singleton.h`），记录在交接报告中供主控决策。
- **验收命令（第一批独立验证）**：
  ```powershell
  cmake -S . -B build-track-c -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DYUAN_BUILD_RELEASE=ON -DYUAN_BUILD_SERVERS=OFF -DYUAN_BUILD_EXAMPLE=OFF -DYUAN_BUILD_PLUGINS=OFF -DYUAN_BUILD_TESTS=OFF
  cmake --build build-track-c --target release_filesync_server release_filesync_client release_filesync_tests release_dns_server release_ftp_server release_ftp_cli release_ssh_server release_ssh_cli release_rtsp_server release_webrtc_server -j 8
  ```

---

### Track D：`protocol/` 阶段 2 深度架构重构

- **负责目录/文件**：
  - `protocol/**`（18 个协议库）
- **背景**：所有 18 个协议库已完成阶段 1（能基于 `CoreBase`/`CoreRuntime` 正常编译）。本 Track 专注**架构质量提升**。
- **核心任务**：
  1. **梳理并提交重构方案（先审计、再按批准清单落地）**：
     - 统计各协议服务端的重复模式：重复手写 `NetworkRuntime` + `AsyncListenerHost` + 后台线程启停、重复手写双向 TCP/UDP relay、重复手写同步阻塞封装协程（`std::promise` / `std::condition_variable` 驱动 `Task`）。
     - 检查各协议中的全局单例 / 静态可变状态（如 `protocol/http/include/ops/config_manager.h` 等）、裸指针所有权隐患（类似此前已修复的 `socks5_server.cpp` 中 `udp_sock.release()` 空指针解引用）、不规范的错误/关闭路径。
     - 检查跨协议公共依赖边界（是否存在不必要的跨协议耦合或 `include_directories` 污染）。
  2. **可直接落地的模块内重构（不涉及新增跨模块公共库的部分）**：
     - 清理各协议内部死代码、多余兼容宏、裸指针所有权问题、异常安全与连接关闭清理遗漏。
     - 对每个改动过的协议，确保其库目标与对应的 `test/protocol/<proto>` 单测编译通过并运行通过。
  3. **需要主控拍板的跨协议抽象**：
     - 是否引入 `protocol/common`（或扩展 `CoreRuntime`）提供统一的 `ProtocolServerBase` / `StreamRelay`？请列出具体涉及的协议清单、接口草案与收益，交回主控会话决策后再实施。

---

### Track E：剩余测试套件迁移与回归验证

- **负责目录/文件**：
  - `test/benchmark/**`
  - `test/network/**`
  - `test/proxy/**`
  - `test/nas/**`
  - `test/protocol/**`（补全尚未迁移的协议测试）
- **核心任务**：
  1. `test/benchmark/CMakeLists.txt`：`Core App` → `CoreRuntime CoreApp`，迁移 `core_runtime_benchmark` 与 `game_benchmark` 源码。
  2. 迁移 `test/network/`、`test/proxy/`、`test/nas/` 中的旧头文件路径、旧 `RuntimeContext`/`Service`/`Connection` API。
  3. 逐个检查 `test/protocol/` 下全部 15 个子目录（`bit_torrent`, `dns`, `ftp`, `http`, `mqtt`, `rtc`, `rtcp`, `rtsp`, `shadowsocks`, `smb`, `socks5`, `ssh`, `webdav`, `webrtc`, `websocket`），补全未迁移的测试文件。
  4. 标注出哪些测试依赖 `ServerService*` 或 `release_*`（等 Track B/C 合并后统一拉通）。
  **验收命令（独立可跑部分）**：
  ```powershell
  cmake -S . -B build-track-e -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DYUAN_BUILD_SERVERS=OFF -DYUAN_BUILD_RELEASE=OFF -DYUAN_BUILD_PLUGINS=OFF -DYUAN_TEST_BUILD_CORE=ON -DYUAN_TEST_BUILD_NETWORK=ON -DYUAN_TEST_BUILD_BENCHMARK=ON -DYUAN_TEST_BUILD_PROTOCOL=OFF -DYUAN_TEST_BUILD_PROXY=OFF -DYUAN_TEST_BUILD_NAS=OFF -DYUAN_TEST_BUILD_PLUGIN=OFF
  cmake --build build-track-e -j 8; if ($LASTEXITCODE -eq 0) { ctest --test-dir build-track-e --output-on-failure }
  ```

---

### Track F：`libs/redis_cli/` 深度架构重构（含 `yredis` CLI）

- **负责目录/文件**：
  - `libs/redis_cli/**`（`CMakeLists.txt`、`src/**`、`include/**`、`cli/**`、`test/**`）
  - **外部调用方（仅 2 处，本 Track 先在汇报中给出新接口迁移对照，待主控拍板 API 后统一或由对应 Track 适配）**：
    - `plugins/host/src/plugin_redis_storage.cpp`
    - `server/nas/src/nas_redis_metadata_store.cpp`

- **现状核心架构问题清单（逐项必须解决）**：
  1. **事件循环与并发模型硬伤（最严重）**：
     - `RedisRegistry::get_instance()` 是全局单例 `NetworkRuntime`，每次同步命令都通过 `sync_wait_task()` 尝试 `run_mutex_.try_lock()` 独占驱动 `EventLoop::loop()`。多线程并发使用默认 `RedisClient` 会直接抛 `"redis event loop is already running on another thread"`；在已有 `EventLoop` 协程线程内调用更会阻塞或冲突。
     - `RedisClientPool` 为规避该冲突，给池中**每个连接**都新建了一套完整的 `RedisRegistry`（独立 `NetworkRuntime` + `EventLoop` + `Poller` + `TimerManager`），并通过类型擦除的 `std::shared_ptr<void>` 注入，资源开销大且类型不安全。
     - **假异步**：`async_cmd_impl.cpp` 中 `command_async` / `get_async` / `set_async` / `ping_async` 等方法只是 `co_await runtime.schedule()` 后直接调用同步阻塞方法，既阻塞事件循环又与 `sync_wait_task` 冲突。
     - **补丁式执行器**：`RedisAsyncExecutor` 为绕开同步阻塞又单独起工作线程 + 队列 + 定时器，超时后提前恢复协程但后台同步命令不可取消；且内部残留 `SimpleTask<T>` 别名而非直接使用 `yuan::coroutine::Task<T>`。
  2. **生命周期、线程安全与状态机缺陷**：
     - **自引用泄漏**：`RedisClient::start_health_check()` 在独立 `std::thread` 中捕获 `shared_from_this()`，并把线程对象存在 `Impl` 中——未由 `shared_ptr` 管理会抛 `bad_weak_ptr`，若调用方未显式调用 `close()` / `stop_health_check()` 则 `client_ptr` 循环引用导致对象与线程永久泄漏。
     - **锁与 IO 回调竞态**：`execute_command()` 持 `std::recursive_mutex operation_mutex_` 阻塞等待，而 `on_read()` / `on_error()` / `on_close()` 无锁读写 `conn_`、`last_cmd_`、`multi_cmd_`、`subcribe_cmd`、`reader_`，依赖脆弱的同线程假设。
     - **连接池持锁阻塞**：`RedisClientPool::get_round_robin_client()` 在持有 `pool_mutex_` 时执行 `client->ensure_connected()`（内含 `sleep_for` 同步重试），单连接故障会卡死整个连接池；且连接池自带的 `health_check_thread_` 与单客户端健康检查完全重复。
     - **无借出/归还（Lease）语义**：`RedisClientPool` 直接暴露 `shared_ptr<RedisClient>`，多线程拿到同一连接只能靠 `operation_mutex_` 串行化，且会互相覆盖 `last_error_` 和 `MULTI` 事务状态。
     - **位掩码与状态失真**：`RedisState` 枚举值（1/2/4/5/6）与 `1 << state` 混用；`RedisState::timeout` 从未设置导致 `is_timeout()` 恒假；`Impl` 反向持有裸指针 `RedisClient *client_`。
  3. **值模型、错误处理与 RESP 协议缺陷**：
     - **无意义堆分配**：`cmd_builder.h` 把每个参数包装成 `shared_ptr<RedisValue>`（`StringValue` + `enable_shared_from_this`），进入 `DefaultCmd::set_args` 后立即 `to_string()` 转成 `std::string` 并丢弃所有 `shared_ptr`。
     - **错误语义分裂**：`on_read()` 收到 `resp_error` 时把错误挪到 `last_error_` 并把命令结果置为 `nullptr`，而 `PipelineCmd` / `MultiCmd` 子项却保留 `ErrorValue`；`NullValue` 靠 `get_type() == 0` 魔法数判断；`last_error_` 是客户端级全局状态（多线程共享连接会互相覆盖）。调用方（`PluginRedisStorage`、`NasRedisMetadataStore`）被迫各自复制一堆 `is_redis_error` / `is_redis_null` / `as<StringValue>()` 样板代码。
     - **协议解析缺陷**：
       - 解析逻辑静态耦合在 `DefaultCmd::unpack_result` 中；`DefaultCmd::unpack` 遇多余字节自动合并成 `ArrayValue` 掩盖帧失步风险。
       - `PipelineCmd::unpack` 遇 `need_more_bytes` 回退到第 0 条命令重头解析，大 pipeline 分包时退化为 $O(N^2)$。
       - `MultiCmd::unpack` 忽略了 `WATCH` 冲突时 Redis `EXEC` 返回 Null（`$-1\r\n` / `*-1\r\n`）的标准协议语义。
       - `MULTI` 期间普通命令静默返回 `nullptr`，与出错返回的 `nullptr` 无法区分。
  4. **目录、接口与命名规范问题**：
     - 无 `include/` 目录，`CMakeLists.txt` 直接把 `src/` 导出为 `PUBLIC` include 目录，导致外部 `#include "internal/def.h"`、`#include "option.h"` 污染全局头文件空间；使用 `GLOB_RECURSE` 收集源文件。
     - `RedisClient` 通过 10 个 `.inc` 文件在单类内平铺 100+ 方法；存在全仓扩散的拼写错误（`SubcribeCmd` / `subcribe_cmd.h` / `is_subcribe` / `unsubcribe` / `punsubcribe`）。

- **目标重构架构与落地方式**：
  1. **分层与目录规范**：
     - 建立 `libs/redis_cli/include/yuan/redis/` 公共头目录，私有实现留在 `libs/redis_cli/src/`；`CMakeLists.txt` 显式列出源文件（删除 `GLOB_RECURSE`），仅导出 `include/`。修正所有 `subcribe` → `subscribe` 拼写。
  2. **彻底重构值类型与返回契约**：
     - 将 `RedisValue` 改为轻量**值语义**（如 `std::variant<std::monostate, bool, int64_t, double, std::string, RedisError, RedisArray, RedisMap>` + 便捷访问器 `is_null()`/`is_error()`/`as_string()`/`as_int()`/`as_array()`/`as_map()`），彻底消除 `enable_shared_from_this` 继承层次与每次命令的 `shared_ptr` 分配风暴。
     - 引入统一返回类型 `RedisResult<T>`（或 `RedisReply` 明确区分传输/超时错误与 RESP 协议错误），移除客户端级易竞态的 `last_error_` 状态。
  3. **独立、流式、增量的 RESP2/RESP3 编解码层**（`resp_codec.h/.cpp`）：
     - 编码器直接将 `std::span<const std::string_view>` / 零拷贝参数序列化到 `yuan::buffer::ByteBuffer`，消除 `Command` 虚基类与中间 `std::string` 拼装。
     - 解码器独立于命令对象，采用**增量状态机**处理 `Pipeline`（逐条消费已完整解析的回复，避免 $O(N^2)$ 回退），并正确支持 `EXEC` 返回 Null（`WATCH` 冲突）与 RESP3 基本类型。
  4. **纯协程异步优先 + 清晰的连接/运行模型**（与 `core/runtime` 对齐）：
     - **底层核心为纯协程 `AsyncRedisConnection` / `AsyncRedisClient`**：直接基于 `core/runtime` 的 `yuan::coroutine::RuntimeView`、`async_connect`、`async_read`、`async_write`、`async_close` 实现（**不自带私有 `NetworkRuntime`、不使用 `sync_wait_task`、不手写 `ConnectionHandler` 回调拼接**），天然支持 `co_await` 与超时取消，可直接嵌入任何 `NetworkRuntime` / `CoreApp` worker 线程。
     - **连接内请求队列与真正 Pipeline**：同一条连接可支持有序 in-flight 队列（或显式 `Pipeline` 批量构造对象 `auto pipe = conn.pipeline(); pipe.get(...).set(...); co_await pipe.exec();`）以及显式 `Transaction` 作用域对象（替代 `multi_cmd_` 隐式全局态）和独立 `PubSubSession`（协程流式 `co_await sub.next_message()`，不再与普通命令混用状态）。
     - **同步外观（可选薄壳 `SyncRedisClient`）**：仅面向 CLI（`yredis`）或极少数同步调用场景，在内部持有**单条专属后台 IO 线程**（或共享一个明确生命周期的 `RedisIoContext` 线程池，**严禁全局隐式单例**）通过 `std::promise`/`future` 或条件变量桥接 `AsyncRedisClient`，彻底删除 `RedisRegistry` 单例、`sync_wait_task`、假异步 `async_cmd_impl.cpp` 和补丁类 `RedisAsyncExecutor`。
  5. **重构 `RedisClientPool`**：
     - 整个连接池共享同一个（或按配置 N 个）`NetworkRuntime` IO 线程，不再 1 连接 1 `NetworkRuntime`。
     - 采用 **RAII 租约模式**（`PooledRedisClient` / `acquire()` 借出，析构自动归还并重置未完成状态；支持协程 `co_await pool.acquire()`），避免多线程并发踩同一条连接。
     - 重连与健康检查**绝不持 `pool_mutex_` 执行网络 I/O**；使用 `NetworkRuntime` 的 `TimerHandle` 周期探活，彻底移除手写 `std::thread` 健康检查线程及 `shared_from_this()` 循环引用。
  6. **收敛 `RedisClient` 命令 API**：
     - 核心层只保留通用 `execute(cmd, args...)`、`pipeline()`、`transaction()`、`subscribe()`；常用类型化命令（String/Hash/List/Set/ZSet/Key/Stream/Script）拆分为轻量命令构造器或组合视图，不再靠 10 个 `.inc` 塞进单个头文件。

- **需交回主控拍板的决策点**（可在动手实现核心层前先确认，或实现后在汇报中列出）：
  1. 同步调用方（`PluginRedisStorage`、`NasRedisMetadataStore`、`yredis`）是统一保留薄壳 `SyncRedisClient`（基于显式 `RedisIoContext`），还是将 `PluginRedisStorage` / `NasRedisMetadataStore` 一并异步化？
  2. 现有 100+ 快捷命令方法是否保留为自由函数/分组命令视图，还是裁剪为高频子集 + 通用 `command(...)`？

- **验收命令**：
  ```powershell
  cmake -S . -B build-track-f -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DYUAN_BUILD_LIBS=ON -DYUAN_BUILD_SERVERS=OFF -DYUAN_BUILD_RELEASE=OFF -DYUAN_BUILD_PLUGINS=OFF -DYUAN_BUILD_PROTOCOLS=OFF -DYUAN_BUILD_EXAMPLE=OFF -DYUAN_TEST_BUILD_CORE=OFF -DYUAN_TEST_BUILD_PLUGIN=OFF -DYUAN_TEST_BUILD_PROTOCOL=OFF -DYUAN_TEST_BUILD_PROXY=OFF -DYUAN_TEST_BUILD_NAS=OFF -DYUAN_TEST_BUILD_NETWORK=OFF -DYUAN_TEST_BUILD_BENCHMARK=OFF
  cmake --build build-track-f --target redisCli yredis redisCliParsingTest redisCliE2ETest redisCliStressTest -j 8; if ($LASTEXITCODE -eq 0) { ctest --test-dir build-track-f -R "redis" --output-on-failure }
  ```
  **验收标准**：
  - `redisCli`、`yredis` 及全部测试目标零警告编译通过。
  - `redis_cli_parsing`（补充 RESP2/RESP3、大 pipeline 增量分包、`EXEC` Null 响应、错误帧恢复单测）全部通过；若本机无运行中的 Redis 实例，需新增基于本地 mock TCP server（使用 `CoreRuntime` `AsyncListenerHost`）的离线集成测试，覆盖连接、超时、断线重连、pipeline、transaction、pubsub、连接池并发借还与析构安全（验证无线程泄漏/无 UAF）。

---

## 5. 各并行会话的汇报模板（汇总给主控做决策）

每个并行会话完成任务后，请按以下格式输出简明总结，粘贴回主控会话：

```markdown
### [Track X] 完成汇报
- **修改文件列表**：（`git diff --stat`）
- **已完成重构/迁移项**：（简述关键改动）
- **编译与测试验证结果**：（具体命令 + 通过/失败数）
- **遗留问题 / 依赖阻塞**：（是否依赖其他 Track 或 `core/` 修改）
- **需主控决策的架构问题**：
  1. 问题背景 + 备选方案 A/B + 推荐方案及理由
```

---

## 6. 主控会话最终汇总与决策清单

当各并行 Track 汇报回来后，主控会话负责：
1. **架构决策拍板**：
   - `ServerRuntimeHost` 归属（保留在 `server/proxy` 还是抽离公共层消除 `ServerServices -> ServerProxy` 依赖）。
   - `protocol/` 是否抽取公共 `StreamRelay` / `ProtocolServerHost` 原语及落点位置。
   - `libs/redis_cli/` 外部调用方（`PluginRedisStorage`、`NasRedisMetadataStore`、`yredis`）采用显式 `RedisIoContext` 同步薄壳还是全面协程异步化，以及快捷命令 API 的裁剪/分组方案。
   - 根目录 `CMakeLists.txt` 中遗留的全局 `include_directories(...)`（第 70-76 行）和兼容变量（`HTTP_USE_SSL`/`WS_USE_SSL`）的最终清理。
2. **合并冲突检查与全仓联调**：
   - 开启全部开关（`YUAN_BUILD_SERVERS=ON`、`YUAN_BUILD_RELEASE=ON`、`YUAN_BUILD_EXAMPLE=ON`、`YUAN_BUILD_PLUGINS=ON`、`YUAN_BUILD_TESTS=ON` 及全部 `YUAN_TEST_BUILD_*=ON`）。
   - 执行全仓编译与全量 `ctest --output-on-failure`。
3. **更新架构文档**：
   - 将最终落地的跨模块架构决策回写至 `docs/architecture/CORE_REFACTOR_DECISIONS.md` 与 `docs/architecture/README.md`。
