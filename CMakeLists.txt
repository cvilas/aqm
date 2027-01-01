cmake_minimum_required(VERSION 4.3.0)
project(aqm LANGUAGES CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
  message(FATAL_ERROR "GCC 16 or later is required, for C++26 reflection and contracts")
endif()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

add_library(aqm_core STATIC src/i2c.cpp src/pressure.cpp src/sen66.cpp src/ups.cpp src/web_server.cpp)
target_include_directories(aqm_core PUBLIC src)
target_compile_options(aqm_core PUBLIC -freflection -fcontracts -Wall -Wextra -Wno-missing-field-initializers -Wpedantic -Wconversion)
# GCC keeps the default contract violation handler in libstdc++exp
target_link_libraries(aqm_core PUBLIC stdc++exp)
# The Pi's distribution may not ship the runtime library of a compiler this recent
target_link_options(aqm_core PUBLIC -static-libstdc++ -static-libgcc)
set_property(SOURCE src/web_server.cpp APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/src/index.html)

add_executable(aqm src/main.cpp)
target_link_libraries(aqm PRIVATE aqm_core)
install(TARGETS aqm)

enable_testing()
add_executable(aqm_tests tests/tests.cpp)
target_link_libraries(aqm_tests PRIVATE aqm_core)
add_test(NAME aqm_tests COMMAND aqm_tests)
