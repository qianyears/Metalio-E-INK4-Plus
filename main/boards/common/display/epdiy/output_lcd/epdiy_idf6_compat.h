/**
 * @brief EPDiy 在 ESP-IDF 6.x 上的最小 RMT legacy 兼容
 * @note 补齐已移除的 rmt_item32_t / rmt_mem_t 等类型，便于沿用现有 LL 路径。
 */
#pragma once

#include <stdint.h>
#include <esp_idf_version.h>
#include <soc/soc_caps.h>

/**
 * @brief LCD LL 时钟接口首参适配
 * @note IDF 6.1.1 起 lcd_ll_select_clk_src / lcd_ll_set_group_clock_coeff 的首参从
 *       lcd_soc_handle_t（设备指针）改为 group id；两者都只有 0 号 LCD 组，
 *       与 lcd_hal_init(&hal, 0) 及 lcd_ll_enable_bus_clock(0, ...) 保持一致。
 */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 1)
#define EPD_LCD_LL_CLK_GROUP(hal) 0
#else
#define EPD_LCD_LL_CLK_GROUP(hal) ((hal).dev)
#endif

#if !__has_include(<driver/rmt_types_legacy.h>)
/** RMT 符号项（legacy 布局，与硬件内存字一致） */
typedef union {
    struct {
        uint32_t duration0 : 15;  // 第一段时长
        uint32_t level0 : 1;      // 第一段电平
        uint32_t duration1 : 15;  // 第二段时长
        uint32_t level1 : 1;      // 第二段电平
    };
    uint32_t val;  // 整字访问
} rmt_item32_t;

#ifndef RMT_CHANNEL_1
#define RMT_CHANNEL_1 1
#endif

#ifndef RMT_IDLE_LEVEL_LOW
#define RMT_IDLE_LEVEL_LOW 0
#endif

#ifndef SOC_RMT_CHANNELS_PER_GROUP
#define SOC_RMT_CHANNELS_PER_GROUP 8
#endif

/** RMT 通道内存镜像（对应外设 RMTMEM 链接符号） */
typedef struct {
    struct {
        volatile rmt_item32_t data32[SOC_RMT_MEM_WORDS_PER_CHANNEL];
    } chan[SOC_RMT_CHANNELS_PER_GROUP];
} rmt_mem_t;
#endif
