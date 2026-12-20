# Core 架构重构决策文档

> 状态：已完成并全仓验证通过（2026-12-20）  
> 范围：`core/`（`base` / `runtime` / `app`）、`logger/net/`、`libs/`、`plugins/`、`protocol/`、`server/`、`release/`、`main.cpp` 及 `test/`  
> 策略：**彻底重构，不保留历史兼容层**；核心层与全部外层模块已完成迁移、跨模块架构收口与全仓 CTest 回归验证。

---

## 1. 重构背景与核心原则

现状 `core/` 存在分层漂移与历史包袱叠加问题：
- `core/base` 混杂过时工具（`owner_ptr.h`、`singleton.h`、`error.h`、空 `time.cpp`），`utils/` 分类混乱，而本该属于基础层的 `buffer`、`thread`、`eventbus`、`endian`、`platform`、`api` 却挂在 `core/core` 下。
- `core/core` 目录命名冗余且 CMake 靠 `GLOB_RECURSE + REMOVE_ITEM` 拼凑；`coroutine/` 膨胀为 14 个文件，存在双份 `RuntimeView`、三文件循环依赖拆分、悬垂指针/UAF 隐患、6 个 I/O Awaiter 大面积重复、以及 `Connection` 内部三套并行事件分发机制。
- `core/app` 中 `Bootstrap` 膨胀至 1,560 行且重启/熔断状态机完整复制两份；`RuntimeContext` 平铺 25 个字段且有 3 个重叠的 worker 数量字段；`Service` 混入指标钩子却缺少上下文注入、服务依赖图和健康检查。

### 核心设计原则
1. **严格单向分层**：`core/base` ← `core/runtime` ← `core/app`（`Logger` 保持独立，`core/base` 零日志/零网络/零第三方依赖）。
2. **单一真相源**：同一职责全仓只保留一套抽象（唯一的 `RuntimeView`、唯一的 `WorkerSupervisor` 状态机、唯一的 `ServiceDefinition` 注册路径、统一的 I/O Awaiter 状态机）。
3. **内存与生命周期安全优先**：消除裸 `[this]` 回调、悬垂 `Scheduler*`、析构未反注册 waiter/timer 等隐患。
4. **无历史包袱**：删除死代码、冗余别名、过渡包装类；规范头文件目录前缀与 CMake target。

---

## 2. 目标目录结构与 CMake Target

```text
core/
├── CMakeLists.txt
├── base/                               # Target: CoreBase（纯 C++20 基础设施，零网络/零日志）
│   ├── CMakeLists.txt
│   ├── include/base/
│   │   ├── api.h                       # 导出宏（原 core/core/include/api/api.h）
│   │   ├── endian.h                    # 字节序工具（原 core/core/include/endian/endian.hpp）
│   │   ├── platform.h                  # 跨平台错误与初始化守卫（原 core/core/include/platform/native_platform.h）
│   │   ├── scope_guard.h               # RAII 退出守卫（原 algorithm/scope_guard.h）
│   │   ├── time.h                      # 纯时钟接口 + time::test 测试时钟（去掉全局可变 tick 状态）
│   │   ├── sync/
│   │   │   └── spinlock.h              # 带 CPU pause / yield 退避的自旋锁
│   │   ├── buffer/                     # 从 core/core 迁入
│   │   │   ├── options.h
│   │   │   ├── byte_buffer.h
│   │   │   ├── byte_buffer_reader.h
│   │   │   └── buffer_chain.h
│   │   ├── encoding/                   # 从 base/utils 拆分
│   │   │   ├── base64.h
│   │   │   ├── base128.h
│   │   │   ├── utf.h
│   │   │   └── string_converter.h
│   │   ├── string/
│   │   │   └── string_util.h
│   │   ├── container/
│   │   │   ├── bounded_queue.h
│   │   │   ├── ring_buffer.h
│   │   │   ├── lru_cache.h
│   │   │   ├── ttl_cache.h
│   │   │   ├── recent_set.h
│   │   │   ├── compressed_trie.h       # 从 base/utils 迁入
│   │   │   └── simple_search.h         # 从 base/utils 迁入
│   │   ├── algorithm/
│   │   │   ├── bloom_filter.h
│   │   │   ├── consistent_hash.h
│   │   │   ├── top_k.h
│   │   │   └── wildcard_match.h
│   │   ├── id/
│   │   │   ├── id_generator.h
│   │   │   └── snowflake_id_generator.h
│   │   ├── rate/
│   │   │   ├── token_bucket.h
│   │   │   └── sliding_window_rate_limiter.h
│   │   ├── system/
│   │   │   └── resource_usage.h
│   │   ├── thread/                     # 从 core/core 迁入（零 Logger 依赖）
│   │   │   └── thread_pool.h
│   │   └── eventbus/                   # 从 core/core 迁入
│   │       ├── event_bus.h
│   │       └── event_type_registry.h
│   └── src/                            # 与 include/base/ 对称
│
├── runtime/                            # Target: CoreRuntime（原 core/core，事件循环 + 定时器 + 协程 + 网络）
│   ├── CMakeLists.txt                  # 显式列出源文件，删除 CoreSocket/CorePoller/CoreThread 碎片
│   ├── include/
│   │   ├── event/
│   │   │   └── event_loop.h
│   │   ├── timer/
│   │   │   ├── timer.h
│   │   │   ├── timer_handle.h
│   │   │   ├── timer_task.h
│   │   │   ├── timer_manager.h
│   │   │   ├── timer_manager_factory.h
│   │   │   ├── basic_timer.h
│   │   │   ├── heap_timer_manager.h
│   │   │   ├── wheel_timer.h
│   │   │   └── wheel_timer_manager.h
│   │   ├── coroutine/                  # 14 文件收敛为 5 个正交核心文件（纯异步，移除 sync_wait）
│   │   │   ├── task.h
│   │   │   ├── runtime_view.h
│   │   │   ├── completion_event.h
│   │   │   ├── io_result.h
│   │   │   └── io_awaitable.h
│   │   └── net/
│   │       ├── socket/                 # 可移动 RAII Socket + 值语义 InetAddress（零 SSL 耦合）
│   │       ├── poller/                 # IoEvent + 纯 fd 接口 Poller（移除 Channel 与死代码 PollScheduler）
│   │       ├── iocp/
│   │       ├── handler/                # 仅保留 ConnectionHandler / ConnectorHandler（移除 EventHandler / SelectHandler / make_non_owning_handler）
│   │       ├── security/
│   │       ├── connection/             # Connection + ConnectionWaiterSet（移除 StreamTransport / ConnectionHandle / ConnectionView）
│   │       ├── acceptor/               # 工厂返回 unique_ptr，移除 StreamListener 与 Channel 暴露
│   │       ├── connector/
│   │       ├── runtime/                # NetworkRuntime 始终独占组件（非拥有视图统一用 RuntimeView）
│   │       ├── session/
│   │       ├── async/
│   │       ├── auth_rate_limiter.h
│   │       ├── ip_policy.h
│   │       └── profiling.h
│   └── src/                            # 与 include/ 对称
│
└── app/                                # Target: CoreApp（规范化 include/app/ 前缀）
    ├── CMakeLists.txt
    ├── include/app/
    │   ├── app_config.h
    │   ├── runtime_context.h
    │   ├── service.h
    │   ├── service_descriptor.h
    │   ├── service_registry.h
    │   ├── app_events.h
    │   ├── application.h
    │   ├── worker_plan.h
    │   ├── endpoint_manager.h
    │   ├── worker_supervisor.h
    │   ├── bootstrap.h
    │   └── metrics/
    │       └── resource_usage_reporter.h
    └── src/
```

---

## 3. `core/base` 重构决策

### 3.1 直接删除
- `core/base/include/base/owner_ptr.h`：全部直接使用标准 `.get()`。
- `core/base/include/singleton/singleton.h`：移除头文件内 `using namespace std;` 与错误模板参数单例，不再在 `core/` 内提供全局单例工具。
- `core/base/include/base/error.h`：移除仅包含 4 个 `set_error` 重载的薄壳头文件。
- `core/base/src/base/time.cpp`：移除空壳源文件。
- `core/core/include/thread/runnable.h`：由 `std::function<void()>` / 模板 `submit` 统一表达任务，移除多余虚基类。

### 3.2 迁移与整理
- **迁入基础设施**：`api.h`、`endian.h`、`platform.h`、`buffer/*`、`thread/thread_pool.h`、`eventbus/*` 迁入 `core/base`，使纯内存/并发/基础设施与网络栈解耦。
- **重整子目录**：
  - `base/utils/` 拆分为 `base/encoding/`（`base64`、`base128`、`utf`、`string_converter`）与 `base/string/`（`string_util`）。
  - `compressed_trie.h`、`simple_search.h` 移入 `base/container/`。
  - `scope_guard.h` 移至 `base/scope_guard.h`。
  - `spinlock.h` 移至 `base/sync/spinlock.h`，自旋循环加入 `_mm_pause()` / `yield` 退避，避免纯空转。
- **`base/time.h` 瘦身**：
  - 保留 `steady_now_ms/us`、`system_now_ms/us/seconds/sec`、`localtime/gmtime`。
  - 删除全局可变 tick 状态（`init_time`、`get_passed_time`、`uint32_t now()`、`get_tick_count`）。
  - 测试时间覆写收敛到 `yuan::base::time::test` 命名空间。
- **`ThreadPool` 脱离 `Logger`**：移除 `thread_pool.cpp` 对 `Logger` 的依赖，确保 `CoreBase` 零外部业务依赖。

---

## 4. `core/runtime`（原 `core/core`）重构决策

### 4.1 协程层大幅精简（14 → 5 文件，纯异步模型）

| 变更 | 说明 |
|---|---|
| **删除** `sync_wait.h` | 纯协程异步架构，不再提供同步阻塞等待桥接；同步移除 `EventLoopExitReason`、`EventLoop::request_coroutine_resume()` 与 `RuntimeView::request_resume()`，`EventLoop::loop()` / `NetworkRuntime::run()` 直接返回 `void`（仅在 `test/core/coroutine_test_helper.h` 保留单测驱动辅助）。 |
| **删除** `scheduler.h` + `scheduler.cpp` | 虚基类 `Scheduler` 只有一个实现，直接通过 `EventLoop::post_coroutine` 调度。 |
| **删除** `connection_event_awaitable.h` | 全仓 0 调用的死代码。 |
| **删除** `runtime.h`、`runtime_view.hpp` | 打破 `RuntimeView` ↔ I/O Awaiter 循环依赖后无需三文件拆分。 |
| **删除** `queue_in_loop_awaitable.h`、`event_loop_timeout_awaitable.h`、`awaiter_timeout_state.h` | 内部实现收拢进 `runtime_view.h` 与 `io_awaitable.h`。 |
| **精简** `task.h` | 抽取公共 `TaskPromiseBase` 消除 `Task<T>`/`Task<void>` 重复；移除 `Task<T>::yield_value`；`take_result()` 改为非 `const` 方法避免 `const` 内 `std::move`；保留 `detach()` 异常回调机制。 |
| **统一** `runtime_view.h` | 全仓唯一的 `yuan::coroutine::RuntimeView`（仅含 `EventLoop*` + `TimerManager*`，16 字节值类型）。删除 `NetworkRuntime::RuntimeView`；删除 `run_mutex_`/`owner_thread_`；删除悬垂的 `mutable EventLoopScheduler scheduler_`；提供 `schedule()`、`dispatch_in_loop()`、`sleep_for()` 及 3 个定时器方法（`schedule`/`schedule_periodic`/`cancel_timer`，删除 `*_handle` 与 `*_forever_handle` 冗余别名）。`RuntimeView` 不再直接声明网络 I/O 方法，彻底打破循环依赖。 |
| **加固** `completion_event.h` | 使用 `std::atomic` 保护完成/唤醒状态，析构自动取消超时 timer，避免跨线程数据竞争与悬垂回调。 |
| **统一** `io_result.h` | 统一承载 `IoStatus`、`ReadResult`、`WriteResult`、`DatagramSendResult`、`ConnectResult`、`ConnectAwaitableResult`、`SslHandshakeResult`。 |
| **合并加固** `io_awaitable.h` | 合并 `stream_io_awaitable.h`、`datagram_io_awaitable.h`、`connect_awaitable.h`、`accept_awaitable.h`。抽取统一的 `detail::AsyncOpState`（单一 `shared_ptr` 承载原子完成态 + waiter 清理 + timer 清理 + 安全唤醒），所有 8 个 I/O Awaiter（`async_read`/`async_write`/`async_flush`/`async_close`/`async_ssl_handshake`/`async_receive_from`/`async_connect`/`async_accept`）全面消除裸 `[this]` 捕获与析构泄漏，且将原 `AsyncReadAwaiter` 的双 `shared_ptr` 分配压缩为单次分配。 |

### 4.2 网络层现代化重构（去 `Channel` 泄漏、统一所有权与 RAII）
- **彻底移除 `Channel`、`EventHandler`、`SelectHandler`、`PollScheduler`**：
  - 在 `net/poller/poller.h` 引入强类型位掩码 `IoEvent`（`none`/`read`/`write`/`except`），`Poller` 直接操作 `(fd, IoEvent, generation)`，彻底解耦 `Channel*`。
  - 在 `EventLoop` 中引入可移动 RAII 句柄 **`FdWatch`**（替代外部 `Channel` 与 `ExternalFdRegistration`）：`loop.watch_fd(fd, events, callback)` 自动注册、更新与析构反注册，线程安全；`TcpConnection`、`TcpAcceptor`、`UdpAcceptor` 不再持有 `unique_ptr<Channel>` 与假 `shared_ptr`（`self_handler_owner_`）。
  - 删除单实现虚基类 `EventHandler`（直接使用 `EventLoop*`）、删除 `SelectHandler`、删除仅用于暴露 `Channel*` 的 `StreamTransport` / `StreamListener`，`DatagramEndpoint` 改为语义化的 `enable_write_interest()`；`IocpTcpConnection` / `IocpStreamAcceptor` 不再被迫实现空壳 Reactor 方法。
- **统一智能指针与所有权模型**：
  - `Socket` 改造为可移动 RAII 值类型（`InetAddress` 改为直接值成员），移除 `Socket::connect()` 对 `SSLHandler` 的耦合，修正 `set_none_block` → `set_non_blocking`。
  - 工厂函数全面消除裸指针移交：`create_stream_acceptor(Socket)` / `create_datagram_acceptor(Socket, ...)` 返回 `std::unique_ptr`，`create_stream_connection(Socket)` 按值接收 `Socket`，`create_datagram_connection(..., std::unique_ptr<UdpAdapter>)`。
  - 删除 `ConnectionHandle` 与 `ConnectionView`，全仓统一使用 `ConnectionPtr`（`std::shared_ptr<Connection>`）表达共享所有权、`Connection&` 表达非拥有借用。
  - 删除 `make_non_owning_handler`、`make_aliasing_handler`、`FilteredConnectionHandler`，统一用真实的 `std::shared_ptr<ConnectionHandler>`；`Connection` / `Acceptor` 仅保留单一 `connection_handler()` 返回 `std::shared_ptr<ConnectionHandler>`。
  - 抽取 `ConnectionWaiterSet`（`net/connection/connection_waiter_set.h`）瘦身 `Connection` 基类，移除冗余 `FlushPolicy` / `send_owned` 与 `pending_read_coroutine_`。
- **UDP 传输栈现代化重构**：
  - 删除 `DatagramTransport` 混入接口与 `UdpInstance::input_packet_` 旁路字段，`UdpInstance` 直接管理 `std::shared_ptr<UdpConnection>` 并将收到的数据报通过 `UdpConnection::deliver_datagram(ByteBuffer)` 显式传递。
  - `UdpConnection` 仅继承 `Connection`（不再多继承 `TimerTask` / `SelectHandler` / `DatagramTransport`），采用 lambda 弱引用定时器和统一的按报文本身边界排队的发送队列（不再把 UDP 数据报按字节流切分，修正活跃连接误判空闲超时 bug，且不再强制要求安装 `ConnectionHandler` 才能 `flush`）。
  - `UdpAdapter` 补齐虚析构并由 `std::unique_ptr<UdpAdapter>` 独占持有；`KcpAdapter` 移除 `TimerTask` 继承改为 lambda 定时器。
  - `DatagramAcceptor` / `UdpAcceptor` 改用 `Socket` 值语义 + `FdWatch` RAII，并提供 `connect_peer()` 供 `AsyncDatagramClient` / `DatagramClientSession` 直接建立对端会话（消除客户端伪造 `on_recv()` 与 `dynamic_pointer_cast`）。
- **`NetworkRuntime` 收敛**：
  - 删除嵌套 `NetworkRuntime::RuntimeView`、`create_default_poller()`（统一用 `Poller::create_default()`）、双重 `owned_*` + 裸指针成员及非拥有构造（非拥有场景统一使用 `coroutine::RuntimeView`）；注册接口改为引用/智能指针传参。
- **`AsyncConnectionContext` 与 `session/` 优化**：直接持有 `ConnectionPtr`，`DefaultHandler` 使用静态共享实例，消除 `make_non_owning_handler` 与 `Channel` 耦合。
- **CMake 构建收敛**：删除 `src/net/socket/CMakeLists.txt`、`src/net/poller/CMakeLists.txt`、`src/thread/CMakeLists.txt` 三个碎片子工程，`core/runtime/CMakeLists.txt` 显式列出源文件并产出单一 `CoreRuntime` target。

---

## 5. `core/app` 重构决策

### 5.1 拆分 `RuntimeContext`（消除 25 字段平铺与重复字段）
将 `RuntimeContext` 拆分为 4 个职责清晰的子结构：
- **`AppConfig`**（`app/app_config.h`）：静态应用配置
  - `app_name`、`run_mode`（`single_thread` / `multi_thread` / `multi_process`）、`worker_count`（唯一 worker 数量真相源）；移除死配置 `WorkerProcessMode`。
  - `SupervisorPolicy`：`restart_failed_workers`、`max_restarts`、`restart_backoff_ms`、`restart_window_ms`、`circuit_failure_threshold`、`circuit_failure_window_ms`、`circuit_backoff_ms`
  - `MetricsConfig`：`resource_usage_enabled`、`resource_usage_interval_ms`
- **`WorkerIdentity`**：运行期 worker 身份（`worker_index`、`worker_count`、`is_worker_process`）
- **`ServiceIdentity`**：运行期 service 实例身份（`service_name`、`service_index`、`instance_index`、`instance_count`、`listener_reuse_port`）
- **`RuntimeServices`**：共享基础设施（`event_bus`、`service_registry`、`event_type_registry`、`shared_runtime`）

### 5.2 重构 `Service` 接口、生命周期与依赖管理
- **统一 `Service` 基类**（`app/service.h`）：
  - 统一生命周期返回契约：`init()` / `start()` / `run()` / `stop()` 均返回 `bool`。
  - 直接提供 `virtual void on_attach(const RuntimeContext &context) {}`，**删除 `RuntimeContextAwareService` 与 `dynamic_cast`**。
  - 移除 `resource_usage_timer_manager()` 与 `resource_usage_report_name()` 指标污染。
  - 增加 `HealthStatus`（`healthy` / `degraded` / `unhealthy`）与 `virtual HealthStatus health() const { return HealthStatus::healthy; }`。
  - 明确 `ServiceState`（`created` / `initialized` / `running` / `stopping` / `stopped` / `failed`）。
- **服务依赖拓扑与事务式回滚**（`app/service_descriptor.h` + `app/application.h` + `app/worker_plan.h`）：
  - `ServiceDescriptor` 增加 `std::vector<std::string> depends_on`，移除未使用的 `contract_id` / `contract_version`。
  - `Application::init()` / `start()` 按拓扑序执行，中途失败时逆序回滚已初始化/启动的服务并反注册 `ServiceRegistry`；`stop()` 按逆拓扑序停止并捕获单服务异常；补全全部内置生命周期/supervisor 事件类型注册。
  - 新增 `validate_worker_plan()`，在多 worker 启动前校验同 worker 依赖共置、重复服务与循环依赖。
  - 精简 `ServiceRegistry`：移除 `std::any`、`register_typed_service`、`find_typed_service` 与 `Application::add_typed_service` 旁路，`find_service_as<T>()` 统一基于 `std::dynamic_pointer_cast<T>`。
  - 分离 `ApplicationEvent` 与 `ServiceEvent` 字段，消除服务字段冗余。
- **删除 `RuntimePlan`**（`runtime_plan.h/.cpp`）：模式校验收敛到 `Application`/`Bootstrap` 内部。
- **`ResourceUsageReporter` 去全局化**：移除文件级全局静态 `process_reporter_running` / `process_reporter`，由 `Application` 或调用方按实例持有并随生命周期启停。

### 5.3 拆解 `Bootstrap` 上帝类与统一 `WorkerHost`
- **新增 `WorkerSupervisor`**（`app/worker_supervisor.h/.cpp`）：
  - 纯逻辑策略与状态机，统一管理所有 worker 的重启计数、滑动窗口、退避时间、全局限流熔断器（circuit breaker）、`SupervisorState`、`SupervisorReason`、`SupervisorSnapshot`。
  - 区分正常退出（`mark_worker_exited()`）与异常故障（`on_worker_failure()`），正常退出不误触发重启或熔断。
- **`Bootstrap` 瘦身为薄编排层 + 内部 `WorkerHost` 抽象**：
  - 抽出内部 `WorkerHost`（`InProcessWorkerHost` / `PosixProcessWorkerHost`），消除线程/进程双轨重复代码，共用 `populate_worker_application()`。
  - 统一 worker `NetworkRuntime` 注入与生命周期：`InProcessWorkerHost` 仅在 worker 线程退出事件循环后于同线程调用 `Application::stop()`（消除跨线程 `stop()` 竞态）；`PosixProcessWorkerHost` 子进程同样注入 worker 级 `NetworkRuntime`，通过自管道 + `EventLoop::watch_fd()` 实现异步信号安全的 `SIGINT`/`SIGTERM` 优雅停机。
  - `wait()` / `shutdown()` 使用条件变量事件唤醒。

---

## 6. `test/core` 同步重构决策

- 同步更新 `test/core/CMakeLists.txt` 链接目标为 `CoreBase`、`CoreRuntime`、`CoreApp`（以及独立的 `Logger`）。
- 按新头文件与新 API 全面迁移 `test/core/` 下所有单测，删除已移除旧 API（`schedule_handle`、`sync_wait_locked`、`owner_ptr`、`RuntimePlan`、`RuntimeContextAwareService` 等）的测试代码。
- 补充新架构关键能力测试：
  - 协程 Awaiter 析构取消安全（无 UAF / timer 正确取消）、`CompletionEvent` 超时与提前析构。
  - `Application` 服务依赖拓扑排序、循环依赖检测、逆序停机与健康检查聚合。
  - `WorkerSupervisor` 独立单元测试（重启退避、窗口抑制、熔断打开与自动恢复）。

---

## 7. 实施阶段与外层迁移备忘

### 实施顺序
1. **Phase 1 — `core/base`**：目录重整、迁入基础模块、清理旧文件、更新 `CoreBase` CMake 与相关 `test/core` 单测。
2. **Phase 2 — `core/runtime`**：目录重命名 `core/core` → `core/runtime`、精简协程层 14→6、收敛 `Connection` 与 `NetworkRuntime`、清理 CMake 碎片、迁移 `test/core` 网络与协程单测。
3. **Phase 3 — `core/app`**：`include/app/` 规范化、拆分 `RuntimeContext`、升级 `Service`/`Application`（依赖图+健康检查）、抽离 `WorkerSupervisor` 重写 `Bootstrap`、去全局化 `ResourceUsageReporter`、迁移并补充 `test/core` 应用层单测。
4. **Phase 4 — 验证**：编译并运行全部 `test/core` 测试套件，确认 100% 通过。

### 外层模块迁移清单（已完成）
- CMake 目标名变更：`Core` → `CoreRuntime`，`App` → `CoreApp`（`CoreBase` 保持不变）。
- Include 路径变更：
  - `app` 头文件统一加 `app/` 前缀（如 `app/application.h`、`app/bootstrap.h`、`app/service.h`）。
  - `base` 迁入与重整路径：`base/buffer/*`、`base/thread/thread_pool.h`、`base/eventbus/*`、`base/encoding/*`、`base/string/string_util.h`、`base/container/{compressed_trie,simple_search}.h`、`base/sync/spinlock.h`、`base/scope_guard.h`、`base/platform.h`、`base/endian.h`、`base/api.h`。
  - `coroutine` 合并路径：`coroutine/io_awaitable.h` 替代 `stream_io_awaitable.h` / `datagram_io_awaitable.h` / `connect_awaitable.h` / `accept_awaitable.h`；`coroutine/runtime_view.h` 替代 `coroutine/runtime.h`。
- API 变更：
  - `yuan::base::owner_ptr(x)` → `x.get()`。
  - `NetworkRuntime::RuntimeView` → `yuan::coroutine::RuntimeView`。
  - `runtime.read/write/flush/close(...)` → `yuan::coroutine::async_read/write/flush/close(runtime, ...)`。
  - `sync_wait` / `sync_wait_locked` → 已移除，外层客户端统一改为纯协程异步接口（`Task<T>` / `co_await`）。
  - `Channel` / `EventHandler` / `SelectHandler` / `StreamTransport` / `StreamListener` → 已移除，外部 fd 监听统一使用 `EventLoop::watch_fd()` 返回的 RAII `FdWatch`。
  - `ConnectionHandle` / `ConnectionView` → 已移除，统一使用 `ConnectionPtr`（`std::shared_ptr<Connection>`）或 `Connection&`。
  - `make_non_owning_handler` → 已移除，统一使用真实 `std::shared_ptr<ConnectionHandler>`。
  - `Socket` 改为可移动值类型，`create_stream_acceptor(Socket)` / `create_datagram_acceptor(Socket, ...)` 返回 `std::unique_ptr`；`set_none_block` → `set_non_blocking`。
  - `RuntimeContextAwareService` → 覆写 `Service::on_attach(const RuntimeContext &)`；`Service::start()` 返回 `bool`。
  - `RuntimeContext` 平铺字段 → `context.config` / `context.worker` / `context.service` / `context.services`；移除 `WorkerProcessMode`。
- `ServiceRegistry::register_typed_service` / `find_typed_service` / `Application::add_typed_service` → 已移除，统一使用 `add_service` + `find_service_as<T>()`。

---

## 8. 主控跨模块架构裁决（2026-12-20）

### 8.1 `ServerRuntimeHost` 独立归属

`ServerRuntimeHost` 独立迁移至 `server/common`，产出 `ServerCommon` target。`ServerCommon` 仅依赖 `CoreBase`、`CoreRuntime`、`CoreApp`，不得依赖具体协议库或业务服务；`ServerServices -> ServerProxy` 的反向依赖必须消除。迁移完成后删除 `server/services/include/server_runtime_host.h` 透传 shim。

### 8.2 `ProtocolCommon` 公共原语

在 `protocol/common` 建立 `ProtocolCommon` target，并新增：

- `ProtocolServerHost`：只借用外部 `NetworkRuntime&`，统一 listener/accept/stop 生命周期；`stop()` 必须在线程循环中清空 connection/datagram handler、工厂回调并完成有界活跃连接排空。
- `StreamRelay`：基于 `RuntimeView`、`ConnectionPtr`、`Task<void>`；支持 `HalfClosePolicy::propagate_eof` 和 `HalfClosePolicy::close_both_on_eof`，提供可选 ByteBuffer transform hook，并在错误/取消时唤醒双方 async read，禁止 detach 或悬空引用。

协议迁移采用分批策略：先以 DNS、HTTP、SOCKS5 等 2～3 个协议验证接口和关闭路径，通过对应单测后再分批扩展到 FTP、MQTT、RTSP、SMB、SSH、Shadowsocks、WebSocket。

### 8.3 `PluginBridge` 边界

`plugins/bridge` 只接收 `HttpServer&`，不依赖 `HttpService`、`ServerServiceHttp` 或 `ServerRuntimeHost`。服务组装层负责从具体服务取得 `HttpServer` 并传入 Bridge。

### 8.4 Worker 三段式停机

`CoreApp` 统一固化以下顺序：

1. Stop Listeners：停止服务接收新连接与新请求；
2. Drain I/O：在 shared runtime 仍运行期间执行有界排空，让活跃连接完成 `async_close`；
3. Stop Runtime & Cleanup：排空完成或超时关闭残余连接后，再停止 event loop、回收工作线程和销毁服务。

### 8.5 Redis 调用方与命令 API

`PluginRedisStorage` 与 `NasRedisMetadataStore` 保留显式 `SyncRedisClient + RedisIoContext` 薄壳，禁止重新引入隐式全局线程或单例。`libs/redis_cli` 通过 CRTP `RedisCommandsMixin`（`yuan/redis/commands.h`）统一向 `AsyncRedisClient`、`SyncRedisClient`、`PooledRedisClient` 提供全量强类型命令（String/Key/Hash/List/Set/ZSet/Server/Stream/Bitmap/Geo/Transaction/Script/Pipeline），并通过独立的 `AsyncRedisSubscriber` / `SyncRedisSubscriber`（`yuan/redis/subscriber.h`）提供完整 Pub/Sub 订阅与消息流消费能力。

### 8.6 全仓验证与收口修复记录

- **构建验证**：全仓开启全部模块与测试开关（`CoreBase` / `CoreRuntime` / `CoreApp` / `Logger` / `YuanRpc` / `redisCli` / `yredis` / `ProtocolCommon` / 18 个协议库 / `ServerCommon` / `ServerProxy` / `ServerServices` / `NasCore` / `PluginCore` / `PluginHost` / `PluginBridge` / 全部 `release/*` 与 `test/*`）100% 编译链接通过。
- **CTest 回归**：**117 / 117 通过（100%）**（含新增 `redis_cli_commands`，仅排除 2 个依赖本机未安装 Python `impacket` 的 `smbclient_nas_smoke*` 用例）。
- **非拥有借用指针与防误删收口**：
  - `core/base`：新增零开销 `yuan::NonOwningPtr<T>`（`base/non_owning_ptr.h`），禁用 `delete` 与隐式裸指针衰减，在编译期拦截外层误删。
  - `core/runtime` / `core/app`：`NetworkRuntime` 移除公有 `poller()`、补齐 `run_in_loop_sync()` / `watch_fd()` 外观方法，并将 `event_loop()` / `timer_manager()` 收口为引用返回（区分 `const`/非 `const` 重载）；`RuntimeView`、`CompletionEvent`、`RuntimeServices::shared_runtime` 及各类 Session / `AsyncListenerHost` / `AsyncDatagramClient` 的 `runtime()` 全部收口为 `NonOwningPtr`。
  - `protocol/` / `server/` / `plugins/`：`HttpServer` / `Socks5Server` / `MqttServer` / `SmbServer` / `SshServer` / `ShadowsocksServer` / `FtpApp` / `FtpServer` 的 `runtime()`、`SshSession::server()`、`BitTorrentService::nat_manager()`、`BitTorrentClient::get_nat_manager()`、`DownloadRuntimeCoordinator::get_nat_manager()` 与 `PluginLifecycleManager::CallLease::plugin()` 全部收口为 `NonOwningPtr`。
- **关键收口修复**：
  - `core/app`：`InProcessWorkerHost::spawn_worker()` 仅以 `state->started` 判定启动成功，消除短生命周期 worker 退出与 `bootstrap.run()` 的竞态。
  - `libs/redis_cli`：修正 `SyncRedisClient` 成员初始化顺序（`options_` 先于 `async_`），并将 `RedisIoContext::invoke()` 改为静态协程函数 `run_task_to_promise`，消除临时 lambda 闭包析构导致的悬空引用。
  - `protocol/http`：`HttpServer::sessions_` 改为 `std::shared_ptr<HttpSession>` 由连接协程与线程池任务共享持有，消除停机 `clear_sessions()` 触发的 UAF；移除 `HttpResponse` 中引发 MinGW 线程退出堆损坏的 `thread_local` 缓存；上传分片复制前先移除旧目标文件以规避 MinGW `copy_file(..., overwrite_existing)` 缺陷。
  - `protocol/ssh`：`SshLocalFileSystem::stat_to_attrs()` 对已打开文件句柄先 `fflush` 并通过 `_filelengthi64` / `::fstat` 读取实时大小，修复 Windows 下未关闭文件 `stat` 返回 0 的问题。
