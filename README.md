# Portable Embedded Timebase (`embedded-time`, C99)

一个高精度、无撕裂、零外部依赖、零动态内存分配的嵌入式 ISO C99 时间基准组件，适用于裸机 MCU（ARM Cortex-M / RISC-V / DSP）、RTOS 及桌面仿真平台。

## 核心特性

- **硬件完全解耦（端口依赖注入）**：通过 `tm_port_t` 抽象节拍周期与亚毫秒计数器（同时支持向下计数如 Cortex-M `SysTick->VAL` 与向上计数如 `TIMx->CNT`），不依赖任何芯片寄存器头文件。
- **无锁双读防撕裂（Double-Read Tear-Free）**：在 32 位 MCU 上无需关中断，主循环与高优先级中断均可并发安全读取 64 位单调毫秒/微秒时钟；配合可选 `is_tick_pending` 回调，在高优先级中断抢占节拍中断的回绕瞬间自动补齐 +1 滴答，保证严格单调递增。
- **自然 2³² 溢出安全**：`tm_get_us()` 拥有完整的 71.58 分钟自然 32 位回绕周期，`tm_get_us64()` / `tm_get_ms64()` 永不回绕。
- **开箱即用时间原语**：提供 32 位回绕安全间隔计算（`tm_elapsed_ms/us`）、非阻塞超时器（`tm_timeout_t`）、微秒性能秒表（`tm_stopwatch_t`）以及高精度无 +1ms 偏置的阻塞延时（`tm_delay_us/ms`）。

---

## 目录结构

```text
Time/
├── inc/
│   └── sys_time.h             # 公开 API 头文件
├── src/
│   └── sys_time.c             # 纯 ISO C99 核心实现
├── tests/
│   └── test_sys_time.c        # 独立 C99 单元测试套件
├── .github/
│   └── workflows/ci.yml       # GitHub Actions 多平台 CI 流水线
├── .clang-format              # Allman 代码风格配置
├── .gitattributes             # 跨平台 LF 换行符配置
├── .gitignore                 # Git 忽略规则
├── CHANGELOG.md               # 版本变更日志
├── CMakeLists.txt             # CMake 构建与 CTest 集成
├── LICENSE                    # MIT 开源协议
└── README.md                  # 项目说明文档
```

---

## 快速上手（以 ARM Cortex-M SysTick 为例）

```c
#include "sys_time.h"

static uint32_t cortex_m_systick_val(void *ctx)
{
    (void)ctx;
    return SysTick->VAL;
}

static bool cortex_m_systick_pending(void *ctx)
{
    (void)ctx;
    /* 只读 SCB->ICSR PENDSTSET，不清除 SysTick->CTRL COUNTFLAG */
    return ((SCB->ICSR & SCB_ICSR_PENDSTSET_Msk) != 0U);
}

void board_time_init(void)
{
    const tm_port_t port =
    {
        .tick_us         = 1000U,
        .read_sub_cnt    = cortex_m_systick_val,
        .is_tick_pending = cortex_m_systick_pending,
        .sub_reload      = SysTick->LOAD,
        .sub_count_down  = true,
        .delay_idle      = NULL,
        .ctx             = NULL
    };
    (void)tm_init(&port);
}

/* 在 1ms SysTick_Handler 中调用 */
void SysTick_Handler(void)
{
    tm_tick_isr();
}
```

---

## 构建与单元测试（CMake + CTest）

```bash
cmake -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
