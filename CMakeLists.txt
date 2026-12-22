# =============================================================================
# SYNWAVE - CMakeLists.txt
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(synwave_media VERSION 0.0.1 LANGUAGES CXX)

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
