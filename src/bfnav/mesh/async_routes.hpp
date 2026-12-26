// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/mesh/types.hpp"
#include <memory>
#include <optional>

namespace bf {
class AiCellMap;
namespace bfnav {class StaticCollision;}
namespace bfnav::mesh {
// Everything behind this handle is scoped to one hosted round. Maps are
// immutable after publication. Only the simulation owns tickets and orders.
class AsyncRoutes {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    struct Ticket {size_t slot;uint64_t generation;};
    struct Totals {
        unsigned workers=0,layers=0,ready=0,empty=0,skipped=0,errors=0;
        uint64_t tiles=0,polygons=0,bytes=0,bakeUs=0,queries=0,queryUs=0;
    };
    AsyncRoutes(const Terrain&,const Scene&,size_t slots,unsigned lanes,
                std::shared_ptr<const StaticCollision> collision={});
    ~AsyncRoutes();
    AsyncRoutes(const AsyncRoutes&)=delete;
    AsyncRoutes& operator=(const AsyncRoutes&)=delete;
    // Scheduling a profile never waits for construction. A ready layer
    // may immediately be used by a request for a different bot.
    bool prepare(const AiCellMap&,Profile);
    std::optional<Ticket> submit(size_t slot,const AiCellMap&,Profile,Request);
    void cancel(Ticket);
    std::optional<Answer> poll(Ticket);
    Totals totals()const;
};
}
}
