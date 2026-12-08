/*
 * FF1-style radix-2 Feistel over Speck128/128 (SMARM+FPE).
 * Aligned with FreeRTOS commit
 * 1a997eac555f035bd1e3bb3443b7db6d64f44c9a.
 */
#include "ff1_speck.h"
#include <string.h>

void FF1_SetKey_Speck(FF1_Key_Speck *k, const uint8_t raw_key[16])
{
    Speck_Init(&k->cipher, cfg_128_128, MODE_ECB, (void *)raw_key, NULL, NULL);
}

static void Speck128_Encrypt_Block(const uint8_t in[16], uint8_t out[16],
                                   const FF1_Key_Speck *k)
{
    uint8_t buf[16];
    memcpy(buf, in, sizeof(buf));
    Speck_Encrypt_128(k->cipher.round_limit, k->cipher.key_schedule, buf, buf);
    memcpy(out, buf, sizeof(buf));
}

static void FF1_PRF_Speck(const FF1_Key_Speck *key, const uint8_t *M,
                          size_t Mlen, uint8_t Y[16])
{
    uint8_t X[16] = {0};
    size_t blocks = (Mlen + 15U) / 16U;

    for (size_t j = 0; j < blocks; ++j) {
        uint8_t tmp[16] = {0};
        const uint8_t *Mj = M + 16U * j;
        size_t remain = Mlen - 16U * j;
        size_t len = remain < 16U ? remain : 16U;
        for (size_t i = 0; i < len; ++i) {
            tmp[i] = X[i] ^ Mj[i];
        }
        Speck128_Encrypt_Block(tmp, X, key);
    }
    memcpy(Y, X, 16);
}

static uint32_t ceillog2_Speck(uint32_t x)
{
    uint32_t n = 0U;
    uint32_t v = x - 1U;
    while (v > 0U) {
        v >>= 1;
        ++n;
    }
    return n;
}

/* Integer A/B Feistel implementation from the frozen FreeRTOS reference. */
static uint32_t FF1EncryptBits_Speck(const FF1_Key_Speck *K, uint32_t x,
                                     uint32_t n, const uint8_t *T, size_t t)
{
    const uint32_t u = n / 2U;
    const uint32_t v = n - u;
    uint32_t A = (v < 32U) ? (x >> v) : 0U;
    uint32_t B = (v < 32U) ? (x & ((1U << v) - 1U)) : x;

    uint8_t P[16] = {0};
    P[0] = 0x01;
    P[3] = 0x02;
    P[4] = 0x0A;
    P[5] = (uint8_t)(n >> 24);
    P[6] = (uint8_t)(n >> 16);
    P[7] = (uint8_t)(n >> 8);
    P[8] = (uint8_t)n;
    P[11] = (uint8_t)t;

    uint32_t d = 4U * ((v + 15U) / 16U);
    if (d < 4U) {
        d = 4U;
    }
    size_t b = ((t + 15U) / 16U) * 16U;
    if (b == 0U) {
        b = 16U;
    }

    uint8_t Q[64];
    uint8_t PQ[16 + 64];
    for (int i = 0; i < 10; ++i) {
        const uint32_t m = ((i % 2) == 0) ? u : v;
        const uint32_t numB = B;

        memset(Q, 0, sizeof(Q));
        if (t > 0U) {
            memcpy(Q, T, t);
        }
        Q[b - 1U] = (uint8_t)i;
        uint32_t tmp = numB;
        for (uint32_t k = 0; k < d; ++k) {
            Q[b + d - 1U - k] = (uint8_t)(tmp & 0xFFU);
            tmp >>= 8;
        }

        size_t Qlen = b + d;
        size_t PQlen = 16U + Qlen;
        memcpy(PQ, P, 16);
        memcpy(PQ + 16, Q, Qlen);

        uint8_t Y[16];
        FF1_PRF_Speck(K, PQ, PQlen, Y);
        uint32_t y = 0U;
        for (uint32_t k = 0; k < d; ++k) {
            y = (y << 8) | Y[k];
        }

        uint32_t mod = (m >= 32U) ? 0xFFFFFFFFU : ((1U << m) - 1U);
        uint32_t c = (A + y) & mod;
        A = B;
        B = c;
    }

    if (v >= 32U) {
        return B;
    }
    return (A << v) | B;
}

uint32_t FF1Permute_Speck(uint32_t index, uint32_t maxblocks,
                          const FF1_Key_Speck *key, uint32_t tweak)
{
    if (index >= maxblocks) {
        return index;
    }
    uint32_t n = ceillog2_Speck(maxblocks);
    if (n == 0U) {
        return index;
    }
    if (n > 32U) {
        n = 32U;
    }

    uint8_t T[4] = {
        (uint8_t)(tweak >> 24), (uint8_t)(tweak >> 16),
        (uint8_t)(tweak >> 8), (uint8_t)tweak
    };
    uint32_t out = FF1EncryptBits_Speck(key, index, n, T, sizeof(T));
    /* Same-tweak cycle walk, matching the frozen reference. */
    while (out >= maxblocks) {
        out = FF1EncryptBits_Speck(key, out, n, T, sizeof(T));
    }
    return out;
}
