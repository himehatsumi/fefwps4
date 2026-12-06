#pragma once
#include <stdint.h>
bool pad_init();                         // user service + pad
uint32_t pad_buttons();                  // current button mask (0 if no pad)
void pad_describe(uint32_t b, char* out, int n);
