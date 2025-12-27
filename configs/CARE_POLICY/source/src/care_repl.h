#ifndef CARE_REPL_H_
#define CARE_REPL_H_

#include "repl_policies.h"
#include "cache_arrays.h"
#include "care_sht.h"    // <-- make sure src/care_sht.h exists
//#include "g_std/g_types.h" // for gm_calloc/gm_free if needed
#include <algorithm>
#include <cstdint>

/*
 * CARE Replacement Policy (HPCA 2023)
 *
 * Implementation notes for this repo:
 *  - ZSim replacement policy callbacks provide a line id (uint32_t id).
 *    We must therefore keep per-line metadata inside this policy using
 *    an array indexed by line-id. This avoids depending on non-portable
 *    CacheLine or MemReq members.
 *
 *  - SHT (CARE_SHT) is declared in care_sht.h (16K entries).
 *
 *  - We provide simple insertion/promotion/eviction behavior consistent
 *    with the CARE paper (skeleton). You can refine thresholds and exact
 *    mappings later.
 */

struct CareMeta {
    uint16_t signature; // 14-bit signature stored in 16-bit
    uint8_t R;          // re-reference bit (0/1)
    uint8_t prefetch;   // prefetched line indicator (0/1)
    uint8_t pmcs;       // 2-bit quantized PMC state (0..3)
    uint8_t epv;        // 2-bit eviction priority value (0..3)
    CareMeta() : signature(0), R(0), prefetch(0), pmcs(0), epv(3) {}
};

class CareReplPolicy : public ReplPolicy {
private:
    uint32_t numLines;
    CareMeta* metas; // per-line metadata allocated at construction

public:
    explicit CareReplPolicy(uint32_t _numLines) : numLines(_numLines) {
        // allocate per-line metadata; use gm_calloc if available in repo (consistent with others)
        metas = gm_calloc<CareMeta>(numLines);
        // initialize defaults (epv = 3 by default, other fields 0)
        for (uint32_t i = 0; i < numLines; ++i) {
            metas[i].signature = 0;
            metas[i].R = 0;
            metas[i].prefetch = 0;
            metas[i].pmcs = 0;
            metas[i].epv = 3; // default high eviction prio until we learn
        }
    }

    ~CareReplPolicy() override {
        if (metas) gm_free(metas);
    }

    // Called on a hit/update. 'id' is the line id for the cache line.
    void update(uint32_t id, const MemReq* req) override {
        if (id >= numLines) return;
        CareMeta& m = metas[id];

        // If this line isn't valid in the cache (cc->isValid), we might still be called,
        // but it's safer to require the line to be valid; use cc->isValid if needed.
        // Update R-bit & SHT on first re-reference
        uint16_t sig = m.signature;
        auto &e = CARE_SHT[care_sht_index(sig)];

        if (m.R == 0) {
            m.R = 1;
            if (e.rc < 7) e.rc++;
        }

        // Hit promotion: if predictor says high-reuse => protect (EPV = 0)
        if (e.rc >= 6) {
            m.epv = 0;
        } else {
            // moderate policy: protect moderate reuse as well on hit
            // This follows CARE: for moderate/high reuse, drop EPV to 0 on hit
            // If low-reuse, gradually decrement EPV on hit (making it more evictable)
            if (e.rc == 0) {
                if (m.epv > 0) m.epv--;
            } else {
                m.epv = 0;
            }
        }

        // If this was a demand re-reference to a previously-prefetched line,
        // CARE sets EPV to 3 on first demand re-reference, then to 0 on subsequent reuse.
        // Here, approximate: if line was prefetched and now hit by demand (req->type == GETS),
        // set EPV -> 0 to protect if further reuses happen. (Fine-tune as needed.)
        // Note: MemReq's type enums vary; user can refine this mapping if desired.
        (void)req; // keep compiler quiet if unused
    }

    // Candidate ranking (victim selection). Template to match ReplPolicy interface.
    template <typename C>
    uint32_t rank(const MemReq* req, C cands) {
        // CARE: choose a victim among candidates with highest EPV (3 highest eviction priority).
        // If multiple candidates tie, choose one with lowest reuse hint (or random/tiebreak).
        uint32_t best = *cands.begin();
        int best_epv = -1;
        for (auto it = cands.begin(); it != cands.end(); it.inc()) {
            uint32_t lineId = *it;
            if (lineId >= numLines) continue;
            CareMeta& m = metas[lineId];
            int epv = (int)m.epv;
            // If line is invalid (cc->isValid(lineId) == false), prefer it immediately.
            if (cc && !cc->isValid(lineId)) {
                return lineId;
            }
            if (epv > best_epv) {
                best_epv = epv;
                best = lineId;
            } else if (epv == best_epv) {
                // tie-break: prefer line with lower rc/pd (i.e., less likely to be useful).
                uint16_t s1 = metas[best].signature;
                uint16_t s2 = m.signature;
                auto &e1 = CARE_SHT[care_sht_index(s1)];
                auto &e2 = CARE_SHT[care_sht_index(s2)];
                int score1 = (int)e1.rc * 2 + (int)e1.pd;
                int score2 = (int)e2.rc * 2 + (int)e2.pd;
                if (score2 < score1) best = lineId;
            }
        }
        return best;
    }

    DECL_RANK_BINDINGS;

    // Called after replacement (eviction): update SHT based on metadata and reset meta for that line
    void replaced(uint32_t id) override {
        if (id >= numLines) return;
        CareMeta& m = metas[id];
        uint16_t sig = m.signature;
        auto &e = CARE_SHT[care_sht_index(sig)];

        // Update RC on eviction: if R==0 (never re-referenced), decrement RC
        if (m.R == 0) {
            if (e.rc > 0) e.rc--;
        }

        // Update PD based on PMCS (quantized PMC)
        if (m.pmcs == 3) {
            if (e.pd < 7) e.pd++;
        } else if (m.pmcs == 0) {
            if (e.pd > 0) e.pd--;
        }

        // reset metadata for next insertion
        m.R = 0;
        m.epv = 3;     // give high eviction priority by default for new/unknown lines
        m.prefetch = 0;
        m.pmcs = 0;
        m.signature = 0;
    }

    // Helper: allow external code (timing_cache) to set per-line metadata on insert.
    // This mirrors how other policies store per-line extra metadata in their arrays.
    void setSignature(uint32_t id, uint16_t sig) {
        if (id >= numLines) return;
        metas[id].signature = sig & 0x3FFF;
    }
    void setPMCS(uint32_t id, uint8_t pmcs) {
        if (id >= numLines) return;
        metas[id].pmcs = pmcs & 0x3;
    }
    void setPrefetch(uint32_t id, uint8_t pf) {
        if (id >= numLines) return;
        metas[id].prefetch = pf ? 1 : 0;
    }
    void setEPV(uint32_t id, uint8_t epv) {
        if (id >= numLines) return;
        metas[id].epv = epv & 0x3;
    }
};

#endif // CARE_REPL_H_
