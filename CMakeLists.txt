cmake_minimum_required(VERSION 3.20)
project(MachineMetrics VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MM_BUILD_TESTS "Build MachineMetrics unit tests" ON)
option(MM_BUILD_CLI "Build the mm-lab command-line executable" ON)
option(MM_BUILD_SHARED "Build the C ABI shared library (libmachinemetrics_c.so)" ON)

find_package(Threads REQUIRED)

add_library(machinemetrics STATIC
    src/device/device_analyzer.cpp
    src/metrics/cpu.cpp
    src/metrics/memory.cpp
    src/metrics/disk.cpp
    src/metrics/gpu.cpp
    src/metrics/power.cpp
    src/metrics/snapshot.cpp
    src/events/event_bus.cpp
    src/core/session.cpp
    src/isolation/analyzer.cpp
    src/isolation/comparator.cpp
    src/workload/http_probe.cpp
    src/workload/runner.cpp
    src/workload/spec_runner.cpp
    src/exporters/exporters.cpp
    src/c_api.cpp
)

set_target_properties(machinemetrics PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(MachineMetrics::machinemetrics ALIAS machinemetrics)

target_include_directories(machinemetrics
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(machinemetrics
    PUBLIC
        Threads::Threads
)

target_compile_options(machinemetrics
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
)

if(MM_BUILD_SHARED)
    add_library(machinemetrics_c SHARED
        src/c_api.cpp
    )
    target_link_libraries(machinemetrics_c PRIVATE machinemetrics)
    target_include_directories(machinemetrics_c
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )
    target_compile_options(machinemetrics_c PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(MM_BUILD_CLI)
    add_executable(mm-lab
        apps/mm_lab/main.cpp
    )
    target_link_libraries(mm-lab PRIVATE machinemetrics)
    target_compile_options(mm-lab PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(MM_BUILD_TESTS)
    enable_testing()

    add_executable(mm_unit_tests
        tests/test_main.cpp
        tests/test_core.cpp
        tests/test_device.cpp
        tests/test_metrics.cpp
        tests/test_events_and_lab.cpp
        tests/test_c_api.cpp
        tests/test_http_probe.cpp
        tests/test_comparator.cpp
        tests/test_spec_runner.cpp
    )
    target_link_libraries(mm_unit_tests PRIVATE machinemetrics)
    target_compile_options(mm_unit_tests PRIVATE -Wall -Wextra -Wpedantic)

    add_test(NAME machinemetrics_unit_tests COMMAND mm_unit_tests)
endif()
