# The plugin's own sources live in an INTERFACE library, so that the plugin
# and the plugin tests compile exactly the same code with the same JUCE
# settings.

add_library(spatial_plugin_code INTERFACE)

target_sources(spatial_plugin_code INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/AnalysisGeometry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/AnalysisPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ConvolutionEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayAnalysis.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/DisplayPaths.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorTheme.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/HeaderBar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ParameterStrip.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PluginEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PluginProcessor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PluginState.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PresetBar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PresetManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/RayTracingPool.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/RoomViewGeometry.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/RoomViewport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SimulationManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SimulationSettings.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SpacePanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SpaceState.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/StatusDescription.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WaveDescription.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WaveDisplay.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WaveFieldView.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WavePanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WaveSimulationGate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/WetProcessor.cpp")

# The factory space presets (docs/architecture.md 5.3), built into the
# plug-in. PresetManager reads them in the order of their file names.
juce_add_binary_data(spatial_factory_presets
    HEADER_NAME FactoryPresetData.h
    NAMESPACE FactoryPresetData
    SOURCES
        "${PROJECT_SOURCE_DIR}/presets/01-vocal-booth.json"
        "${PROJECT_SOURCE_DIR}/presets/02-living-room.json"
        "${PROJECT_SOURCE_DIR}/presets/03-studio-live-room.json"
        "${PROJECT_SOURCE_DIR}/presets/04-classroom.json"
        "${PROJECT_SOURCE_DIR}/presets/05-concrete-garage.json"
        "${PROJECT_SOURCE_DIR}/presets/06-chamber-hall.json"
        "${PROJECT_SOURCE_DIR}/presets/07-concert-hall.json"
        "${PROJECT_SOURCE_DIR}/presets/08-stone-church.json"
        "${PROJECT_SOURCE_DIR}/presets/09-gymnasium.json")

# The editor's texts are UTF-8 in the sources (EditorTheme.h ui()).
if(MSVC)
    target_compile_options(spatial_plugin_code INTERFACE /utf-8)
endif()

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

# spatial_hrtf_data holds the RIEC HRTF data of the headphone playback.
# Because of the data's terms, a plugin built with it must not be given to
# others (docs/requirements.md 6.6, docs/references.md 3).
target_link_libraries(spatial_plugin_code INTERFACE
    spatial::core
    spatial::hrtf_data
    spatial_factory_presets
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
