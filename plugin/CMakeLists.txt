# The plugin's own sources live in an INTERFACE library, so that the plugin
# and the plugin tests compile exactly the same code with the same JUCE
# settings.

add_library(spatial_plugin_code INTERFACE)

target_sources(spatial_plugin_code INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PluginProcessor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PluginEditor.cpp")

target_include_directories(spatial_plugin_code INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")

# JUCE_WEB_BROWSER and JUCE_USE_CURL are off so that the Linux build does not
# need WebKit or curl. JUCE_VST3_CAN_REPLACE_VST2 is off because there is no
# VST2 version to replace.
target_compile_definitions(spatial_plugin_code INTERFACE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    SPATIAL_PLUGIN_VERSION_STRING="${PROJECT_VERSION}")

target_link_libraries(spatial_plugin_code INTERFACE
    spatial::core
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# The manufacturer and plugin codes identify the plugin to hosts. Changing
# them makes hosts treat it as a different plugin, so they must stay fixed.
juce_add_plugin(SpatialReverb
    PRODUCT_NAME "Spatial Reverb"
    VERSION "${PROJECT_VERSION}"
    COMPANY_NAME "Spatial Reverb Project"
    BUNDLE_ID "org.spatialreverb.SpatialReverb"
    DESCRIPTION "Physically based spatial reverb"
    PLUGIN_MANUFACTURER_CODE Sptl
    PLUGIN_CODE Srvb
    FORMATS VST3 Standalone
    VST3_CATEGORIES Fx Reverb
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_link_libraries(SpatialReverb PRIVATE spatial_plugin_code)
spatial_juce_warnings_as_errors(SpatialReverb)
