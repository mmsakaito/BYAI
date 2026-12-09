#pragma once

#include <stdint.h>

/**
 * @brief Return the percentage of elapsed time core 0 spent idle.
 * Called by LVGL once per performance update to sample both CPU cores.
 * @return Idle percentage in the range 0 through 100.
 */
uint32_t byai_cpu_core0_idle_percent(void);

/**
 * @brief Return core 1 idle percentage from the most recent shared sample.
 * @return Idle percentage in the range 0 through 100.
 */
uint32_t byai_cpu_core1_idle_percent(void);

#define LV_SYSMON_GET_IDLE byai_cpu_core0_idle_percent
#define LV_SYSMON_GET_PROC_IDLE byai_cpu_core1_idle_percent
