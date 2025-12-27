#ifndef ZSIM_VICTIM_TAG_STORE_H_
#define ZSIM_VICTIM_TAG_STORE_H_

#include <list>
#include <set>
#include <vector>

#include "bloom_filter.h"
#include "memory_hierarchy.h"

// Port of memsim's victim tag store to support EAF-like behavior.
class VictimTagStore {
    private:
        uint32_t numBlocks;
        bool useBloomFilter;
        bool ideal;
        bool noClear;
        bool decoupleClear;
        bool segmented;
        uint32_t alpha;

        std::set<Address> index;
        std::set<Address> removeSet;
        BloomFilter bloom;
        uint32_t numCurrentBlocks;
        uint32_t numHits;
        std::list<Address> fifo;

        std::set<Address> segmentIndex[2];
        int currentSegment;

    public:
        VictimTagStore()
            : numBlocks(0),
              useBloomFilter(false),
              ideal(false),
              noClear(false),
              decoupleClear(false),
              segmented(false),
              alpha(8),
              numCurrentBlocks(0),
              numHits(0),
              currentSegment(0) {}

        void init(uint32_t blocks,
                  bool useBloom,
                  bool idealMode,
                  bool noClearMode,
                  bool decoupleMode,
                  bool segmentedMode,
                  uint32_t alphaVal) {
            numBlocks = blocks;
            useBloomFilter = useBloom;
            ideal = idealMode;
            noClear = noClearMode;
            decoupleClear = decoupleMode;
            segmented = segmentedMode;
            alpha = alphaVal ? alphaVal : 8;
            index.clear();
            removeSet.clear();
            fifo.clear();
            segmentIndex[0].clear();
            segmentIndex[1].clear();
            currentSegment = 0;
            numCurrentBlocks = 0;
            numHits = 0;
            if (useBloomFilter) {
                bloom.init(numBlocks ? numBlocks : 1, alpha);
            }
        }

        void insert(Address tag) {
            if (!numBlocks) return;
            if (segmented) {
                if (numCurrentBlocks == (numBlocks / 2)) {
                    currentSegment = 1 - currentSegment;
                    segmentIndex[currentSegment].clear();
                    numCurrentBlocks = 0;
                }
                segmentIndex[currentSegment].insert(tag);
                numCurrentBlocks++;
                return;
            }

            if (index.find(tag) != index.end()) return;

            if (!decoupleClear && numCurrentBlocks == numBlocks) {
                if (noClear) {
                    Address last = fifo.front();
                    while (removeSet.find(last) != removeSet.end()) {
                        removeSet.erase(last);
                        fifo.pop_front();
                        last = fifo.front();
                    }
                    fifo.pop_front();
                    index.erase(last);
                    numCurrentBlocks--;
                } else {
                    clearAll();
                }
            } else if (numCurrentBlocks == 2 * numBlocks) {
                clearAll();
            }

            if (useBloomFilter) bloom.insert(tag);
            index.insert(tag);
            fifo.push_back(tag);
            numCurrentBlocks++;
        }

        bool test(Address tag) {
            if (!numBlocks) return false;
            if (segmented) {
                if (segmentIndex[0].find(tag) != segmentIndex[0].end() ||
                    segmentIndex[1].find(tag) != segmentIndex[1].end()) {
                    return true;
                }
                return false;
            }

            bool result = false;
            if (index.find(tag) != index.end()) {
                if (ideal) {
                    index.erase(tag);
                    removeSet.insert(tag);
                    numCurrentBlocks--;
                }
                result = useBloomFilter ? bloom.test(tag, true) : true;
                numHits++;
                if (decoupleClear && (100 * numHits == 75 * numBlocks)) {
                    clearAll();
                    numHits = 0;
                }
                return result;
            }

            if (useBloomFilter) {
                return bloom.test(tag, false);
            }
            return false;
        }

    private:
        void clearAll() {
            if (useBloomFilter) bloom.clear();
            fifo.clear();
            index.clear();
            removeSet.clear();
            numCurrentBlocks = 0;
        }
};

#endif  // ZSIM_VICTIM_TAG_STORE_H_

