# Runtime Execution Model

## Scope

This document describes the runtime that is currently implemented. The authoritative
API is in `core/runtime`; application composition and worker supervision are in
`core/app`.

## Layering

```text
CoreBase -> CoreRuntime -> CoreApp
                         -> ServerCommon / ProtocolCommon -> services and protocols
```

- `CoreBase` contains buffers, containers, time, synchronization, the thread pool,
  and event-bus primitives. It has no network or logger dependency.
- `CoreRuntime` owns `EventLoop`, pollers, timers, sockets, connections, acceptors,
  sessions, coroutine tasks, and I/O awaitables.
- `CoreApp` owns service definitions, worker plans, endpoint validation,
  application lifecycle, health checks, and `WorkerSupervisor`.
- `ServerCommon` and `ProtocolCommon` provide shared host/relay primitives without
  creating protocol-to-service dependency cycles.

## Runtime ownership

`NetworkRuntime` owns one poller, one timer manager, and one event loop. A worker
runtime is normally injected through `RuntimeContext::services.shared_runtime`.
Services with an injected runtime use `ServerRuntimeHost::start_inline()`; services
without one may use the owned-runtime fallback in `ServerRuntimeHost`.

Borrowed runtime access uses `yuan::NonOwningPtr<T>`. `event_loop()` and
`timer_manager()` return references, and the public runtime facade exposes
`run_in_loop_sync()` and `watch_fd()` rather than exposing the poller.

Long-lived connections use `net::ConnectionPtr` (`std::shared_ptr<Connection>`).
`AsyncConnectionContext` keeps the connection alive while a session coroutine is
active. `ConnectionWaiterSet` is separate from the business
`ConnectionHandler`, so asynchronous I/O does not replace protocol handlers.

## Coroutine model

`Task<T>` is lazy and resumes on its owning event loop. `RuntimeView` carries
non-owning access to the event loop and timer manager. `CompletionEvent`, the
unified `coroutine/io_awaitable.h`, and scheduler-backed dispatch/sleep awaitables
are the supported coroutine primitives.

Synchronous edges are explicit adapters. `RedisIoContext` is one example: it owns
an explicit `NetworkRuntime` thread and bridges `SyncRedisClient` calls to an
`AsyncRedisClient`. There is no implicit global runtime used by Redis.

## Run modes

### `single_thread`

Application starts services sequentially. A service may use the worker runtime or
its owned-runtime fallback. Coroutine I/O is supported.

### `multi_thread`

`WorkerPlan` creates in-process worker runtimes. Each worker has its own
`NetworkRuntime`/`EventLoop` and receives a worker-local `RuntimeContext`. Service
placement can be `singleton`, `all_workers`, `sharded`, `dedicated`, or `disabled`.

### `multi_process`

On POSIX, `Bootstrap` supervises one process per `WorkerPlan`, supports bounded
restart/backoff, and emits worker/supervisor events. Windows/MinGW does not support
this mode. Same-listener prefork sharing is not part of the current contract.

## Endpoint and worker placement

`EndpointManager` validates endpoint conflicts before worker startup. `ListenOptions`
keeps `reuse_addr` and `reuse_port` explicit. Linux shared-port HTTP is covered by
`http_shared_reuse_port`; Windows uses IOCP completion workers and does not rely on
`SO_REUSEPORT`.

`IocpShardedAsyncListener` assigns accepted connections to runtime shards. It is
the supported transport primitive for sharded IOCP experiments; full HTTP session
state still has to be kept worker-local before making sharded HTTP the default.

## Shutdown contract

Worker shutdown is ordered:

1. Stop listeners and reject new work.
2. Drain active I/O and close connections within the configured bound.
3. Stop the runtime, join worker threads, and destroy services.

`WorkerSupervisor` distinguishes normal exits from failures and applies bounded
restart and suppression policies to failed workers.

## Verification

The Windows full verification build completed successfully. CTest passed 117/117
tests when the two `smbclient_nas_smoke*` tests requiring Python
`impacket.smbconnection` were excluded. The IOCP completion-port regression also
passed ten consecutive standalone runs. Native epoll was not compiled in that
Windows run; Linux validation remains the platform check for the epoll path.
