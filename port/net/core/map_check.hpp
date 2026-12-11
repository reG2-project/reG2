// port/net core (port/docs/netcode.md, "Map downloads"): a downloaded map file checked before the game loads it
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace net
{
// "" if the game's loaders read these bytes (a whole file) without leaving their buffers or tables; else what is wrong
std::string CheckGmp(const uint8_t* data, size_t size);
std::string CheckSty(const uint8_t* data, size_t size);
std::string CheckScr(const uint8_t* data, size_t size);
} // namespace net
