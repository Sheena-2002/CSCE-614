#ifndef EAF_REPL_H_
#define EAF_REPL_H_

#include <algorithm>
#include <vector>

#include "cache_arrays.h"
#include "log.h"
#include "memory_hierarchy.h"
#include "repl_policies.h"
#include "stats.h"
#include "victim_tag_store.h"

// Simple saturating counter for policy selection (renamed to avoid template clash).
class EAFSatCounter {
    private:
        uint32_t maxVal;
        uint32_t value;

    public:
        EAFSatCounter() : maxVal(1), value(0) {}
        void init(uint32_t bits) {
            maxVal = (bits >= 31) ? 0x7fffffff : ((1u << bits) - 1u);
            value = maxVal / 2;
        }
        void increment() {
            if (value < maxVal) value++;
        }
        void decrement() {
            if (value > 0) value--;
        }
        uint32_t cur() const { return value; }
        uint32_t mid() const { return maxVal / 2; }
};

class EAFReplPolicy : public ReplPolicy {
    private:
        enum PrefState {
            NOT_PREFETCHED,
            PREFETCHED_UNUSED,
            PREFETCHED_USED,
            PREFETCHED_REUSED,
        };

        struct LineInfo {
            Address tag;
            PrefState prefState;
            bool lowPriority;
            bool valid;
            LineInfo() : tag(0), prefState(NOT_PREFETCHED), lowPriority(false), valid(false) {}
        };

        struct SetInfo {
            bool leader;
            bool useEaf;
            SetInfo() : leader(false), useEaf(false) {}
        };

        uint32_t numLines;
        uint32_t assoc;
        uint32_t numSets;
        uint32_t rrpvMax;
        bool demotePrefetches;
        bool demandOnlyFilter;
        bool filterEnabled;
        bool duelingActive;

        std::vector<LineInfo> lines;
        std::vector<uint8_t> rrpv;
        std::vector<uint64_t> missCounter;
        std::vector<SetInfo> sets;
        VictimTagStore filter;
        EAFSatCounter psel;

        uint32_t bipCounter;
        uint32_t bipInterval;
        uint32_t bipMask;
        bool bipMaskValid;

        AggregateStat* statGroup;
        Counter statFilterHits;
        Counter statFilterInserts;
        Counter statThrashDetections;

        static const uint32_t kSetDuelPrime = 443;

    public:
        EAFReplPolicy(uint32_t _numLines, uint32_t _assoc, uint32_t filterBlocks,
                      uint32_t leaderSets, uint32_t pselBits,
                      bool _demotePrefetches, bool _demandOnly,
                      uint32_t rrpvBits,
                      bool filterUseBloom,
                      bool filterNoClear,
                      bool filterDecoupleClear,
                      bool filterSegmented,
                      uint32_t filterAlpha)
            : numLines(_numLines),
              assoc(_assoc),
              rrpvMax((rrpvBits >= 1) ? ((1u << rrpvBits) - 1u) : 3u),
              demotePrefetches(_demotePrefetches),
              demandOnlyFilter(_demandOnly),
              filterEnabled(filterBlocks > 0),
              duelingActive(false),
              statGroup(nullptr) {
            if (assoc == 0 || (numLines % assoc) != 0) {
                panic("EAF replacement requires set-associative caches (numLines=%u assoc=%u)", numLines, assoc);
            }
            if (rrpvMax == 0) rrpvMax = 1;
            numSets = numLines / assoc;
            lines.resize(numLines);
            rrpv.resize(numLines, rrpvMax);
            missCounter.resize(numSets, 0);
            sets.resize(numSets);
            if (filterEnabled) {
                filter.init(filterBlocks, filterUseBloom, false /*ideal*/, filterNoClear,
                            filterDecoupleClear, filterSegmented, filterAlpha ? filterAlpha : 8);
            }
            psel.init(pselBits ? pselBits : 1);
            initLeaders(std::min(leaderSets, numSets / 2));
            bipInterval = 32;
            bipCounter = 0;
            bipMaskValid = ((bipInterval & (bipInterval - 1)) == 0);
            bipMask = bipMaskValid ? (bipInterval - 1) : 0;
        }

        void initStats(AggregateStat* parent) {
            statGroup = new AggregateStat();
            statGroup->init("eaf", "EAF replacement stats");
            statFilterHits.init("filterHits", "Evicted-address filter hits");
            statFilterInserts.init("filterInserts", "Evicted-address filter inserts");
            statThrashDetections.init("thrashDetections", "Times reuse detected via EAF");
            statGroup->append(&statFilterHits);
            statGroup->append(&statFilterInserts);
            statGroup->append(&statThrashDetections);
            parent->append(statGroup);
        }

        void update(uint32_t id, const MemReq* req) {
            if (!req) return;
            LineInfo& info = lines[id];
            uint32_t setId = id / assoc;
            bool allowLowPriority = filterEnabled && useEafForSet(setId);

            if (!info.valid) {
                info.valid = true;
                info.tag = req->lineAddr;
                bool isPrefetch = req->is(MemReq::PREFETCH);
                bool allowReusePred = allowLowPriority;

                if (isPrefetch) {
                    info.prefState = PREFETCHED_UNUSED;
                    info.lowPriority = demotePrefetches && allowLowPriority;
                    rrpv[id] = (info.lowPriority) ? rrpvMax : highPriorityInsertRRPV();
                } else {
                    info.prefState = NOT_PREFETCHED;
                    bool reuseDetected = filterEnabled && allowReusePred && filter.test(info.tag);
                    if (reuseDetected) {
                        statFilterHits.inc();
                        statThrashDetections.inc();
                        info.lowPriority = false;
                        rrpv[id] = 0;
                    } else if (allowLowPriority && filterEnabled) {
                        info.lowPriority = true;
                        rrpv[id] = bimodalInsertRRPV();
                    } else {
                        info.lowPriority = false;
                        rrpv[id] = highPriorityInsertRRPV();
                    }
                }
                if (!allowLowPriority) info.lowPriority = false;
                return;
            }

            if (!allowLowPriority) info.lowPriority = false;

            if (req->is(MemReq::PREFETCH)) {
                return;
            }

            switch (info.prefState) {
                case PREFETCHED_UNUSED: {
                    info.prefState = PREFETCHED_USED;
                    bool consultFilter = allowLowPriority;
                    bool filterHit = consultFilter && filter.test(info.tag);
                    if (consultFilter && filterHit) {
                        statFilterHits.inc();
                        statThrashDetections.inc();
                        info.lowPriority = false;
                        rrpv[id] = 0;
                    } else {
                        info.lowPriority = consultFilter;
                        rrpv[id] = info.lowPriority ? rrpvMax : highPriorityInsertRRPV();
                    }
                    break;
                }
                case PREFETCHED_USED:
                    info.prefState = PREFETCHED_REUSED;
                    info.lowPriority = false;
                    rrpv[id] = 0;
                    break;
                case PREFETCHED_REUSED:
                case NOT_PREFETCHED:
                    info.lowPriority = false;
                    rrpv[id] = 0;
                    break;
            }
        }

        void replaced(uint32_t id) {
            LineInfo& info = lines[id];
            if (!info.valid) {
                return;
            }
            uint32_t setId = id / assoc;
            bool allowFilter = filterEnabled && useEafForSet(setId);
            bool allowInsert = allowFilter && info.prefState != PREFETCHED_UNUSED;
            if (allowInsert && demandOnlyFilter) {
                allowInsert = (info.prefState == NOT_PREFETCHED);
            }
            if (allowInsert) {
                filter.insert(info.tag);
                statFilterInserts.inc();
            }
            if (!info.lowPriority && setId < missCounter.size()) {
                missCounter[setId]++;
            }
            info.valid = false;
            info.lowPriority = false;
            info.prefState = NOT_PREFETCHED;
            info.tag = 0;
            rrpv[id] = rrpvMax;
        }

        template <typename C>
        inline uint32_t rank(const MemReq* req, C cands) {
            typename C::iterator it = cands.begin();
            uint32_t first = *it;
            uint32_t setId = first / assoc;
            if (req && !req->is(MemReq::PREFETCH)) {
                trainDueling(setId);
                if (setId < missCounter.size()) missCounter[setId]++;
            }

            for (typename C::iterator ci = cands.begin(); ci != cands.end(); ci.inc()) {
                uint32_t id = *ci;
                if (cc && !cc->isValid(id)) return id;
                if (!lines[id].valid) return id;
                if (rrpv[id] == rrpvMax) return id;
            }

            while (true) {
                for (typename C::iterator ci = cands.begin(); ci != cands.end(); ci.inc()) {
                    uint32_t id = *ci;
                    if (cc && !cc->isValid(id)) return id;
                    if (!lines[id].valid) return id;
                    if (rrpv[id] == rrpvMax) {
                        return id;
                    }
                }
                for (typename C::iterator ci = cands.begin(); ci != cands.end(); ci.inc()) {
                    uint32_t id = *ci;
                    if (lines[id].valid && rrpv[id] < rrpvMax) {
                        rrpv[id]++;
                    }
                }
            }
        }

        DECL_RANK_BINDING(SetAssocCands);

        uint32_t rankCands(const MemReq* req, ZCands) {
            panic("EAF replacement is only supported for set-associative caches");
            return 0;
        }

    private:
        void initLeaders(uint32_t leaderPairs) {
            if (leaderPairs == 0 || numSets < 2) {
                duelingActive = false;
                return;
            }
            uint32_t assigned = 0;
            uint32_t idx = 0;
            while (assigned < leaderPairs * 2 && assigned < numSets) {
                sets[idx].leader = true;
                sets[idx].useEaf = true;
                assigned++;
                idx = (idx + kSetDuelPrime) % numSets;
                if (assigned >= leaderPairs * 2 || assigned >= numSets) break;
                sets[idx].leader = true;
                sets[idx].useEaf = false;
                assigned++;
                idx = (idx + kSetDuelPrime) % numSets;
            }
            duelingActive = (assigned >= 2);
        }

        bool useEafForSet(uint32_t setId) const {
            if (!filterEnabled) return false;
            if (!duelingActive) return true;
            const SetInfo& meta = sets[setId];
            if (meta.leader) {
                return meta.useEaf;
            }
            return psel.cur() >= psel.mid();
        }

        void trainDueling(uint32_t setId) {
            if (!duelingActive) return;
            const SetInfo& meta = sets[setId];
            if (!meta.leader) return;
            if (meta.useEaf) {
                psel.decrement();
            } else {
                psel.increment();
            }
        }

        inline uint8_t highPriorityInsertRRPV() const {
            return (rrpvMax > 0) ? (rrpvMax - 1) : 0;
        }

        inline uint8_t bimodalInsertRRPV() {
            if (rrpvMax == 0) return 0;
            if (bipInterval == 0) return highPriorityInsertRRPV();
            uint32_t sample = bipCounter++;
            bool promote;
            if (bipMaskValid) {
                promote = ((sample & bipMask) == 0);
            } else {
                promote = (sample % bipInterval) == 0;
            }
            return promote ? highPriorityInsertRRPV() : rrpvMax;
        }
};

#endif  // EAF_REPL_H_

