# Runtime Worker Placement

## Current architecture

The application separates three concepts:

```text
Service        = business capability
Worker         = execution resource with NetworkRuntime/EventLoop/TimerManager
Endpoint       = listening resource owned and validated by EndpointManager
```

`Application` registers `ServiceDefinition` objects and factories. `build_worker_plan()`
maps definitions to worker-local service instances. `Bootstrap` materializes those
instances, injects `RuntimeContext`, starts them, and supervises their lifecycle.

```text
Application
  ServiceDefinition catalog
        |
  WorkerPlan[] ---- EndpointManager
        |
  Worker 0: NetworkRuntime + service instances
  Worker 1: NetworkRuntime + service instances
```

Supported placement modes are `singleton`, `all_workers`, `sharded`, `dedicated`,
and `disabled`. Dependencies are validated for co-location and cycles before
workers start.

## Implemented behavior

- In-process `multi_thread` workers each own a `NetworkRuntime` and receive it as
  `RuntimeContext::services.shared_runtime`.
- Services with a shared runtime use `ServerRuntimeHost::start_inline()` and do not
  create a private service thread.
- POSIX `multi_process` supervises one process per `WorkerPlan`; Windows/MinGW
  remains unsupported for this mode.
- `EndpointManager` validates private binds and replicated `reuse_port` binds before
  startup. `reuse_addr` and `reuse_port` are explicit `ListenOptions` fields.
- HTTP, DNS, FTP, MQTT, RTSP, SMB, SSH, SOCKS5, WebSocket, Proxy, and plugin
  service adapters participate in the shared-runtime service path.
- Plugin protocol services are discovered before placement and instantiated inside
  the worker that owns them. Worker/service-instance identity is carried in app,
  server, plugin, and lifecycle events.
- Worker failure recovery uses bounded backoff, restart windows, and suppression;
  normal worker exits do not trigger failure recovery.

## Listener and protocol boundaries

`ProtocolServerHost` and `StreamRelay` live in `ProtocolCommon`. `ServerRuntimeHost`
lives in `ServerCommon`. `PluginBridge` accepts `HttpServer&` and does not depend on
`HttpService` or a concrete server-service target.

HTTP shared-runtime startup and the Linux `SO_REUSEPORT` proof are covered by
`http_features` and `http_shared_reuse_port`. `IocpShardedAsyncListener` provides
the core transport path for assigning IOCP connections to runtime shards.

## Deliberate limits

- Windows/MinGW multi-process is unsupported.
- Same-listener POSIX prefork is not part of the contract.
- Shared-fd and single-owner endpoint strategies are not currently exposed as
  general placement modes.
- Full HTTP session, proxy, upload, timer, and shutdown state still needs a
  worker-local ownership proof before sharded HTTP becomes the default.
- Stateful protocols such as MQTT, RTSP, NAS/SMB, BitTorrent, and plugin hosts
  remain singleton-oriented unless their state distribution is explicitly designed.

## Verification

The worker-placement and lifecycle targets were included in the full Windows build.
The verified regression run passed 117/117 tests after excluding the two optional
SMB client tests that require `impacket.smbconnection`. Linux remains the required
native validation environment for epoll and shared-port HTTP behavior.
