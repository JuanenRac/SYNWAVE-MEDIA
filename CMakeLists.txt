# =============================================================================
# SYNWAVE - CMakeLists.txt
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(synwave_media VERSION 0.0.2 LANGUAGES CXX)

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
target_compile_definitions(test_resampler_config PRIVATE SYNWAVE_MEDIA_EXAMPLE_CONF="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/resampler.conf")

# The service (tools/synwave_mediad.cpp) and its tests; both process a good deal of audio, so they are optimised.
add_executable(synwave-mediad tools/synwave_mediad.cpp)
target_include_directories(synwave-mediad PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
synwave_test(test_service)
add_test(NAME mediad_example
         COMMAND synwave-mediad --config "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/mediad.conf" --check)
if(NOT MSVC)
  target_compile_options(synwave-mediad PRIVATE -O2)
  target_compile_options(test_service PRIVATE -O2)
endif()
if(WIN32)
  target_link_libraries(synwave-mediad PRIVATE ws2_32)
  target_link_libraries(test_service PRIVATE ws2_32)
endif()
