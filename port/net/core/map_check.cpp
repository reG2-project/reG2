// port/net core: see map_check.hpp. Only refuses an empty file.
#include "map_check.hpp"

std::string net::CheckGmp(const uint8_t*, size_t size)
{
    return size ? "" : "empty";
}

std::string net::CheckSty(const uint8_t*, size_t size)
{
    return size ? "" : "empty";
}

std::string net::CheckScr(const uint8_t*, size_t size)
{
    return size ? "" : "empty";
}
