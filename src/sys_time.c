/**
 * @file    sys_time.c
 * @brief   高精度、无撕裂、可移植嵌入式时间基准组件核心实现 (ISO C99)
 */

#include "sys_time.h"
#include <string.h>

/* ========================================================================= *
 * 静态时间基准控制块（零动态内存分配）
 * ========================================================================= */

typedef struct
{
    tm_port_t         port;
    volatile uint32_t tick_lo;          /**< 64 位滴答计数低 32 位（仅 tm_tick_isr 写入） */
    volatile uint32_t tick_hi;          /**< 64 位滴答计数高 32 位（仅 tm_tick_isr 写入） */
    uint64_t          sub_period;       /**< 预计算的 sub_reload + 1，避免每次读取重复加 1 */
    bool              initialized;      /**< 初始化标志 */
} tm_state_t;

static tm_state_t s_tm;

/* ========================================================================= *
 * 内部无撕裂双读核心算法
 * ========================================================================= */

/** 无锁双读获取 64 位滴答数，保证 32 位平台上高低字一致无撕裂 */
static uint64_t tm_read_ticks64(void)
{
    uint32_t hi1;
    uint32_t lo;
    uint32_t hi2;

    do
    {
        hi1 = s_tm.tick_hi;
        lo  = s_tm.tick_lo;
        hi2 = s_tm.tick_hi;
    } while (hi1 != hi2);

    return ((uint64_t)hi1 << 32U) | (uint64_t)lo;
}

/** 将亚毫秒原始计数值转换为本周期内已流逝的计数步数 */
static uint32_t tm_calc_elapsed_sub(uint32_t raw_cnt)
{
    if (raw_cnt > s_tm.port.sub_reload)
    {
        raw_cnt = s_tm.port.sub_reload;
    }

    if (s_tm.port.sub_count_down)
    {
        return s_tm.port.sub_reload - raw_cnt;
    }
    return raw_cnt;
}

/* ========================================================================= *
 * 初始化与中断驱动实现
 * ========================================================================= */

tm_err_t tm_init(const tm_port_t *port)
{
    if ((port == NULL) || (port->tick_us == 0U))
    {
        return TM_ERR_PARAM;
    }

    if ((port->read_sub_cnt != NULL) && (port->sub_reload == 0U))
    {
        return TM_ERR_PARAM;
    }

    memset(&s_tm, 0, sizeof(s_tm));
    s_tm.port        = *port;
    s_tm.sub_period  = (uint64_t)port->sub_reload + 1ULL;
    s_tm.initialized = true;

    return TM_OK;
}

void tm_tick_isr(void)
{
    if (!s_tm.initialized)
    {
        return;
    }

    uint32_t next_lo = s_tm.tick_lo + 1U;
    s_tm.tick_lo     = next_lo;
    if (next_lo == 0U)
    {
        s_tm.tick_hi++;
    }
}

bool tm_is_init(void)
{
    return s_tm.initialized;
}

/* ========================================================================= *
 * 高精度单调时钟读取实现
 * ========================================================================= */

uint64_t tm_get_us64(void)
{
    if (!s_tm.initialized)
    {
        return 0ULL;
    }

    if (s_tm.port.read_sub_cnt == NULL)
    {
        return tm_read_ticks64() * (uint64_t)s_tm.port.tick_us;
    }

    uint32_t hi1;
    uint32_t lo1;
    uint32_t sub;
    uint32_t lo2;
    uint32_t hi2;
    bool     pending;

    /* 双读防撕裂：若读取亚毫秒计数器期间恰好发生节拍中断，则自动重试 */
    do
    {
        hi1     = s_tm.tick_hi;
        lo1     = s_tm.tick_lo;
        sub     = s_tm.port.read_sub_cnt(s_tm.port.ctx);
        pending = (s_tm.port.is_tick_pending != NULL)
                      ? s_tm.port.is_tick_pending(s_tm.port.ctx)
                      : false;
        lo2     = s_tm.tick_lo;
        hi2     = s_tm.tick_hi;
    } while ((lo1 != lo2) || (hi1 != hi2));

    uint64_t ticks       = ((uint64_t)hi1 << 32U) | (uint64_t)lo1;
    uint32_t elapsed_sub = tm_calc_elapsed_sub(sub);

    /*
     * 当高优先级中断抢占低优先级节拍中断且硬件计数器已跨越回绕点时，
     * pending 为真且 elapsed_sub 落在周期前半段，补加 1 个滴答消除时间倒退毛刺。
     */
    if (pending && ((uint64_t)elapsed_sub < (s_tm.sub_period >> 1U)))
    {
        ticks++;
    }

    uint64_t sub_us = ((uint64_t)elapsed_sub * (uint64_t)s_tm.port.tick_us) / s_tm.sub_period;
    return (ticks * (uint64_t)s_tm.port.tick_us) + sub_us;
}

uint32_t tm_get_us(void)
{
    return (uint32_t)tm_get_us64();
}

uint64_t tm_get_ms64(void)
{
    if (!s_tm.initialized)
    {
        return 0ULL;
    }

    /* 1ms 标准滴答快路径：免除 64 位除法 */
    if (s_tm.port.tick_us == 1000U)
    {
        return tm_read_ticks64();
    }

    return (tm_read_ticks64() * (uint64_t)s_tm.port.tick_us) / 1000ULL;
}

uint32_t tm_get_ms(void)
{
    if (!s_tm.initialized)
    {
        return 0U;
    }

    /* 1ms 标准滴答超快路径：单次 32 位原子读取 */
    if (s_tm.port.tick_us == 1000U)
    {
        return s_tm.tick_lo;
    }

    return (uint32_t)tm_get_ms64();
}

/* ========================================================================= *
 * 32 位回绕安全运算原语实现
 * ========================================================================= */

uint32_t tm_elapsed_ms(uint32_t start_ms)
{
    return (uint32_t)(tm_get_ms() - start_ms);
}

uint32_t tm_elapsed_us(uint32_t start_us)
{
    return (uint32_t)(tm_get_us() - start_us);
}

int32_t tm_diff_ms(uint32_t a_ms, uint32_t b_ms)
{
    return (int32_t)(a_ms - b_ms);
}

bool tm_is_expired_ms(uint32_t deadline_ms)
{
    return ((int32_t)(tm_get_ms() - deadline_ms) >= 0);
}

bool tm_is_expired_us(uint32_t deadline_us)
{
    return ((int32_t)(tm_get_us() - deadline_us) >= 0);
}

/* ========================================================================= *
 * 非阻塞超时器实现
 * ========================================================================= */

void tm_timeout_start_ms(tm_timeout_t *to, uint32_t duration_ms)
{
    if (to == NULL)
    {
        return;
    }
    to->deadline = tm_get_ms() + duration_ms;
    to->is_us    = false;
    to->active   = true;
}

void tm_timeout_start_us(tm_timeout_t *to, uint32_t duration_us)
{
    if (to == NULL)
    {
        return;
    }
    to->deadline = tm_get_us() + duration_us;
    to->is_us    = true;
    to->active   = true;
}

bool tm_timeout_is_expired(const tm_timeout_t *to)
{
    if ((to == NULL) || (!to->active))
    {
        return true;
    }

    if (to->is_us)
    {
        return tm_is_expired_us(to->deadline);
    }
    return tm_is_expired_ms(to->deadline);
}

uint32_t tm_timeout_remaining(const tm_timeout_t *to)
{
    if ((to == NULL) || (!to->active))
    {
        return 0U;
    }

    uint32_t now  = to->is_us ? tm_get_us() : tm_get_ms();
    int32_t  diff = (int32_t)(to->deadline - now);
    return (diff > 0) ? (uint32_t)diff : 0U;
}

/* ========================================================================= *
 * 高精度微秒性能秒表实现
 * ========================================================================= */

void tm_stopwatch_reset(tm_stopwatch_t *sw)
{
    if (sw == NULL)
    {
        return;
    }
    memset(sw, 0, sizeof(*sw));
}

void tm_stopwatch_start(tm_stopwatch_t *sw)
{
    if (sw == NULL)
    {
        return;
    }
    sw->start_us = tm_get_us();
}

uint32_t tm_stopwatch_stop_us(tm_stopwatch_t *sw)
{
    if (sw == NULL)
    {
        return 0U;
    }

    uint32_t elapsed = (uint32_t)(tm_get_us() - sw->start_us);
    sw->last_us      = elapsed;

    if ((sw->sample_cnt == 0U) || (elapsed < sw->min_us))
    {
        sw->min_us = elapsed;
    }
    if (elapsed > sw->max_us)
    {
        sw->max_us = elapsed;
    }
    sw->sample_cnt++;

    return elapsed;
}

/* ========================================================================= *
 * 精准阻塞延时实现
 * ========================================================================= */

void tm_delay_us(uint32_t us)
{
    if ((!s_tm.initialized) || (us == 0U))
    {
        return;
    }

    uint64_t start = tm_get_us64();
    while ((tm_get_us64() - start) < (uint64_t)us)
    {
        if (s_tm.port.delay_idle != NULL)
        {
            s_tm.port.delay_idle(s_tm.port.ctx);
        }
    }
}

void tm_delay_ms(uint32_t ms)
{
    if ((!s_tm.initialized) || (ms == 0U))
    {
        return;
    }

    if (s_tm.port.read_sub_cnt != NULL)
    {
        uint64_t target_us = (uint64_t)ms * 1000ULL;
        uint64_t start_us  = tm_get_us64();
        while ((tm_get_us64() - start_us) < target_us)
        {
            if (s_tm.port.delay_idle != NULL)
            {
                s_tm.port.delay_idle(s_tm.port.ctx);
            }
        }
    }
    else
    {
        uint64_t start_ms = tm_get_ms64();
        while ((tm_get_ms64() - start_ms) < (uint64_t)ms)
        {
            if (s_tm.port.delay_idle != NULL)
            {
                s_tm.port.delay_idle(s_tm.port.ctx);
            }
        }
    }
}
