#pragma once

#include "Emerald/Core/Defines.h"

namespace Ascension {

// Time the hero has spent on the hub map. Open is true while that map is the
// current one. Entering the hub from anywhere else opens the visit and does not
// clear Seconds. Leaving closes it and leaves Seconds where they are. The next
// entry continues from that count. The run stores Seconds as townMs.
struct TownVisit {
    f32 Seconds = 0.0f;
    bool Open = false;
};

// `onHub` is the map the hero is standing on now.
inline void NoteTownMap(TownVisit& visit, bool onHub)
{
    visit.Open = onHub;
}

// Adds `dt` only while the visit is open. Zero, negative, and non-finite steps
// add nothing.
inline void StepTownVisit(TownVisit& visit, f32 dt)
{
    if (!visit.Open || !(dt > 0.0f))
        return;
    visit.Seconds += dt;
}

} // namespace Ascension
