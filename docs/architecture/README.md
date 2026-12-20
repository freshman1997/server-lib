# Architecture Docs

- `CORE_REFACTOR_DECISIONS.md`：全仓架构重构决策、跨模块裁决、外层迁移清单与最终验证记录（已完成）。
- `RUNTIME_EXECUTION_MODEL.md`：当前运行时、协程、worker mode 与停机约束。
- `RUNTIME_WORKER_PLACEMENT_BENCHMARK.md`：worker placement、HTTP/IOCP 以及跨实现性能验证记录。

重构路线图、并行任务手册、历史风险快照和阶段性 baseline 已删除；最终架构以
`CORE_REFACTOR_DECISIONS.md` 及代码中的 `CoreBase`、`CoreRuntime`、`CoreApp`、
`ProtocolCommon`、`ServerCommon` 和 `PluginBridge` target 为准。
