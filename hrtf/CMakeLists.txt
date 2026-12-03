# spatial_hrtf_data: the measured HRIRs of the headphone playback, embedded
# in the program (docs/acoustic-model.md 5.3). cmake/SpatialHrtf.cmake
# downloads the SOFA file and writes the datasets as raw binaries at configure
# time; here spatial_embed_bytes turns them into a C++ source at build time.
#
# The library is separate from spatial_core: the core gets the HRIRs as a
# value (spatial::HrirMeasurement) and does not depend on downloaded data, so
# its tests can use synthetic sets. Builds that link this library contain the
# data and must not be given to others (docs/requirements.md 6.6).

add_executable(spatial_embed_bytes tools/EmbedBytes.cpp)
target_compile_features(spatial_embed_bytes PRIVATE cxx_std_20)
spatial_enable_strict_warnings(spatial_embed_bytes)

set(spatial_hrtf_generated "${CMAKE_CURRENT_BINARY_DIR}/RiecKemar080Bytes.cpp")
add_custom_command(
    OUTPUT "${spatial_hrtf_generated}"
    COMMAND spatial_embed_bytes "${spatial_hrtf_generated}"
        "impulseResponses=${SPATIAL_HRTF_DATA_DIR}/ir.bin"
        "sourcePositions=${SPATIAL_HRTF_DATA_DIR}/source-position.bin"
        "samplingRate=${SPATIAL_HRTF_DATA_DIR}/sampling-rate.bin"
    DEPENDS spatial_embed_bytes
        "${SPATIAL_HRTF_DATA_DIR}/ir.bin"
        "${SPATIAL_HRTF_DATA_DIR}/source-position.bin"
        "${SPATIAL_HRTF_DATA_DIR}/sampling-rate.bin"
    COMMENT "Embedding the HRTF data set (RIEC subject 080)"
    VERBATIM)

add_library(spatial_hrtf_data STATIC
    src/RiecKemar080.cpp
    "${spatial_hrtf_generated}")
add_library(spatial::hrtf_data ALIAS spatial_hrtf_data)
target_include_directories(spatial_hrtf_data PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(spatial_hrtf_data PUBLIC spatial::core)
set_target_properties(spatial_hrtf_data PROPERTIES POSITION_INDEPENDENT_CODE ON)
spatial_enable_strict_warnings(spatial_hrtf_data)
