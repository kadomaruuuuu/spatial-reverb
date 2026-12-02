#include "spatial/Version.h"

namespace spatial
{

Version libraryVersion() noexcept
{
    return { SPATIAL_VERSION_MAJOR, SPATIAL_VERSION_MINOR, SPATIAL_VERSION_PATCH };
}

std::string_view libraryVersionString() noexcept
{
    return SPATIAL_VERSION_STRING;
}

} // namespace spatial
