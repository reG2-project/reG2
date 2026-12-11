// port/net core (port/docs/netcode.md, "Map downloads"): the check a downloaded map file passes before the game loads
// it. The 1999 loaders (Map_0x370::LoadMap, gtx_0x106C::LoadSty, ScriptManager::Load) and what reads their tables
// trust every size, count, offset and index in these files; these functions refuse the values that would take them
// outside a buffer or table. Each file is checked alone: what one file indexes in another is bounded in the game.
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
