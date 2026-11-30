#include "AppHealth.h"

#include "LocationHealth.h"

namespace crow {

LocationHealth &locationHealth()
{
    // Quicker than crow-thumbd's: someone is looking.
    static LocationHealth *health = new LocationHealth({ .probeTimeoutMs = 4000, .recheckMs = 5000,
                                                         .minProbeGapMs = 3000 });
    return *health;
}

} // namespace crow
