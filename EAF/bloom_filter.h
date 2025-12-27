#ifndef ZSIM_BLOOM_FILTER_H_
#define ZSIM_BLOOM_FILTER_H_

#include <bitset>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <vector>

// Simple Bloom filter implementation (ported from memsim).
class BloomFilter {
    private:
        static const uint32_t kMaxBits = 1u << 22; // allow larger dynamic range than original 262k
        static const uint32_t kDefaultRandSeed = 29346;

        uint32_t expectedMaxCount;
        uint32_t alpha;
        uint32_t numHashFunctions;
        uint32_t logSize;
        uint32_t maxBitPosition;

        std::bitset<kMaxBits> filter;
        std::vector<uint64_t> hashOdds;
        std::vector<uint64_t> indices;

        uint64_t falsePositives;
        uint64_t tests;

    public:
        BloomFilter() : expectedMaxCount(0), alpha(0), numHashFunctions(0),
                        logSize(0), maxBitPosition(34),
                        falsePositives(0), tests(0) {}

        void init(uint32_t expectedCount, uint32_t alphaVal, uint32_t numHashes = 0) {
            expectedMaxCount = expectedCount;
            alpha = alphaVal ? alphaVal : 1;
            if (numHashes) {
                numHashFunctions = numHashes;
            } else {
                numHashFunctions = std::ceil(std::log(2.0) * alpha);
            }
            uint64_t targetSpace = static_cast<uint64_t>(expectedMaxCount) * static_cast<uint64_t>(alpha);
            if (targetSpace == 0) targetSpace = 1;
            double desiredLog = std::log2(static_cast<double>(targetSpace));
            uint32_t maxLog = static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(kMaxBits))));
            logSize = static_cast<uint32_t>(std::ceil(desiredLog));
            if (logSize > maxLog) logSize = maxLog;
            filter.reset();
            hashOdds.assign(numHashFunctions, 0);
            indices.assign(numHashFunctions, 0);
            falsePositives = 0;
            tests = 0;
            computeHashFunctions();
        }

        void insert(uint64_t element) {
            if (!numHashFunctions) return;
            computeIndices(element);
            for (uint32_t i = 0; i < numHashFunctions; ++i) {
                filter.set(indices[i]);
            }
        }

        bool test(uint64_t element, bool exists = false) {
            if (!numHashFunctions) return false;
            ++tests;
            computeIndices(element);
            for (uint32_t i = 0; i < numHashFunctions; ++i) {
                if (!filter.test(indices[i])) {
                    return false;
                }
            }
            if (!exists) {
                ++falsePositives;
            }
            return true;
        }

        void clear() {
            filter.reset();
            falsePositives = 0;
            tests = 0;
        }

        double falsePositiveRate() const {
            return (tests == 0) ? 0.0 : (static_cast<double>(falsePositives) * 100.0 / static_cast<double>(tests));
        }

    private:
        void computeHashFunctions() {
            srand(kDefaultRandSeed);
            for (uint32_t i = 0; i < numHashFunctions; ++i) {
                uint32_t random = rand();
                uint64_t odd = 2ull * random + 1ull;
                hashOdds[i] = odd;
            }
            srand(time(nullptr));
        }

        void computeIndices(uint64_t element) {
            uint64_t mask = (1llu << maxBitPosition) - 1llu;
            uint32_t shift = (maxBitPosition > logSize) ? (maxBitPosition - logSize) : 0;
            for (uint32_t i = 0; i < numHashFunctions; ++i) {
                indices[i] = element * hashOdds[i];
                indices[i] &= mask;
                indices[i] >>= shift;
            }
        }
};

#endif  // ZSIM_BLOOM_FILTER_H_

