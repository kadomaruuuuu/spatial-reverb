include(Catch)

# Tests for spatial_core. They must not depend on JUCE.
add_executable(spatial_core_tests
    core/VersionTests.cpp)
target_link_libraries(spatial_core_tests PRIVATE spatial::core Catch2::Catch2WithMain)
spatial_enable_strict_warnings(spatial_core_tests)
spatial_enable_realtime_sanitizer(spatial_core_tests)
catch_discover_tests(spatial_core_tests
    DISCOVERY_MODE PRE_TEST
    TEST_PREFIX "core: ")

# In the rtsan preset: a program that must be stopped by RealtimeSanitizer.
if(SPATIAL_RTSAN)
    add_executable(spatial_rtsan_self_test rtsan/RealtimeSanitizerSelfTest.cpp)
    target_include_directories(spatial_rtsan_self_test PRIVATE support)
    spatial_enable_realtime_sanitizer(spatial_rtsan_self_test)
    add_test(NAME "rtsan: an allocation on the audio thread is detected" COMMAND spatial_rtsan_self_test)
    set_tests_properties("rtsan: an allocation on the audio thread is detected" PROPERTIES
        WILL_FAIL TRUE
        ENVIRONMENT "RTSAN_OPTIONS=halt_on_error=1")
endif()

if(SPATIAL_BUILD_PLUGIN)
    juce_add_console_app(spatial_plugin_tests
        PRODUCT_NAME "Spatial Plugin Tests")
    target_sources(spatial_plugin_tests PRIVATE
        plugin/TestMain.cpp
        plugin/PluginProcessorTests.cpp
        plugin/PluginEditorTests.cpp)
    target_include_directories(spatial_plugin_tests PRIVATE support)
    target_link_libraries(spatial_plugin_tests PRIVATE spatial_plugin_code Catch2::Catch2)
    spatial_enable_realtime_sanitizer(spatial_plugin_tests)
    spatial_juce_warnings_as_errors(spatial_plugin_tests)

    # Tests tagged [gui] open a window. Without a display they call SKIP()
    # (tests/support/TestEnvironment.h) and ctest reports them as skipped.
    catch_discover_tests(spatial_plugin_tests
        DISCOVERY_MODE PRE_TEST
        TEST_PREFIX "plugin: "
        PROPERTIES ENVIRONMENT "RTSAN_OPTIONS=halt_on_error=1")
endif()
