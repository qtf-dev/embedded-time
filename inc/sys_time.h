/**
 * @file    sys_time.h
 * @brief   高精度、无撕裂、可移植嵌入式时间基准组件 (ISO C99)
 *
 * @details
 * 核心特性：
 * - 零外部依赖、零动态内存分配，纯 ISO C99 实现，适配裸机 MCU / RTOS / 桌面仿真；
 * - 64 位单调时基与双读防撕裂算法（Double-Read Tear-Free）：在 32 位 MCU 上无需关中断
 *   即可从主循环与高优先级中断安全读取单调毫秒（ms / ms64）与微秒（us / us64）；
 * - 亚毫秒硬件计数器注入：兼容向下计数（如 Cortex-M SysTick->VAL）与向上计数（如 TIMx->CNT），
 *   配合可选中断挂起检测回调（is_tick_pending），彻底消除跨滴答回绕瞬间的 1ms 倒退毛刺；
 * - 内置 32 位回绕安全差值/超时判定原语、非阻塞超时器（tm_timeout_t）、微秒性能秒表
 *   （tm_stopwatch_t）及无 +1ms 偏置的精准延时接口（tm_delay_us / tm_delay_ms）。
 */

#ifndef SYS_TIME_H
#define SYS_TIME_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ========================================================================= *
 * 组件语义化版本号
 * ========================================================================= */

#define TM_VERSION_MAJOR            1U
#define TM_VERSION_MINOR            0U
#define TM_VERSION_PATCH            0U
#define TM_VERSION_CODE             ((TM_VERSION_MAJOR * 10000U) + (TM_VERSION_MINOR * 100U) + TM_VERSION_PATCH)

/* ========================================================================= *
 * 类型与硬件端口抽象定义
 * ========================================================================= */

/**
 * @brief 时间库通用返回状态码
 */
typedef enum
{
    TM_OK = 0,              /**< 操作成功 */
    TM_ERR_PARAM            /**< 参数非法（空指针、tick_us 为 0 或计数器周期非法） */
} tm_err_t;

/**
 * @brief 读取硬件亚毫秒计数器当前值回调（例如返回 SysTick->VAL 或 TIMx->CNT）
 */
typedef uint32_t (*tm_read_sub_cnt_fn)(void *ctx);

/**
 * @brief 查询硬件节拍中断是否已挂起回调（可选；例如 Cortex-M 查询 SCB->ICSR PENDSTSET）
 * @note  用于高优先级中断抢占低优先级 SysTick 中断且恰好跨越重装载边界时修正 +1 滴答，
 *        严禁使用读后会清除硬件标志位的寄存器（如 SysTick->CTRL COUNTFLAG）。
 */
typedef bool (*tm_is_tick_pending_fn)(void *ctx);

/**
 * @brief 阻塞延时期间的可选让出/喂狗回调（可为 NULL）
 */
typedef void (*tm_delay_idle_fn)(void *ctx);

/**
 * @brief 硬件时间端口配置结构体（依赖注入，完全解耦芯片外设）
 */
typedef struct
{
    uint32_t              tick_us;          /**< 每次调用 tm_tick_isr() 代表的微秒间隔（典型 1000U = 1ms） */
    tm_read_sub_cnt_fn    read_sub_cnt;     /**< 可选：亚毫秒硬件计数器读取回调（NULL 表示仅使用滴答精度） */
    tm_is_tick_pending_fn is_tick_pending;  /**< 可选：节拍中断挂起检测回调（配合 read_sub_cnt 防倒退） */
    uint32_t              sub_reload;       /**< 亚毫秒计数器重装载值（周期总计数值为 sub_reload + 1） */
    bool                  sub_count_down;   /**< true 表示向下计数（如 SysTick）；false 表示向上计数（如 TIM） */
    tm_delay_idle_fn      delay_idle;       /**< 可选：tm_delay_ms/us 等待期间的空闲/喂狗回调 */
    void                 *ctx;              /**< 透传给上述硬件回调的用户上下文指针 */
} tm_port_t;

/**
 * @brief 轻量级非阻塞超时器对象
 */
typedef struct
{
    uint32_t deadline;      /**< 到期目标时刻（32 位回绕安全） */
    bool     is_us;         /**< true 为微秒级超时器；false 为毫秒级超时器 */
    bool     active;        /**< 是否已启动 */
} tm_timeout_t;

/**
 * @brief 高精度微秒级性能测量秒表（记录最近/最小/最大耗时与采样次数）
 */
typedef struct
{
    uint32_t start_us;      /**< 本次测量起点 */
    uint32_t last_us;       /**< 最近一次耗时（微秒） */
    uint32_t min_us;        /**< 历史最小耗时（微秒） */
    uint32_t max_us;        /**< 历史最大耗时（微秒，WCET） */
    uint32_t sample_cnt;    /**< 累计测量次数 */
} tm_stopwatch_t;

/* ========================================================================= *
 * 初始化与中断驱动接口
 * ========================================================================= */

/**
 * @brief 初始化时间基准核心并绑定硬件端口配置
 * @param port  硬件端口配置结构体（port 不可为 NULL，port->tick_us 必须 >= 1）
 * @return TM_OK 成功；参数非法返回 TM_ERR_PARAM
 */
tm_err_t tm_init(const tm_port_t *port);

/**
 * @brief 硬件周期节拍中断入口（置于 SysTick_Handler 或硬件定时中断中调用）
 * @note  每次调用将单调滴答数加 1，代表流逝 port->tick_us 微秒。
 */
void tm_tick_isr(void);

/**
 * @brief 查询时间库是否已完成初始化
 */
bool tm_is_init(void);

/* ========================================================================= *
 * 高精度无撕裂单调时钟读取接口（主循环与中断均安全可重入）
 * ========================================================================= */

/** @brief 获取 32 位单调毫秒时间戳（49.7 天回绕，配合无符号减法安全计算间隔） */
uint32_t tm_get_ms(void);

/** @brief 获取 64 位单调毫秒时间戳（无撕裂双读保护，永不回绕） */
uint64_t tm_get_ms64(void);

/** @brief 获取 32 位单调微秒时间戳（71.58 分钟自然 2^32 回绕，无 DWT 17.89s 跳变漏洞） */
uint32_t tm_get_us(void);

/** @brief 获取 64 位单调微秒时间戳（双读防撕裂 + 挂起中断修正，严格单调递增） */
uint64_t tm_get_us64(void);

/* ========================================================================= *
 * 32 位回绕安全时间运算原语
 * ========================================================================= */

/** @brief 计算从 start_ms 到当前经过的毫秒数（天然免疫 32 位溢出） */
uint32_t tm_elapsed_ms(uint32_t start_ms);

/** @brief 计算从 start_us 到当前经过的微秒数（天然免疫 32 位溢出） */
uint32_t tm_elapsed_us(uint32_t start_us);

/** @brief 计算两个 32 位时间戳的有符号差值 (a - b)，适用于最大 24.85 天内的先后比较 */
int32_t tm_diff_ms(uint32_t a_ms, uint32_t b_ms);

/** @brief 判断当前时刻是否已到达或超过目标毫秒截止点 deadline_ms */
bool tm_is_expired_ms(uint32_t deadline_ms);

/** @brief 判断当前时刻是否已到达或超过目标微秒截止点 deadline_us */
bool tm_is_expired_us(uint32_t deadline_us);

/* ========================================================================= *
 * 非阻塞超时器接口
 * ========================================================================= */

/** @brief 启动毫秒级非阻塞超时器 */
void tm_timeout_start_ms(tm_timeout_t *to, uint32_t duration_ms);

/** @brief 启动微秒级非阻塞超时器 */
void tm_timeout_start_us(tm_timeout_t *to, uint32_t duration_us);

/** @brief 查询超时器是否已到期 */
bool tm_timeout_is_expired(const tm_timeout_t *to);

/** @brief 查询超时器距离到期还剩余的毫秒/微秒数（已到期返回 0） */
uint32_t tm_timeout_remaining(const tm_timeout_t *to);

/* ========================================================================= *
 * 高精度微秒性能秒表接口
 * ========================================================================= */

/** @brief 清零秒表统计数据 */
void tm_stopwatch_reset(tm_stopwatch_t *sw);

/** @brief 启动一次微秒性能测量 */
void tm_stopwatch_start(tm_stopwatch_t *sw);

/** @brief 结束本次测量并更新 last/min/max/sample_cnt，返回本次耗时（微秒） */
uint32_t tm_stopwatch_stop_us(tm_stopwatch_t *sw);

/* ========================================================================= *
 * 精准阻塞延时接口（回绕安全，支持可选空闲回调）
 * ========================================================================= */

/** @brief 精准微秒阻塞延时（基于 64 位单调微秒时基，支持任意时长不溢出） */
void tm_delay_us(uint32_t us);

/** @brief 精准毫秒阻塞延时（配置亚毫秒计数器时误差 < 10us，消除传统 +1ms 偏置） */
void tm_delay_ms(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* SYS_TIME_H */
