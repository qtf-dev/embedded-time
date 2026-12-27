/**
 * @file    test_sys_time.c
 * @brief   embedded-time 独立 C99 单元测试套件（Allman 风格）
 */

#include "sys_time.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_tests_run    = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond)                                                          \
    do                                                                             \
    {                                                                              \
        if (!(cond))                                                               \
        {                                                                          \
            fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define ASSERT_EQ(a, b)                                                            \
    do                                                                             \
    {                                                                              \
        if ((a) != (b))                                                            \
        {                                                                          \
            fprintf(stderr, "  [FAIL] %s:%d: %s != %s (%llu != %llu)\n",           \
                    __FILE__, __LINE__, #a, #b,                                    \
                    (unsigned long long)(a), (unsigned long long)(b));             \
            g_tests_failed++;                                                      \
            return;                                                                \
        }                                                                          \
    } while (0)

#define RUN_TEST(fn)                                                               \
    do                                                                             \
    {                                                                              \
        int before = g_tests_failed;                                               \
        g_tests_run++;                                                             \
        fn();                                                                      \
        if (g_tests_failed == before)                                              \
        {                                                                          \
            printf("[PASS] %s\n", #fn);                                            \
        }                                                                          \
    } while (0)

/* ========================================================================= *
 * 模拟硬件计数器（支持向下计数 SysTick 与向上计数 TIM 及挂起中断注入）
 * ========================================================================= */

typedef struct
{
    uint32_t sub_cnt;
    bool     pending;
    bool     auto_step;
    uint32_t sub_step;
    uint32_t reload;
    bool     count_down;
} mock_hw_clk_t;

static uint32_t mock_read_sub(void *ctx)
{
    mock_hw_clk_t *hw = (mock_hw_clk_t *)ctx;
    return hw->sub_cnt;
}

static bool mock_is_pending(void *ctx)
{
    mock_hw_clk_t *hw = (mock_hw_clk_t *)ctx;
    return hw->pending;
}

static void mock_delay_idle(void *ctx)
{
    mock_hw_clk_t *hw = (mock_hw_clk_t *)ctx;
    if (!hw->auto_step)
    {
        return;
    }

    if (hw->count_down)
    {
        if (hw->sub_cnt >= hw->sub_step)
        {
            hw->sub_cnt -= hw->sub_step;
        }
        else
        {
            hw->sub_cnt = hw->reload - (hw->sub_step - hw->sub_cnt - 1U);
            tm_tick_isr();
        }
    }
    else
    {
        hw->sub_cnt += hw->sub_step;
        if (hw->sub_cnt > hw->reload)
        {
            hw->sub_cnt -= (hw->reload + 1U);
            tm_tick_isr();
        }
    }
}

/* ========================================================================= *
 * 测试用例集
 * ========================================================================= */

/** 测试 1：参数校验、向下计数（模拟 Cortex-M SysTick 240MHz/8）与挂起中断回绕修正 */
static void test_down_counter_and_pending_fix(void)
{
    mock_hw_clk_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.reload     = 29999U; /* 30MHz / 1000Hz - 1 = 29999 */
    hw.sub_cnt    = 29999U;
    hw.count_down = true;

    /* 非法参数拦截 */
    ASSERT_EQ(tm_init(NULL), TM_ERR_PARAM);
    tm_port_t bad = {0U, NULL, NULL, 0U, false, NULL, NULL};
    ASSERT_EQ(tm_init(&bad), TM_ERR_PARAM);
    tm_port_t bad2 = {1000U, mock_read_sub, NULL, 0U, true, NULL, &hw};
    ASSERT_EQ(tm_init(&bad2), TM_ERR_PARAM);

    tm_port_t port =
    {
        .tick_us         = 1000U,
        .read_sub_cnt    = mock_read_sub,
        .is_tick_pending = mock_is_pending,
        .sub_reload      = 29999U,
        .sub_count_down  = true,
        .delay_idle      = mock_delay_idle,
        .ctx             = &hw
    };
    ASSERT_EQ(tm_init(&port), TM_OK);
    ASSERT_TRUE(tm_is_init());

    /* 5ms 整点，sub_cnt = 29999 -> elapsed_sub = 0 -> 5000 us */
    for (int i = 0; i < 5; i++)
    {
        tm_tick_isr();
    }
    ASSERT_EQ(tm_get_ms(), 5U);
    ASSERT_EQ(tm_get_us64(), 5000ULL);

    /* 过半周期：sub_cnt = 14999 -> elapsed_sub = 15000 -> 500 us -> 5500 us */
    hw.sub_cnt = 14999U;
    ASSERT_EQ(tm_get_us64(), 5500ULL);

    /* 模拟临界回绕瞬间：SysTick 刚翻转回 29990，中断挂起但尚未进入 ISR（tick 仍为 5） */
    hw.sub_cnt = 29990U; /* elapsed_sub = 9 < 15000 */
    hw.pending = true;
    /* 必须自动补加 +1ms -> 6000 us，绝不倒退回 5000 us！ */
    ASSERT_EQ(tm_get_us64(), 6000ULL);

    /* 随后 SysTick_Handler 执行并清除挂起标志 */
    tm_tick_isr();
    hw.pending = false;
    ASSERT_EQ(tm_get_us64(), 6000ULL);
}

/** 测试 2：向上计数（模拟 TIMx）+ 非阻塞超时器 + 性能秒表 */
static void test_up_counter_timeout_and_stopwatch(void)
{
    mock_hw_clk_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.reload     = 999U; /* 1MHz 计数器，每 1000 步 = 1ms */
    hw.sub_cnt    = 0U;
    hw.count_down = false;

    tm_port_t port =
    {
        .tick_us         = 1000U,
        .read_sub_cnt    = mock_read_sub,
        .is_tick_pending = NULL,
        .sub_reload      = 999U,
        .sub_count_down  = false,
        .delay_idle      = NULL,
        .ctx             = &hw
    };
    ASSERT_EQ(tm_init(&port), TM_OK);

    tm_timeout_t to;
    tm_timeout_start_ms(&to, 10U);
    ASSERT_TRUE(!tm_timeout_is_expired(&to));
    ASSERT_EQ(tm_timeout_remaining(&to), 10U);

    for (int i = 0; i < 6; i++)
    {
        tm_tick_isr();
    }
    ASSERT_TRUE(!tm_timeout_is_expired(&to));
    ASSERT_EQ(tm_timeout_remaining(&to), 4U);

    for (int i = 0; i < 4; i++)
    {
        tm_tick_isr();
    }
    ASSERT_TRUE(tm_timeout_is_expired(&to));
    ASSERT_EQ(tm_timeout_remaining(&to), 0U);

    /* 秒表测试：第 1 次 250us，第 2 次 750us */
    tm_stopwatch_t sw;
    tm_stopwatch_reset(&sw);
    hw.sub_cnt = 100U;
    tm_stopwatch_start(&sw);
    hw.sub_cnt = 350U;
    ASSERT_EQ(tm_stopwatch_stop_us(&sw), 250U);

    tm_stopwatch_start(&sw);
    tm_tick_isr();
    hw.sub_cnt = 100U; /* +1000 - 250 = +750 us */
    ASSERT_EQ(tm_stopwatch_stop_us(&sw), 750U);
    ASSERT_EQ(sw.min_us, 250U);
    ASSERT_EQ(sw.max_us, 750U);
    ASSERT_EQ(sw.sample_cnt, 2U);
}

/** 测试 3：精准微秒/毫秒阻塞延时与无 +1ms 偏置验证 */
static void test_blocking_delay_precision(void)
{
    mock_hw_clk_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.reload     = 999U;
    hw.sub_cnt    = 999U;
    hw.count_down = true;
    hw.auto_step  = true;
    hw.sub_step   = 10U; /* 每轮推进 10us */

    tm_port_t port =
    {
        .tick_us         = 1000U,
        .read_sub_cnt    = mock_read_sub,
        .is_tick_pending = NULL,
        .sub_reload      = 999U,
        .sub_count_down  = true,
        .delay_idle      = mock_delay_idle,
        .ctx             = &hw
    };
    ASSERT_EQ(tm_init(&port), TM_OK);

    uint64_t t0 = tm_get_us64();
    tm_delay_us(250U);
    uint64_t dt_us = tm_get_us64() - t0;
    ASSERT_EQ(dt_us, 250ULL);

    t0 = tm_get_us64();
    tm_delay_ms(3U);
    dt_us = tm_get_us64() - t0;
    ASSERT_EQ(dt_us, 3000ULL);
}

int main(void)
{
    RUN_TEST(test_down_counter_and_pending_fix);
    RUN_TEST(test_up_counter_timeout_and_stopwatch);
    RUN_TEST(test_blocking_delay_precision);

    printf("\n测试汇总：共运行 %d 项，失败 %d 项\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
