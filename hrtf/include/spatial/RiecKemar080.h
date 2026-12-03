#pragma once

#include <spatial/Hrtf.h>

#include <string_view>

namespace spatial::hrtfdata
{

// The measured HRIRs of the RIEC HRTF Database, subject 080 (the KEMAR dummy
// head), embedded at build time (cmake/SpatialHrtf.cmake,
// docs/references.md 3): 865 directions, 2 ears, 512 taps at 48 kHz, as
// stored in the SOFA file (SimpleFreeFieldHRIR): receiver 0 is the left ear,
// azimuth counts counter-clockwise from the front (90 degrees is the left),
// elevation from the horizontal plane upwards, the distance is 1.5 m.
// Decoded on every call; prepareBinauralHrtf turns it into the set that the
// IR uses.
//
// The database's terms allow research, academic and educational use only and
// do not allow publishing modified data: a build that contains this data
// must not be given to others (docs/requirements.md 6.6).
[[nodiscard]] HrirMeasurement riecKemar080();

inline constexpr std::string_view riecKemar080Description = "RIEC HRTF Database, subject 080 (KEMAR)";

} // namespace spatial::hrtfdata
