#include "spatial/RiecKemar080.h"

#include <bit>
#include <cstddef>
#include <cstdint>

namespace spatial::hrtfdata
{

namespace embedded
{
// Defined in the generated RiecKemar080Bytes.cpp (hrtf/CMakeLists.txt): the
// raw little-endian float64 datasets that h5dump wrote.
extern const unsigned char impulseResponses[];
extern const std::size_t impulseResponsesSize;
extern const unsigned char sourcePositions[];
extern const std::size_t sourcePositionsSize;
extern const unsigned char samplingRate[];
extern const std::size_t samplingRateSize;
} // namespace embedded

namespace
{
constexpr std::size_t bytesPerValue = 8;
constexpr std::size_t ears = 2;
constexpr std::size_t valuesPerPosition = 3;

// A little-endian float64, whatever the byte order of the machine.
double readDouble (const unsigned char* bytes) noexcept
{
    std::uint64_t bits = 0;
    for (std::size_t i = bytesPerValue; i-- > 0;)
        bits = (bits << 8) | bytes[i];
    return std::bit_cast<double> (bits);
}
} // namespace

HrirMeasurement riecKemar080()
{
    HrirMeasurement measurement;
    const auto directions = embedded::sourcePositionsSize / (valuesPerPosition * bytesPerValue);
    if (directions == 0 || embedded::sourcePositionsSize != directions * valuesPerPosition * bytesPerValue
        || embedded::samplingRateSize != bytesPerValue || embedded::impulseResponsesSize % (directions * ears * bytesPerValue) != 0)
        return measurement; // prepareBinauralHrtf rejects the empty set

    measurement.sampleRateHz = readDouble (embedded::samplingRate);
    measurement.taps = embedded::impulseResponsesSize / (directions * ears * bytesPerValue);
    measurement.directions.resize (directions);
    for (std::size_t d = 0; d < directions; ++d)
    {
        const auto* position = embedded::sourcePositions + d * valuesPerPosition * bytesPerValue;
        measurement.directions[d] = { readDouble (position), readDouble (position + bytesPerValue), readDouble (position + 2 * bytesPerValue) };
    }

    const auto values = embedded::impulseResponsesSize / bytesPerValue;
    measurement.samples.resize (values);
    for (std::size_t i = 0; i < values; ++i)
        measurement.samples[i] = readDouble (embedded::impulseResponses + i * bytesPerValue);
    return measurement;
}

} // namespace spatial::hrtfdata
