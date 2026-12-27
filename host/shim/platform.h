#pragma once
#include <stddef.h>
#include <stdint.h>

void osRandom(uint8_t* dest, size_t len);   // cryptographically secure, aborts on failure
