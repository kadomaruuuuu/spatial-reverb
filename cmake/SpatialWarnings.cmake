# Strict warnings for the project's own JUCE-free code (spatial_core, its tests,
# the CLI). The plugin uses juce::juce_recommended_warning_flags instead,
# because these flags would also apply to the JUCE module sources compiled
# into the plugin target.

function(spatial_enable_strict_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
        if(SPATIAL_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion
            -Wdouble-promotion
            -Wold-style-cast
            -Wnon-virtual-dtor
            -Woverloaded-virtual
            -Wnull-dereference
            -Wimplicit-fallthrough)
        if(SPATIAL_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Warnings-as-errors for targets that use JUCE's recommended warning flags.
function(spatial_juce_warnings_as_errors target)
    if(SPATIAL_WARNINGS_AS_ERRORS AND NOT MSVC)
        target_compile_options(${target} PRIVATE -Werror)
    endif()
endfunction()
