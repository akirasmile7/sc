#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void keysched00(uint64_t key, uint32_t kext[4], uint8_t protocol);
extern uint64_t rkeysched00(const uint32_t kext[2], uint8_t protocol);
extern void scablock00(uint8_t *out, const uint32_t *key, int nkey, uint32_t L, uint32_t R);
extern int round00parity(uint32_t x, uint32_t k);
extern uint32_t round00(uint32_t x, uint32_t k, int flavor);

#ifdef __cplusplus
}
#endif
