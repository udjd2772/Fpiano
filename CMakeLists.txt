cmake_minimum_required(VERSION 3.24)
project(SampleFreeInstrument VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(SFIM_BUILD_APP "Build the JUCE Standalone application and VST3 plugin" ON)
option(SFIM_BUILD_TESTS "Build tests and benchmark" ON)
option(SFIM_ENABLE_AVX2 "Build the AVX2 kernel (selected at runtime)" ON)
option(SFIM_ASAN "Enable AddressSanitizer" OFF)
option(SFIM_ENABLE_OPUS "Decode Ogg Opus sample libraries (downloads ogg, opus, opusfile)" ON)

if(SFIM_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address /Zi)
        add_link_options(/INCREMENTAL:NO)
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

# ---- framework-independent core (engines, profiles, presets) -----------------
add_library(sfim_core STATIC
    src/Core/Json.cpp
    src/Core/RealtimePool.cpp
    src/Profiles/InstrumentProfile.cpp
    src/Profiles/DesignedInstruments.cpp
    src/DSP/PartialKernelScalar.cpp
    src/VoiceManager/Voice.cpp
    src/SynthesisEngine/Engine.cpp
    src/MeasurementEngine/AudioFile.cpp
    src/MeasurementEngine/OpusLoader.cpp
    src/MeasurementEngine/NcwLoader.cpp
    src/MeasurementEngine/Kontakt.cpp
    src/MeasurementEngine/Mapping.cpp
    src/MeasurementEngine/Spectral.cpp
    src/MeasurementEngine/Analyzer.cpp
    src/MeasurementEngine/Calibration.cpp
    src/MeasurementEngine/InstrumentDataset.cpp
    src/MeasurementEngine/SoundboardImpact.cpp
    src/MeasurementEngine/TakeAlignment.cpp
    src/MeasurementEngine/MeasurementJob.cpp
    src/Presets/PresetLibrary.cpp
    src/Validation/Resynthesis.cpp)
target_include_directories(sfim_core PUBLIC src)
find_package(Threads REQUIRED)
target_link_libraries(sfim_core PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(sfim_core PUBLIC avrt)
    target_compile_definitions(sfim_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
    target_compile_options(sfim_core PRIVATE /W4 /permissive- /utf-8 /wd4324)
else()
    target_compile_options(sfim_core PRIVATE -Wall -Wextra)
endif()

include(cmake/Zlib.cmake)
target_link_libraries(sfim_core PRIVATE sfim_zlib)

if(SFIM_ENABLE_OPUS)
    include(cmake/Codecs.cmake)
    target_link_libraries(sfim_core PRIVATE sfim_opusfile)
    target_compile_definitions(sfim_core PRIVATE SFIM_HAVE_OPUS=1)
endif()

if(SFIM_ENABLE_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|AMD64|x64)")
    target_sources(sfim_core PRIVATE src/DSP/PartialKernelAvx2.cpp)
    target_compile_definitions(sfim_core PRIVATE SFIM_HAVE_AVX2_TU)
    if(MSVC)
        set_source_files_properties(src/DSP/PartialKernelAvx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(src/DSP/PartialKernelAvx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
    endif()
endif()

if(SFIM_BUILD_TESTS)
    enable_testing()
    add_executable(sfim_tests
        tests/TestMain.cpp
        tests/Unit/CoreTests.cpp
        tests/Unit/RegressionTests.cpp
        tests/Unit/KontaktTests.cpp
        tests/DSP/DspTests.cpp
        tests/Synthesis/SynthesisTests.cpp
        tests/Measurement/MeasurementTests.cpp
        tests/Integration/PipelineTests.cpp)
    target_include_directories(sfim_tests PRIVATE tests)
    target_compile_definitions(sfim_tests PRIVATE SFIM_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    if(SFIM_ENABLE_OPUS)
        target_compile_definitions(sfim_tests PRIVATE SFIM_HAVE_OPUS=1)
    endif()
    target_link_libraries(sfim_tests PRIVATE sfim_core sfim_zlib)
    if(MSVC)
        target_compile_options(sfim_tests PRIVATE /utf-8 /bigobj)
    endif()
    foreach(suite Unit Regression DSP Synthesis Measurement Integration Kontakt)
        add_test(NAME ${suite} COMMAND sfim_tests ${suite})
        set_tests_properties(${suite} PROPERTIES TIMEOUT 3600)
    endforeach()
    add_executable(sfim_benchmark tests/Performance/Benchmark.cpp)
    target_link_libraries(sfim_benchmark PRIVATE sfim_core)
    add_test(NAME PerformanceSmoke COMMAND sfim_benchmark --quick)
    set_tests_properties(PerformanceSmoke PROPERTIES TIMEOUT 3600)
    add_executable(sfim_measure_benchmark tests/Performance/MeasurementBenchmark.cpp)
    target_link_libraries(sfim_measure_benchmark PRIVATE sfim_core)
    add_executable(sfim_calibration_benchmark tests/Performance/CalibrationBenchmark.cpp)
    target_include_directories(sfim_calibration_benchmark PRIVATE tests)
    target_link_libraries(sfim_calibration_benchmark PRIVATE sfim_core)
    add_executable(sfim_stage12_smoke tests/Stage12Smoke.cpp)
    target_link_libraries(sfim_stage12_smoke PRIVATE sfim_core)
    add_test(NAME Stage12CoreSmoke COMMAND sfim_stage12_smoke)
    add_executable(sfim_stage13_smoke tests/Stage13Smoke.cpp)
    target_link_libraries(sfim_stage13_smoke PRIVATE sfim_core)
    add_test(NAME Stage13CoreSmoke COMMAND sfim_stage13_smoke)
    add_executable(sfim_stage14_smoke tests/Stage14Smoke.cpp)
    target_link_libraries(sfim_stage14_smoke PRIVATE sfim_core)
    add_test(NAME Stage14CoreSmoke COMMAND sfim_stage14_smoke)
    add_executable(sfim_stage15_smoke tests/Stage15Smoke.cpp)
    target_link_libraries(sfim_stage15_smoke PRIVATE sfim_core)
    add_test(NAME Stage15CoreSmoke COMMAND sfim_stage15_smoke)
    add_executable(sfim_bridge_mobility_benchmark tests/Performance/BridgeMobilityBenchmark.cpp)
    target_link_libraries(sfim_bridge_mobility_benchmark PRIVATE sfim_core)
    add_test(NAME BridgeMobilityPerformanceSmoke COMMAND sfim_bridge_mobility_benchmark)
    set_tests_properties(BridgeMobilityPerformanceSmoke PROPERTIES TIMEOUT 120)
    add_executable(sfim_stage16_smoke tests/Stage16Smoke.cpp)
    target_link_libraries(sfim_stage16_smoke PRIVATE sfim_core)
    add_test(NAME Stage16CoreSmoke COMMAND sfim_stage16_smoke)
    add_executable(sfim_multiport_bridge_benchmark tests/Performance/MultiPortBridgeBenchmark.cpp)
    target_link_libraries(sfim_multiport_bridge_benchmark PRIVATE sfim_core)
    add_test(NAME MultiPortBridgePerformanceSmoke COMMAND sfim_multiport_bridge_benchmark)
    set_tests_properties(MultiPortBridgePerformanceSmoke PROPERTIES TIMEOUT 120)
    add_executable(sfim_stage17_smoke tests/Stage17Smoke.cpp)
    target_link_libraries(sfim_stage17_smoke PRIVATE sfim_core)
    add_test(NAME Stage17CoupledPlaybackSmoke COMMAND sfim_stage17_smoke)
    set_tests_properties(Stage17CoupledPlaybackSmoke PROPERTIES TIMEOUT 120)
    add_executable(sfim_stage17_coupled_benchmark tests/Performance/Stage17CoupledPlaybackBenchmark.cpp)
    target_link_libraries(sfim_stage17_coupled_benchmark PRIVATE sfim_core)
endif()

if(SFIM_BUILD_APP)
    include(cmake/Application.cmake)
endif()
