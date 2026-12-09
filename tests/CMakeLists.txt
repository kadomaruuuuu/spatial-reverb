include(Catch)

# Tests for spatial_core. They must not depend on JUCE.
add_executable(spatial_core_tests
    core/AcousticAnalyzerTests.cpp
    core/AcousticImpedanceModelTests.cpp
    core/AcousticMaterialTests.cpp
    core/BandSplitTests.cpp
    core/FdtdBoundaryTests.cpp
    core/FdtdFreeFieldTests.cpp
    core/FdtdGridTests.cpp
    core/FdtdParallelSolverTests.cpp
    core/FdtdSolverTests.cpp
    core/FftTests.cpp
    core/GeometryTests.cpp
    core/HrtfTests.cpp
    core/HybridIrTests.cpp
    core/ImageSourceEngineTests.cpp
    core/ImpulseResponseGeneratorTests.cpp
    core/LateReverbTests.cpp
    core/MediumTests.cpp
    core/ModalAnalyzerTests.cpp
    core/ModalSpectrumTests.cpp
    core/OrientationTests.cpp
    core/PropagationTests.cpp
    core/RandomStreamTests.cpp
    core/RayTracingEngineTests.cpp
    core/ReflectionRendererTests.cpp
    core/ReflectionTests.cpp
    core/RoomModelTests.cpp
    core/SimulationSceneTests.cpp
    core/SpinYieldBarrierTests.cpp
    core/VersionTests.cpp
    core/WaveAcousticsEngineTests.cpp
    core/WaveBudgetTests.cpp
    core/WaveFieldSliceTests.cpp
    core/WaveFieldTests.cpp
    core/WaveImpulseResponseTests.cpp
    core/WavWriterTests.cpp)
target_link_libraries(spatial_core_tests PRIVATE spatial::core Catch2::Catch2WithMain)
spatial_enable_strict_warnings(spatial_core_tests)
spatial_enable_realtime_sanitizer(spatial_core_tests)
catch_discover_tests(spatial_core_tests
    DISCOVERY_MODE PRE_TEST
    TEST_PREFIX "core: ")

# Tests of the command line of spatial_cli (no JUCE either).
add_executable(spatial_cli_tests
    cli/CliOptionsTests.cpp
    cli/ReportJsonTests.cpp)
target_link_libraries(spatial_cli_tests PRIVATE spatial_cli_options Catch2::Catch2WithMain)
spatial_enable_strict_warnings(spatial_cli_tests)
catch_discover_tests(spatial_cli_tests
    DISCOVERY_MODE PRE_TEST
    TEST_PREFIX "cli: ")

# Tests of the embedded HRTF data set (spatial_hrtf_data, RIEC subject 080)
# and of the headphone playback with it.
add_executable(spatial_hrtf_tests
    hrtf/RiecKemar080Tests.cpp)
target_link_libraries(spatial_hrtf_tests PRIVATE spatial::hrtf_data Catch2::Catch2WithMain)
spatial_enable_strict_warnings(spatial_hrtf_tests)
catch_discover_tests(spatial_hrtf_tests
    DISCOVERY_MODE PRE_TEST
    TEST_PREFIX "hrtf: ")

# Tests of scripts/install-local.sh, which installs on Linux only. They install
# a made-up build into temporary folders (not the real plug-in, not ~/.vst3).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME "scripts: install-local.sh puts the new installation in place in one step and keeps the old one when a step fails"
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/scripts/install-local-tests.sh" "${PROJECT_SOURCE_DIR}/scripts/install-local.sh")
endif()

# Tests of scripts/render-listening-irs.sh with a made-up spatial_cli (bash,
# without ffmpeg: the script runs without --sound). Linux only, like the
# script's other users.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME "scripts: render-listening-irs.sh renders a hybrid IR for each crossover and passes the budget and thread options"
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/scripts/render-listening-irs-tests.sh" "${PROJECT_SOURCE_DIR}/scripts/render-listening-irs.sh")
endif()

# Benchmarks of spatial_core and the HRTF preparation (docs/performance.md).
# Built with the tests, but not run by ctest: run
# build/<preset>/tests/spatial_core_bench by hand, preferably in the release
# preset.
add_executable(spatial_core_bench
    bench/CoreBenchmarks.cpp
    bench/HybridBenchmarks.cpp
    bench/PffdtdComparisonBenchmarks.cpp
    bench/WaveBudgetBenchmarks.cpp
    bench/WaveSpeedBenchmarks.cpp
    bench/WaveThreadBenchmarks.cpp)
# spatial_cli_options and SPATIAL_SOURCE_DIR: the spatial presets are built
# from scripts/render-listening-irs.sh as the CLI builds them ("[presets]").
target_link_libraries(spatial_core_bench PRIVATE spatial::hrtf_data spatial_cli_options Catch2::Catch2WithMain)
target_compile_definitions(spatial_core_bench PRIVATE SPATIAL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
spatial_enable_strict_warnings(spatial_core_bench)

# Sanitizer self-tests: programs that the sanitizer must stop with its
# report. Each passes only when the report appears in the output.
if(SPATIAL_RTSAN)
    add_executable(spatial_rtsan_self_test sanitizers/RealtimeSanitizerSelfTest.cpp)
    target_include_directories(spatial_rtsan_self_test PRIVATE support)
    spatial_enable_realtime_sanitizer(spatial_rtsan_self_test)
    add_test(NAME "rtsan: an allocation on the audio thread is detected" COMMAND spatial_rtsan_self_test)
    set_tests_properties("rtsan: an allocation on the audio thread is detected" PROPERTIES
        PASS_REGULAR_EXPRESSION "ERROR: RealtimeSanitizer: unsafe-library-call"
        ENVIRONMENT "RTSAN_OPTIONS=halt_on_error=1")
endif()

if("address" IN_LIST SPATIAL_SANITIZER)
    add_executable(spatial_lsan_self_test sanitizers/LeakSanitizerSelfTest.cpp)
    add_test(NAME "asan: a memory leak is detected" COMMAND spatial_lsan_self_test)
    set_tests_properties("asan: a memory leak is detected" PROPERTIES
        PASS_REGULAR_EXPRESSION "ERROR: LeakSanitizer: detected memory leaks"
        ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1")
endif()

if(SPATIAL_BUILD_PLUGIN)
    juce_add_console_app(spatial_plugin_tests
        PRODUCT_NAME "Spatial Plugin Tests")
    target_sources(spatial_plugin_tests PRIVATE
        plugin/TestMain.cpp
        plugin/AnalysisDisplayTests.cpp
        plugin/ConvolutionEngineTests.cpp
        plugin/DragRequestTests.cpp
        plugin/EditorBehaviourTests.cpp
        plugin/EditorPopupTests.cpp
        plugin/JuceConvolutionTests.cpp
        plugin/PluginProcessorTests.cpp
        plugin/PluginEditorTests.cpp
        plugin/PresetEditorTests.cpp
        plugin/PresetTests.cpp
        plugin/ReverbProcessorTests.cpp
        plugin/RoomViewTests.cpp
        plugin/SimulationManagerTests.cpp
        plugin/StateTests.cpp
        plugin/WaveAcousticsPluginTests.cpp
        plugin/WaveFieldTests.cpp
        plugin/WavePanelTests.cpp
        plugin/WetProcessorTests.cpp
        support/DisplayConnection.cpp)
    target_include_directories(spatial_plugin_tests PRIVATE support)
    # spatial_cli_options: the factory presets are compared with the
    # listening rooms as the CLI builds them (PresetTests.cpp).
    target_link_libraries(spatial_plugin_tests PRIVATE spatial_plugin_code spatial_cli_options Catch2::Catch2)
    # JUCE_LOG_ASSERTIONS: jassert is active in every build type and reports
    # to the logger in TestMain.cpp, which fails the program.
    # JUCE_MODAL_LOOPS_PERMITTED: the window test runs JUCE's message loop.
    # SPATIAL_SOURCE_DIR: the tests read scripts/render-listening-irs.sh.
    target_compile_definitions(spatial_plugin_tests PRIVATE
        JUCE_LOG_ASSERTIONS=1
        JUCE_MODAL_LOOPS_PERMITTED=1
        SPATIAL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # With jassert active in release builds (JUCE_LOG_ASSERTIONS), GCC 16
        # at -O3 reports stringop-overflow inside JUCE's juce_dsp module:
        # FilterDesign.cpp dereferences the coefficient objects that
        # makeLowPass() and friends create with new, and GCC follows a path on
        # which they are null. That path does not exist, so the warning is
        # switched off for this one JUCE file of the test program only.
        set_source_files_properties("${juce_SOURCE_DIR}/modules/juce_dsp/juce_dsp.cpp"
            TARGET_DIRECTORY spatial_plugin_tests
            PROPERTIES COMPILE_OPTIONS "-Wno-stringop-overflow")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # The window test checks the window on the X server itself.
        find_package(X11 REQUIRED)
        target_link_libraries(spatial_plugin_tests PRIVATE X11::X11)
    endif()
    spatial_enable_realtime_sanitizer(spatial_plugin_tests)
    spatial_juce_warnings_as_errors(spatial_plugin_tests)

    # Measurements of the plug-in's audio processing (docs/performance.md 11).
    # Not run by ctest: run it by hand in the release preset. Linux only: it
    # reads the heap with glibc's mallinfo2, the threads from /proc and the
    # CPU time with getrusage, and the measurements are made on the
    # development machine.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        juce_add_console_app(spatial_plugin_bench
            PRODUCT_NAME "Spatial Plugin Bench")
        target_sources(spatial_plugin_bench PRIVATE bench/PluginBenchmarks.cpp)
        target_include_directories(spatial_plugin_bench PRIVATE support)
        target_link_libraries(spatial_plugin_bench PRIVATE spatial_plugin_code Catch2::Catch2WithMain)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            set_source_files_properties("${juce_SOURCE_DIR}/modules/juce_dsp/juce_dsp.cpp"
                TARGET_DIRECTORY spatial_plugin_bench
                PROPERTIES COMPILE_OPTIONS "-Wno-stringop-overflow")
        endif()
        spatial_juce_warnings_as_errors(spatial_plugin_bench)
    endif()

    # The test tagged [gui] opens a window. Without DISPLAY it calls SKIP()
    # and ctest reports it as skipped (it fails instead when
    # SPATIAL_REQUIRE_DISPLAY=1); with a DISPLAY that cannot be reached it
    # fails.
    catch_discover_tests(spatial_plugin_tests
        DISCOVERY_MODE PRE_TEST
        TEST_PREFIX "plugin: "
        PROPERTIES ENVIRONMENT "RTSAN_OPTIONS=halt_on_error=1")

    # Checks of the test program itself.
    add_test(NAME "plugin self-test: a JUCE assertion fails the test program"
        COMMAND spatial_plugin_tests "[assertion-self-test]")
    set_tests_properties("plugin self-test: a JUCE assertion fails the test program" PROPERTIES
        PASS_REGULAR_EXPRESSION "JUCE assertions failed during the tests: 1")

    # The window test asks the X server only on Linux (DisplayConnection.cpp).
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME "plugin self-test: the window test fails when DISPLAY cannot be reached"
            COMMAND spatial_plugin_tests "The editor can be shown in a window")
        set_tests_properties("plugin self-test: the window test fails when DISPLAY cannot be reached" PROPERTIES
            ENVIRONMENT "DISPLAY=:98765"
            PASS_REGULAR_EXPRESSION "DISPLAY=:98765 is set, but the X server cannot be reached"
            FAIL_REGULAR_EXPRESSION "All tests passed")

        add_test(NAME "plugin self-test: without DISPLAY the window test fails when a display is required"
            COMMAND spatial_plugin_tests "The editor can be shown in a window")
        set_tests_properties("plugin self-test: without DISPLAY the window test fails when a display is required" PROPERTIES
            ENVIRONMENT_MODIFICATION "DISPLAY=unset:;SPATIAL_REQUIRE_DISPLAY=set:1"
            PASS_REGULAR_EXPRESSION "SPATIAL_REQUIRE_DISPLAY=1, but DISPLAY is not set"
            FAIL_REGULAR_EXPRESSION "All tests passed|skipped")
    endif()
endif()
