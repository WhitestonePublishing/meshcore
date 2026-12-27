#pragma once
// Minimal Arduino environment for building the MeshCore core on a PC.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Stream.h"

unsigned long millis();
void delay(unsigned long ms);

#ifndef _WIN32
inline char* ltoa(long v, char* dest, int radix) {
  (void) radix;   // only base 10 is used by the core
  sprintf(dest, "%ld", v);
  return dest;
}
#endif
