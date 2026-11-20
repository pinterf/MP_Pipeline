#pragma once

// Authentication of the network transport's connections (see NetProtocol.h): a challenge /
// response with HMAC-SHA256, so the shared token (and the per-session token) never crosses the
// network. SHA-256 is implemented here (FIPS 180-4): no external library.

#include <stddef.h>
#include <stdint.h>
#include <string>

static const size_t NET_DIGEST_SIZE = 32;
static const size_t NET_NONCE_SIZE = 32;

void sha256(const void* data, size_t size, uint8_t digest[NET_DIGEST_SIZE]);
void hmac_sha256(const void* key, size_t key_size, const void* data, size_t size, uint8_t mac[NET_DIGEST_SIZE]);

// the same in time for equal sizes, whatever the content (no early exit)
bool equal_constant_time(const uint8_t* a, const uint8_t* b, size_t size);

// lowercase hex text of the bytes
std::string to_hex(const uint8_t* data, size_t size);
