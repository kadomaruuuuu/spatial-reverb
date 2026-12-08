# spatial_core: the acoustic simulation library.
# It must not depend on JUCE; only the C++20 standard library is allowed
# (CLAUDE.md, docs/architecture.md). The core-only preset builds it without
# downloading JUCE to check this.

add_library(spatial_core STATIC
    src/AcousticAnalyzer.cpp
    src/AcousticExcitation.cpp
    src/AcousticImpedanceModel.cpp
    src/AcousticMaterial.cpp
    src/AcousticReceiver.cpp
    src/BandSplit.cpp
    src/CrossoverFrequencyEstimator.cpp
    src/FdtdBoundaryCondition.cpp
    src/FdtdGrid.cpp
    src/FdtdParallelSolver.cpp
    src/FdtdSliceRecorder.cpp
    src/FdtdSolver.cpp
    src/Fft.cpp
    src/Geometry.cpp
    src/Hrtf.cpp
    src/HybridIrCombiner.cpp
    src/ImageSourceEngine.cpp
    src/ImpulseResponseGenerator.cpp
    src/IrTimeFrame.cpp
    src/LateReverb.cpp
    src/Medium.cpp
    src/ModalAnalyzer.cpp
    src/Orientation.cpp
    src/RayTracingEngine.cpp
    src/Reflection.cpp
    src/ReflectionRenderer.cpp
    src/RoomModel.cpp
    src/SimulationCache.cpp
    src/SimulationScene.cpp
    src/SpinYieldBarrier.cpp
    src/Version.cpp
    src/WaveAcousticsEngine.cpp
    src/WaveField.cpp
    src/WaveFieldSlices.cpp
    src/WaveImpulseResponseGenerator.cpp
    src/WavWriter.cpp)
add_library(spatial::core ALIAS spatial_core)

target_include_directories(spatial_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(spatial_core PUBLIC cxx_std_20)
target_compile_definitions(spatial_core PRIVATE
    SPATIAL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    SPATIAL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    SPATIAL_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    SPATIAL_VERSION_STRING="${PROJECT_VERSION}")
set_target_properties(spatial_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The wave simulation's solver starts its own threads for each run
# (FdtdParallelSolver; owner's decision, 2026-12-07).
find_package(Threads REQUIRED)
target_link_libraries(spatial_core PUBLIC Threads::Threads)

spatial_enable_strict_warnings(spatial_core)
