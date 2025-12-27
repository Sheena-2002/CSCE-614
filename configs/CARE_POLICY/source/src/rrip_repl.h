/*#ifndef RRIP_REPL_H_
#define RRIP_REPL_H_

#include "repl_policies.h"

// Static RRIP
class SRRIPReplPolicy : public ReplPolicy {
    protected:
        // add class member variables here

    public:
        // add member methods here, refer to repl_policies.h

        // DECL_RANK_BINDINGS;
};
#endif // RRIP_REPL_H_*/


#ifndef RRIP_REPL_H_
#define RRIP_REPL_H_

#include "repl_policies.h"

// Static RRIP
class SRRIPReplPolicy : public ReplPolicy
{
protected:
    // add class member variables here
    uint8_t *rrpv; // RRPV per line
    uint32_t numLines;
    uint32_t rpvMax;      // maximum RRPV value
    uint32_t insertVal;   // value to assign on insertion (usually rpvMax-1)
    int32_t lastReplaced; // track last replaced id so update() can detect insertion

public:
    // add member methods here, refer to repl_policies.h
    explicit SRRIPReplPolicy(uint32_t _numLines, uint32_t _rpvMax = 3)
        : numLines(_numLines), rpvMax(_rpvMax), lastReplaced(-1)
    {
        if (rpvMax == 0)
            rpvMax = 1;
        insertVal = (rpvMax > 0) ? (rpvMax - 1) : 0;
        rrpv = gm_calloc<uint8_t>(numLines);
        for (uint32_t i = 0; i < numLines; i++)
            rrpv[i] = insertVal; // cold insert
    }

    ~SRRIPReplPolicy()
    {
        gm_free(rrpv);
    }

    void update(uint32_t id, const MemReq *req)
    {
        // If this id was just replaced, treat update as insertion
        if (lastReplaced == (int32_t)id)
        {
            rrpv[id] = insertVal;
            lastReplaced = -1;
        }
        else
        {
            // On hit/access, set to MRU
            rrpv[id] = 0;
        }
    }

    void replaced(uint32_t id)
    {
        // mark that this id was replaced (will be inserted shortly)
        lastReplaced = id;
    }

    template <typename C>
    inline uint32_t rank(const MemReq *req, C cands)
    {
        // Prefer invalid (empty) lines first
        for (auto ci = cands.begin(); ci != cands.end(); ci.inc())
        {
            uint32_t id = *ci;
            if (!cc->isValid(id))
                return id;
        }

        // Find candidate with RRPV == rpvMax. If none, increment RRPV of candidates and retry.
        while (true)
        {
            for (auto ci = cands.begin(); ci != cands.end(); ci.inc())
            {
                uint32_t id = *ci;
                if (rrpv[id] == rpvMax)
                    return id;
            }

            // increment (age) all candidate RRPVs up to rpvMax
            for (auto ci = cands.begin(); ci != cands.end(); ci.inc())
            {
                uint32_t id = *ci;
                if (rrpv[id] < rpvMax)
                    rrpv[id]++;
            }
        }
    }

    DECL_RANK_BINDINGS;
};
#endif // RRIP_REPL_H_