# spatial_cli: offline verification tool (docs/architecture.md 1, 3.1).
# It depends on spatial_core and the embedded HRTF (spatial_hrtf_data) only,
# so it is built in every preset, core-only included.

find_package(Threads REQUIRED)

# The command line parsing and the JSON report, in a library so that the
# tests can link them.
add_library(spatial_cli_options STATIC src/CliOptions.cpp src/ReportJson.cpp)
target_include_directories(spatial_cli_options PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(spatial_cli_options PUBLIC spatial::core)
spatial_enable_strict_warnings(spatial_cli_options)

add_executable(spatial_cli src/main.cpp)
target_link_libraries(spatial_cli PRIVATE spatial_cli_options spatial::hrtf_data Threads::Threads)
spatial_enable_strict_warnings(spatial_cli)
