#pragma once
#include <stdint.h>
#include <stdbool.h>

// limits for `cpu`, CPU= in the config.sys and [CTRL]+[TAB]+[+]/[-]
#define CPU_MIN_MHZ 124
#define CPU_MAX_MHZ 449

void set_overclocking(uint32_t khz);
uint32_t get_overclocking_khz();
void overclocking();
void overclocking_ex(uint32_t vco, uint32_t postdiv1, uint32_t postdiv2);
/// vco - in Hz. false - PLL is not able to work this way, nothing is changed
bool overclocking_pll(uint32_t vco, uint32_t postdiv1, uint32_t postdiv2);
// internal
/// the same as overclocking(), but without any output
bool overclocking_apply(void);
/// the next (1) or the previous (-1) frequency, without any output
void overclocking_step(int dir);
