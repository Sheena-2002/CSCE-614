#ifndef PACIPV_REPL_H_
#define PACIPV_REPL_H_

#include "repl_policies.h"

#include <vector>
#include <cstdint>

class PACIPVReplPolicy : public ReplPolicy {
protected:
    
    uint8_t*  rrpv;
    const uint16_t demand_vector[5] = {0,1,1,0,3}; // Demand IPV    first 4 are maping last is what first insert rrip value is
    const uint16_t prefetch_vector[5] = {0,1,0,0,3}; // Prefetch IPV    first 4 are maping last is what first insert rrip value is

    //SRRIP-HP for HW4 would be this
    // const uint16_t demand_vector[5] = {0,0,0,0,2}; 
    // const uint16_t prefetch_vector[5] = {0,0,0,0,2}; 


    uint32_t num_ways;
    uint32_t  numLines;
    uint32_t  RRIP_MAX;  // usally 3 for SRRIP and PACIPV
public:

    // Constructor
    explicit PACIPVReplPolicy(uint32_t _numLines, uint32_t _RRIP_MAX) : rrpv(nullptr), numLines(_numLines), RRIP_MAX(_RRIP_MAX) 
    {
        rrpv = gm_calloc<uint8_t>(numLines);
        for (uint32_t i = 0; i < numLines; ++i) 
            rrpv[i] = (uint8_t)RRIP_MAX;
    }

    // Destructor
    ~PACIPVReplPolicy()
    { 
        gm_free(rrpv); 
    }

    // allways gets called on hit, and just after replaced
    void update(uint32_t id, const MemReq* req) override {
        if(req->is(MemReq::PREFETCH))
        {
            // Prefetch access
            if(rrpv[id] == RRIP_MAX + 1)
                rrpv[id] = prefetch_vector[4]; // if it was just replaced
            else
                rrpv[id] = prefetch_vector[rrpv[id]]; // normal hit
        }
        else
        {
            // Demand access
            if(rrpv[id] == RRIP_MAX + 1)
                rrpv[id] = demand_vector[4]; // if it was just replaced
            else
                rrpv[id] = demand_vector[rrpv[id]]; // normal hit
        }
    }

    // called when a line is replaced
    void replaced(uint32_t id) override {
        rrpv[id] = RRIP_MAX + 1; // this sets it to a special value to indicate it was just replaced, so update can set it properly 
    }

    template <typename C> inline uint32_t rank(const MemReq* req, C cands) {
        // Prefer invalid candidates first
        if (cc) {
            for (auto ci = cands.begin(); ci != cands.end(); ci.inc())
                if (!cc->isValid(*ci)) return *ci;
        }

        //ends when return
        while(true) {
            // Look for first RRPV == RRIP_MAX
            for (auto ci = cands.begin(); ci != cands.end(); ci.inc()) {
                uint32_t id = *ci;
                if (rrpv[id] == RRIP_MAX) 
                    return id;
            }
            
            // Age all candidates (saturate at RRIP_MAX)
            for (auto ci = cands.begin(); ci != cands.end(); ci.inc()) {
                uint32_t id = *ci;
                if (rrpv[id] < RRIP_MAX) 
                    rrpv[id] += 1;
            }
        }
    }

    DECL_RANK_BINDINGS;
    
private:

};
#endif // PACIPV_REPL_H_