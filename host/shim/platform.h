#pragma once
#include <stddef.h>
#include <stdint.h>

void osRandom(uint8_t* dest, size_t len);   // cryptographically secure, aborts on failure

/** Stops the PC from going to sleep on its own while on. The display may still turn off. False if not possible. */
bool keepAwake(bool on);
