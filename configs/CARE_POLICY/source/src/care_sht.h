#ifndef CARE_SHT_H_
#define CARE_SHT_H_
#include <cstdint>
#define CARE_SHT_SIZE (16 * 1024)
struct CareShtEntry { uint8_t rc, pd, spare; CareShtEntry(): rc(0), pd(0), spare(0) {} };
static CareShtEntry CARE_SHT[CARE_SHT_SIZE];
inline uint32_t care_sht_index(uint16_t signature) { return (uint32_t)signature & (CARE_SHT_SIZE - 1); }
#endif
