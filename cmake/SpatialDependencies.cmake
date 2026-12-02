# Pinned third-party dependencies.
#
# Each archive is downloaded once into SPATIAL_DOWNLOAD_CACHE, checked against
# its SHA-256, and then handed to FetchContent as a local file. A dependency
# can also be taken from a local source tree with
# -DFETCHCONTENT_SOURCE_DIR_<NAME>=<path> (NAME is JUCE or CATCH2); then its
# archive is neither downloaded nor checked (scripts/check-local-sources.sh
# tests this).
#
# Versions, hashes and licences are recorded in docs/references.md.

include(FetchContent)

function(spatial_download_archive out_path url file_name sha256)
    set(archive "${SPATIAL_DOWNLOAD_CACHE}/${file_name}")

    if(EXISTS "${archive}")
        file(SHA256 "${archive}" existing_hash)
        if(NOT existing_hash STREQUAL sha256)
            message(STATUS "Spatial Reverb: ${file_name} has the wrong hash, downloading it again")
            file(REMOVE "${archive}")
        endif()
    endif()

    if(NOT EXISTS "${archive}")
        message(STATUS "Spatial Reverb: downloading ${url}")
        file(MAKE_DIRECTORY "${SPATIAL_DOWNLOAD_CACHE}")
        file(DOWNLOAD "${url}" "${archive}.part"
            EXPECTED_HASH SHA256=${sha256}
            TLS_VERIFY ON
            STATUS download_status)
        list(GET download_status 0 download_code)
        if(NOT download_code EQUAL 0)
            file(REMOVE "${archive}.part")
            message(FATAL_ERROR "Spatial Reverb: could not download ${url}: ${download_status}")
        endif()
        file(RENAME "${archive}.part" "${archive}")
    endif()

    set(${out_path} "${archive}" PARENT_SCOPE)
endfunction()

# Declares a dependency for FetchContent. Without a local source tree the
# pinned archive is downloaded (or taken from the cache) and checked first.
function(spatial_declare_archive_dependency name url file_name sha256)
    string(TOUPPER "${name}" upper_name)
    set(local_source "${FETCHCONTENT_SOURCE_DIR_${upper_name}}")

    if(local_source)
        # FetchContent uses the local tree and ignores the URL below.
        message(STATUS "Spatial Reverb: ${name} from ${local_source} (FETCHCONTENT_SOURCE_DIR_${upper_name}); nothing is downloaded")
        set(location "${url}")
    else()
        spatial_download_archive(archive "${url}" "${file_name}" "${sha256}")
        set(location "file://${archive}")
    endif()

    FetchContent_Declare(${name}
        URL "${location}"
        URL_HASH SHA256=${sha256}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SYSTEM)
endfunction()

# Catch2 v3.16.1 (BSL-1.0)
if(SPATIAL_BUILD_TESTS)
    spatial_declare_archive_dependency(Catch2
        "https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.1.tar.gz"
        "Catch2-3.16.1.tar.gz"
        "d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d")

    set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()

# JUCE 9.0.6 (AGPLv3 or JUCE 9 EULA; used under AGPLv3, see docs/requirements.md 6.6)
if(SPATIAL_BUILD_PLUGIN)
    spatial_declare_archive_dependency(JUCE
        "https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.6.tar.gz"
        "JUCE-9.0.6.tar.gz"
        "103e6c9d5f17f19bc7b5485a890573609d326513aad4db6b045181f4936ef424")

    set(JUCE_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
    set(JUCE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(JUCE)
endif()
