# address, undefined and thread are applied to the whole build (including
# JUCE), so that instrumented and uninstrumented code are never mixed.
#
#   address;undefined  AddressSanitizer + UndefinedBehaviorSanitizer
#   thread             ThreadSanitizer
#   realtime           RealtimeSanitizer (Clang 20 or later). Unlike the
#                      others it is applied only to the test executables
#                      (spatial_enable_realtime_sanitizer): Clang links its
#                      runtime only into executables, so the VST3 shared
#                      library cannot link with it. The checks still cover
#                      all code that the tests call, because the runtime
#                      intercepts unsafe calls (malloc, locks, ...) wherever
#                      they come from. Tests mark audio-thread calls with
#                      spatial::test::runAsAudioThread.

set(SPATIAL_RTSAN OFF)

if(SPATIAL_SANITIZER)
    if(MSVC)
        message(FATAL_ERROR "SPATIAL_SANITIZER is only supported with GCC and Clang")
    endif()

    set(_spatial_sanitizer_flags "")
    foreach(sanitizer IN LISTS SPATIAL_SANITIZER)
        if(sanitizer STREQUAL "address" OR sanitizer STREQUAL "undefined" OR sanitizer STREQUAL "thread")
            list(APPEND _spatial_sanitizer_flags "-fsanitize=${sanitizer}")
        elseif(sanitizer STREQUAL "realtime")
            if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                message(FATAL_ERROR "RealtimeSanitizer needs Clang (use the rtsan preset)")
            endif()
            set(SPATIAL_RTSAN ON)
        else()
            message(FATAL_ERROR "Unknown sanitizer '${sanitizer}' in SPATIAL_SANITIZER")
        endif()
    endforeach()

    if("undefined" IN_LIST SPATIAL_SANITIZER)
        list(APPEND _spatial_sanitizer_flags "-fno-sanitize-recover=undefined")
    endif()

    if(SPATIAL_RTSAN AND _spatial_sanitizer_flags)
        message(FATAL_ERROR "realtime cannot be combined with other sanitizers")
    endif()

    if(_spatial_sanitizer_flags)
        add_compile_options(${_spatial_sanitizer_flags} -fno-omit-frame-pointer)
        add_link_options(${_spatial_sanitizer_flags})
    endif()
    message(STATUS "Spatial Reverb: sanitizers ${SPATIAL_SANITIZER}")
endif()

function(spatial_enable_realtime_sanitizer target)
    if(SPATIAL_RTSAN)
        target_compile_options(${target} PRIVATE -fsanitize=realtime -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=realtime)
        target_compile_definitions(${target} PRIVATE SPATIAL_RTSAN=1)
    endif()
endfunction()
