# Plugin Protocol Service Status

## Current state

Plugin protocol services are app services declared in `plugin.json`. The host owns
listener binding, worker placement, runtime lifetime, framing, timeouts, connection
limits, resource guards, and shutdown. A plugin supplies the protocol handler.

Implemented:

- `protocol_services` manifest discovery before placement planning.
- `register_protocol_service` permission and capability snapshots.
- TCP and UDP listener adapters with explicit transport/framing validation.
- C++ `HostStreamConnection` / `PluginStreamProtocolHandler` and handler registry.
- `HostDatagramEndpoint` / `PluginDatagramProtocolHandler` for datagrams.
- `raw`, `line`, and `length_prefixed` framing with `max_frame_bytes`.
- Read, write, idle, connection-count, and write-buffer limits.
- Lua and TypeScript connection bindings, including line-echo examples.
- Resource cleanup on disable/unload, fault events, and worker/service-instance
  identity in logs and lifecycle events.
- TCP and UDP echo roundtrip regressions, framing boundary tests, timeout tests,
  and multi-worker identity isolation tests.

`type = "echo"` is an explicit built-in demo mapped to `builtin.echo`; it is not
the custom protocol extension API. Custom services use `type = "custom"`, provide
`handler`, and register a handler with the matching name.

## Manifest reference

```json
{
  "protocol_services": [
    {
      "name": "line_echo",
      "type": "custom",
      "transport": "tcp",
      "host": "127.0.0.1",
      "port": 9000,
      "handler": "line_echo.on_connection",
      "framing": "line",
      "read_timeout_ms": 30000,
      "idle_timeout_ms": 60000,
      "write_timeout_ms": 30000,
      "max_connections": 1024,
      "max_frame_bytes": 65536,
      "contract_id": "plugin.line_echo",
      "contract_version": 1
    }
  ]
}
```

`protocol` is accepted as the legacy spelling of `transport`. New manifests should
use `transport`. Privileged ports and wildcard binds require the corresponding
explicit capability and policy approval.

## Remaining work

- Outbound connection capability is declared and permission-checked, but the
  plugin-facing SDK does not expose an outbound connect operation yet.
- The capability model can be further split into finer-grained resource policies.
- In-process C++ plugins remain within the host process and therefore do not
  provide process-level memory or ABI fault isolation.

## Verification

Plugin contract, governance, Lua, TypeScript, stream, datagram, framing, fault,
and shutdown coverage is part of the normal plugin CTest group. The full Windows
verification run passed the plugin tests.
