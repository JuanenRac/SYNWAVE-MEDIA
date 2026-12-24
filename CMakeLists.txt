# =============================================================================
# SYNWAVE - CMakeLists.txt
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(synwave_media VERSION 0.0.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4 /WX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()

function(synwave_test name)
  add_executable(${name} tests/${name}.cpp)
  target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  add_test(NAME ${name} COMMAND ${name})
endfunction()

synwave_test(test_sample_buffer)
synwave_test(test_resampler)
synwave_test(test_resampler_config)
synwave_test(test_media_limits)
synwave_test(test_media_faults)
synwave_test(test_network_inputs)
synwave_test(test_mpx_power)
target_compile_definitions(test_resampler_config PRIVATE SYNWAVE_MEDIA_EXAMPLE_CONF="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/resampler.conf")

# The service (tools/synwave_mediad.cpp) and its tests; both process a good deal of audio, so they are optimised.
add_executable(synwave-mediad tools/synwave_mediad.cpp)
target_include_directories(synwave-mediad PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
synwave_test(test_service)
synwave_test(test_failover)
# The recorder (tools/synwave_recordd.cpp), a process of its own.
add_executable(synwave-recordd tools/synwave_recordd.cpp)
target_include_directories(synwave-recordd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
synwave_test(test_recorder)
# libopus and libFLAC are loaded when the recorder runs (include/synwave/audio_codec.hpp): none is needed to build.
target_link_libraries(synwave-recordd PRIVATE ${CMAKE_DL_LIBS})
target_link_libraries(test_recorder PRIVATE ${CMAKE_DL_LIBS})
add_test(NAME recordd_example
         COMMAND synwave-recordd --config "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/recordd.conf" --check)
add_test(NAME mediad_example
         COMMAND synwave-mediad --config "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/mediad.conf" --check)
# SRT input where the system has libsrt (MPL-2.0); without it the service says it has no SRT support.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(SRT IMPORTED_TARGET srt)
endif()
if(SRT_FOUND)
  foreach(target synwave-mediad test_service test_failover test_network_inputs)
    target_compile_definitions(${target} PRIVATE SYNWAVE_WITH_SRT)
    target_link_libraries(${target} PRIVATE PkgConfig::SRT)
  endforeach()
endif()

# The service against real programs of others (ffmpeg, icecast2) over the loopback address. Where they are missing the
# parts that need them are skipped, unless SYNWAVE_INTEROP_REQUIRED is set.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND AND NOT WIN32)
  add_test(NAME interop
           COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop.py" $<TARGET_FILE:synwave-mediad>)
  set_tests_properties(interop PROPERTIES TIMEOUT 240)
  # The recorder as it runs, its files read back by ffmpeg, also after it is killed.
  add_test(NAME recorder_interop
           COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/recorder_interop.py" $<TARGET_FILE:synwave-recordd>)
  set_tests_properties(recorder_interop PROPERTIES TIMEOUT 180)
endif()

if(NOT MSVC)
  target_compile_options(test_network_inputs PRIVATE -O2)
  target_compile_options(test_mpx_power PRIVATE -O2)
  target_compile_options(synwave-mediad PRIVATE -O2)
  target_compile_options(test_service PRIVATE -O2)
  target_compile_options(test_failover PRIVATE -O2)
  target_compile_options(synwave-recordd PRIVATE -O2)
  target_compile_options(test_recorder PRIVATE -O2)
endif()
if(WIN32)
  target_link_libraries(synwave-mediad PRIVATE ws2_32)
  target_link_libraries(test_service PRIVATE ws2_32)
  target_link_libraries(test_network_inputs PRIVATE ws2_32)
  target_link_libraries(test_failover PRIVATE ws2_32)
  target_link_libraries(synwave-recordd PRIVATE ws2_32)
  target_link_libraries(test_recorder PRIVATE ws2_32)
endif()
