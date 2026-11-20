#include "common.h"
#include "NetAuth.h"

#include <vector>

namespace {

const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

struct Sha256
{
    uint32_t h[8];
    uint8_t block[64];
    size_t block_used;
    uint64_t total;

    Sha256() : block_used(0), total(0)
    {
        static const uint32_t init[8] = {
            0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        memcpy(h, init, sizeof(h));
    }

    void compress(const uint8_t* p)
    {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
        {
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) | ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
        }
        for (int i = 16; i < 64; i++)
        {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++)
        {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const void* data, size_t size)
    {
        const uint8_t* p = (const uint8_t*)data;
        total += size;
        while (size > 0)
        {
            const size_t n = (64 - block_used) < size ? (64 - block_used) : size;
            memcpy(block + block_used, p, n);
            block_used += n;
            p += n;
            size -= n;
            if (block_used == 64)
            {
                compress(block);
                block_used = 0;
            }
        }
    }

    void finish(uint8_t digest[32])
    {
        const uint64_t bits = total * 8;
        const uint8_t pad = 0x80;
        update(&pad, 1);
        const uint8_t zero = 0;
        while (block_used != 56)
        {
            update(&zero, 1);
        }
        uint8_t length[8];
        for (int i = 0; i < 8; i++)
        {
            length[i] = (uint8_t)(bits >> (56 - i * 8));
        }
        update(length, 8);
        for (int i = 0; i < 8; i++)
        {
            digest[i * 4] = (uint8_t)(h[i] >> 24);
            digest[i * 4 + 1] = (uint8_t)(h[i] >> 16);
            digest[i * 4 + 2] = (uint8_t)(h[i] >> 8);
            digest[i * 4 + 3] = (uint8_t)h[i];
        }
    }
};

} // namespace

void sha256(const void* data, size_t size, uint8_t digest[NET_DIGEST_SIZE])
{
    Sha256 s;
    s.update(data, size);
    s.finish(digest);
}

void hmac_sha256(const void* key, size_t key_size, const void* data, size_t size, uint8_t mac[NET_DIGEST_SIZE])
{
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (key_size > 64)
    {
        sha256(key, key_size, k);
    }
    else if (key_size > 0)
    {
        memcpy(k, key, key_size);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++)
    {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    uint8_t inner[32];
    Sha256 si;
    si.update(ipad, 64);
    si.update(data, size);
    si.finish(inner);
    Sha256 so;
    so.update(opad, 64);
    so.update(inner, 32);
    so.finish(mac);
}

bool equal_constant_time(const uint8_t* a, const uint8_t* b, size_t size)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < size; i++)
    {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

std::string to_hex(const uint8_t* data, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(size * 2);
    for (size_t i = 0; i < size; i++)
    {
        s += digits[data[i] >> 4];
        s += digits[data[i] & 15];
    }
    return s;
}
