// port/net: HMAC-SHA256 (RFC 2104, FIPS 180-4), for the coordinator's messages to a server (session/listing.cpp),
// which carry one keyed by the listing's token.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace net
{
void Sha256(const uint8_t* data, size_t size, uint8_t out[32]);
void HmacSha256(const uint8_t* key, size_t keySize, const uint8_t* data, size_t size, uint8_t out[32]);
} // namespace net
