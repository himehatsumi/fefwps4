#pragma once
#include <stdint.h>
bool pad_init();                         // user service + pad
uint32_t pad_buttons();                  // current button mask (0 if no pad)
int pad_handle();                        // the open pad (-1 if none); the game's input source reads it too
void pad_describe(uint32_t b, char* out, int n);
