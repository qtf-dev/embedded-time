# 更新日志 (Changelog)

本文件遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.0.0/) 与 [语义化版本 (SemVer)](https://semver.org/lang/zh-CN/) 规范。

## [1.0.0] - 2026-12-27

### 新增 (Added)
- 基于硬件端口依赖注入（`tm_port_t`）的纯 ISO C99 可移植时间基准组件。
- 无锁双读防撕裂 64 位单调毫秒与微秒时钟（`tm_get_ms / tm_get_ms64 / tm_get_us / tm_get_us64`），支持向下计数（SysTick）与向上计数（TIMx）及中断挂起边界修正。
- 32 位回绕安全时间差值/超时判定函数、非阻塞超时器 `tm_timeout_t` 与微秒级性能秒表 `tm_stopwatch_t`。
- 高精度回绕安全阻塞延时 `tm_delay_us` / `tm_delay_ms`（支持可选空闲/喂狗钩子）。
- 完整独立 C99 单元测试套件、CMake/CTest 与 GitHub Actions CI。
