# The HRTF data set of the headphone playback (docs/acoustic-model.md 5.3,
# docs/references.md 3): the RIEC HRTF Database, subject 080 (KEMAR).
#
# The SOFA file is downloaded into SPATIAL_DOWNLOAD_CACHE and checked against
# its SHA-256, like the archives in SpatialDependencies.cmake. As with
# FETCHCONTENT_SOURCE_DIR_<NAME> for those, -DSPATIAL_HRTF_SOFA_SOURCE=<file>
# uses a local copy instead: it is checked against the same SHA-256 and read
# where it is, so nothing is downloaded or copied into the cache
# (scripts/check-local-sources.sh). Its impulse
# responses are a compressed HDF5 dataset, which the C++ standard library
# cannot read, so h5dump (the HDF5 command line tools) writes the datasets
# that are needed as raw little-endian binaries at configure time. Their
# SHA-256 are checked too, so the version of h5dump does not matter. A tool
# built with the project (hrtf/tools/EmbedBytes.cpp) turns them into C++ byte
# arrays of the library spatial_hrtf_data (hrtf/CMakeLists.txt).
#
# The data must not go into Git, and builds that contain it must not be given
# to others: the database's terms do not allow publishing modified data
# (docs/requirements.md 6.6).

set(SPATIAL_HRTF_SOFA_URL "https://www.riec.tohoku.ac.jp/pub/hrtf/data/RIEC_hrir_subject_080.sofa")
set(SPATIAL_HRTF_SOFA_FILE "RIEC_hrir_subject_080.sofa")
set(SPATIAL_HRTF_SOFA_SHA256 "bb79c206c6b1a607bd7e5b1482660b44b307f9146e9a18da4dd51926c6f4f1e9")

set(SPATIAL_HRTF_SOFA_SOURCE "" CACHE FILEPATH
    "A local copy of ${SPATIAL_HRTF_SOFA_FILE} to use instead of downloading it (its SHA-256 is still checked)")

if(SPATIAL_HRTF_SOFA_SOURCE)
    if(NOT EXISTS "${SPATIAL_HRTF_SOFA_SOURCE}" OR IS_DIRECTORY "${SPATIAL_HRTF_SOFA_SOURCE}")
        message(FATAL_ERROR "Spatial Reverb: SPATIAL_HRTF_SOFA_SOURCE is not a file: ${SPATIAL_HRTF_SOFA_SOURCE}")
    endif()
    file(SHA256 "${SPATIAL_HRTF_SOFA_SOURCE}" local_sofa_hash)
    if(NOT local_sofa_hash STREQUAL SPATIAL_HRTF_SOFA_SHA256)
        message(FATAL_ERROR "Spatial Reverb: ${SPATIAL_HRTF_SOFA_SOURCE} (SPATIAL_HRTF_SOFA_SOURCE) has the SHA-256 ${local_sofa_hash}, "
            "expected ${SPATIAL_HRTF_SOFA_SHA256}")
    endif()
    message(STATUS "Spatial Reverb: HRTF data set from ${SPATIAL_HRTF_SOFA_SOURCE} (SPATIAL_HRTF_SOFA_SOURCE); nothing is downloaded")
    set(SPATIAL_HRTF_SOFA "${SPATIAL_HRTF_SOFA_SOURCE}")
else()
    spatial_download_archive(SPATIAL_HRTF_SOFA "${SPATIAL_HRTF_SOFA_URL}" "${SPATIAL_HRTF_SOFA_FILE}" "${SPATIAL_HRTF_SOFA_SHA256}")
endif()

find_program(SPATIAL_H5DUMP h5dump)
if(NOT SPATIAL_H5DUMP)
    message(FATAL_ERROR "Spatial Reverb: h5dump is needed to read the HRTF data set ${SPATIAL_HRTF_SOFA_FILE}. "
        "Install the HDF5 command line tools (Arch Linux: hdf5, Debian and Ubuntu: hdf5-tools, Homebrew: hdf5) "
        "or set SPATIAL_H5DUMP to the program.")
endif()

set(SPATIAL_HRTF_DATA_DIR "${CMAKE_BINARY_DIR}/hrtf-data")
file(MAKE_DIRECTORY "${SPATIAL_HRTF_DATA_DIR}")

# Writes one dataset of the SOFA file as a raw little-endian binary and checks
# its SHA-256. An output that already has the right hash is kept.
function(spatial_extract_hrtf_dataset dataset output sha256)
    if(EXISTS "${output}")
        file(SHA256 "${output}" existing_hash)
        if(existing_hash STREQUAL sha256)
            return()
        endif()
    endif()

    execute_process(
        COMMAND "${SPATIAL_H5DUMP}" -d "/${dataset}" -b LE -o "${output}" "${SPATIAL_HRTF_SOFA}"
        RESULT_VARIABLE extract_result
        OUTPUT_QUIET
        ERROR_VARIABLE extract_error)
    if(NOT extract_result EQUAL 0 OR NOT EXISTS "${output}")
        file(REMOVE "${output}")
        message(FATAL_ERROR "Spatial Reverb: h5dump could not write /${dataset} of ${SPATIAL_HRTF_SOFA}: ${extract_error}")
    endif()

    file(SHA256 "${output}" extracted_hash)
    if(NOT extracted_hash STREQUAL sha256)
        file(REMOVE "${output}")
        message(FATAL_ERROR "Spatial Reverb: /${dataset} written by ${SPATIAL_H5DUMP} has the SHA-256 ${extracted_hash}, expected ${sha256}")
    endif()
endfunction()

# Data.IR: 865 directions x 2 receivers x 512 taps, float64.
spatial_extract_hrtf_dataset("Data.IR" "${SPATIAL_HRTF_DATA_DIR}/ir.bin"
    "dcd558d6035cf97d2e4d9dc5a387740f6ff216b4443afca109c6999078849928")
# SourcePosition: 865 x (azimuth deg, elevation deg, distance m), float64.
spatial_extract_hrtf_dataset("SourcePosition" "${SPATIAL_HRTF_DATA_DIR}/source-position.bin"
    "eb842a3a86d47bc436be35d3758b11809e142bcc11dcdb767284dc0a304082aa")
# Data.SamplingRate: one float64 (48000).
spatial_extract_hrtf_dataset("Data.SamplingRate" "${SPATIAL_HRTF_DATA_DIR}/sampling-rate.bin"
    "785be3e3bbebb8cf9742b0c7eea63698a3640f7145c9052648f83d54b4c3b6ab")
