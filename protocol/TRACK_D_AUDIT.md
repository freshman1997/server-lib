# Track D protocol architecture audit

基于 2026-12-20 工作树代码的审计记录。本文只记录 `protocol/**` 的事实和建议；跨协议公共抽象不在本轮实现。

## 覆盖范围

审计了以下 18 个协议库：`bit_torrent`、`dns`、`ftp`、`http`、`mqtt`、`quic`、`rtc`、`rtcp`、`rtsp`、`shadowsocks`、`smb`、`socks5`、`ssh`、`stun`、`tunnel`、`webdav`、`webrtc`、`websocket`。

## 代码事实

### host/runtime/runner 重复

- `http`、`ftp`、`dns`、`mqtt`、`rtsp`、`smb`、`socks5`、`ssh`、`shadowsocks`、`websocket` 的 server/client entry 在模块内自行创建 `std::unique_ptr<NetworkRuntime>`，再绑定 `AsyncListenerHost` 或 datagram/session host，并在 `serve()`/`run()` 中驱动 runtime。
- `bit_torrent` 的 client、UDP tracker、DHT/peer listener 也分别持有或接收 `NetworkRuntime`；`ftp` 还为 active/passive data channel 单独创建 listener。
- 典型重复顺序是：创建 runtime → bind host → `run_async().resume().detach()` → `runtime.run()`；停止顺序在各库不一致，有的先关 listener，有的 dispatch 后才关 listener，有的只停止自有 runtime。
- 当前没有协议间共享的 host/runner 原语；各协议 CMake target 直接链接 `CoreRuntime`，`websocket`/`webdav`/`bit_torrent` 等只按功能依赖其他协议库。

### relay/同步封装

- `socks5`、`shadowsocks`、`websocket/proxy`、`ssh/connection`、`bit_torrent` 内存在双向连接转发或 UDP relay；它们各自处理读循环、半关闭、错误回调和 close。
- `http` 的部分操作仍使用线程/条件变量桥接任务；`bit_torrent` 的 tracker/NAT 代码存在后台 `std::thread`。协议库没有共用 relay 或同步等待公共实现。
- `CORE_REFACTOR_DECISIONS.md` 已删除 core 层 `sync_wait`，本审计未新增同步桥接。

### 单例和静态可变状态

- HTTP：`HttpConfigManager::get_instance()`、`ContentParserFactory::get_instance()`、`SseManager::instance()`。
- FTP：`ServerContext::get_instance()`、`CommandFactory::get_instance()`，命令注册使用函数内 `static bool once`。
- 其他发现的静态可变状态包括 MQTT 的全局 session ID、SMB 的函数内全局 tree ID、WebRTC mock ICE transaction counter，以及若干协议内的 thread-local/random/cache 状态。
- 这些单例的移除会改变外部配置/注册入口或需要把状态注入 server/session，不能在本轮仅改 `protocol/**` 的安全清理中完成。

### 裸指针和所有权边界

- `smb::SmbSession`、`mqtt::MqttSession` 同时保存 `weak_ptr` owner 和未使用的 raw connection pointer；`SmbSession` 的 `Connection*` 构造路径尤其无法表达所有权。
- `websocket` entry 的 data handler、`websocket/common` 的 connection/runtime/config、`smb`/`shadowsocks` handler 都是非拥有裸指针 API，调用方生命周期由模块外保证。
- `SmbShare`、`TreeConnection`、SMB dispatcher 返回的查找指针均借用受 mutex 保护的容器；不能在持锁外长期保存或跨异步边界使用。
- SMB local file system 的 `void*` file handle 是 C 风格资源句柄，当前由 `unique_ptr` 创建后 `release()` 交给接口，再由显式 `close(void*)` 回收；这是局部 API 设计债务，需另行决定是否改成 typed RAII handle。
- Shadowsocks UDP association map 以 `Connection*` 为 key，但 association 内保留 `shared_ptr`；关闭时必须先清理映射再释放 association，不能仅依赖裸 key。

### 错误/关闭路径

- `dns::DnsServer::stop()` 只停止自有 runtime，关闭 session 的动作依赖 `serve()` 在 runtime 返回后的路径；外部 runtime 模式下没有对称的 stop-time session close。
- `mqtt::MqttServer::stop()` 仅在自有 runtime 分支 dispatch 关闭 listener 和连接；外部 runtime 分支不关闭 listener。
- `http` init 失败路径已主动 reset 自有 runtime；`rtsp`、`mqtt`、`smb` 等 stop 主要通过 runtime dispatch，外部 runtime 分支由调用方负责驱动事件循环，生命周期契约未统一。
- `socks5` stop 会同步轮询 drain timeout；`shadowsocks` stop 清理 UDP association，但 relay 协程的统一 drain 语义仍缺少公共约定。
- 多数 connection handler 在错误、EOF、业务拒绝分支直接 `ctx.close()`；这是模块内可接受的终止方式，但各协议对 session registry/relay peer 的清理责任不同。

### 跨协议耦合

- `websocket` PUBLIC 链接 `HttpProto`，并直接使用 HTTP request/response/context；`webdav` PUBLIC 链接 `HttpProto`；`bit_torrent` PUBLIC 链接 `HttpProto`；`rtsp` 依赖 `RtcProto`/`RtcpProto`；`webrtc` 依赖 `RtcProto`/`RtcpProto`。
- 上述依赖大多是协议语义复用而非 include directory 污染；但 `websocket` proxy 与 HTTP 类型的直接耦合会阻止抽取只依赖 CoreRuntime 的通用 host。
- 本轮未新增 `protocol/common`，也未改变这些 PUBLIC 链接边界。

## 本轮直接落地

1. HTTP `ContentParserFactory` 的内部注册表改用 `shared_ptr<ContentParser>`，消除“容器拥有 shared_ptr、索引保存裸指针”的双重表示；`HttpPacket` 的已有 parser owner API 不变。
2. SMB tree ID 计数器从函数内静态可变变量移到每个 `SmbSession` 的 atomic 成员，避免不同 session 共享可变状态和并发递增数据竞争。
3. WebRTC mock ICE transaction counter 改为 atomic，避免多个 adapter/线程同时生成 transaction ID 时的数据竞争。
4. DNS stop 在停止 runtime 前关闭 datagram session；MQTT 外部 runtime 模式的 stop 现在也关闭 listener。

## 暂不落地、需主控决策

- `protocol/common` 的 `ProtocolServerHost`：候选协议为 `dns`、`ftp`、`http`、`mqtt`、`rtsp`、`smb`、`socks5`、`ssh`、`shadowsocks`、`websocket`；建议接口只接收 `NetworkRuntime&`，提供 `bind/start_accepting/close`，绝不拥有外部 runtime。收益是统一 listener close 和 accept task 生命周期；代价是各协议 handler、UDP listener 和现有 `serve()` 入口需要迁移。
- `protocol/common` 的 `StreamRelay`：候选协议为 `socks5`、`shadowsocks`、`websocket/proxy`、`ssh`、`bit_torrent`。建议以 `RuntimeView`、两个 `ConnectionPtr`、方向策略和半关闭策略构造，返回 `Task<void>`；必须先确定 EOF 到 `shutdown_write()`、错误时双端 close、加密 framing 是否允许插入的契约。
- HTTP/FTP/SSE/command/config 单例：A 是按 server/application 实例注入状态，B 是保留模块单例但移除 `enable_shared_from_this` 和全局 mutable owner。推荐 A，因测试隔离和多 server 实例都更清晰，但会涉及外部调用方 API，需主控统一迁移。
- SMB/MQTT/WebSocket handler 的裸指针：A 是 `shared_ptr`/`weak_ptr` 明确所有权，B 是保留借用引用并在 server stop 前显式清空。推荐 A 用于长期异步回调，B 可作为低冲突过渡；需主控确定 API 破坏范围。

