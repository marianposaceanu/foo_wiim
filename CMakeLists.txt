# Builds the portable core, its tests and wiimctl. The foobar2000 component itself is built
# with Xcode from component/ (see README.md and .github/workflows/ci.yml).
cmake_minimum_required(VERSION 3.16)
project(foo_wiim_core CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)

option(WIIM_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)
if(WIIM_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
add_compile_options(-Wall -Wextra)

add_library(wiim_core STATIC
  core/net.cpp core/http.cpp core/file_server.cpp core/upnp.cpp core/controller.cpp)
target_link_libraries(wiim_core PUBLIC Threads::Threads)

add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests wiim_core)

add_executable(wiimctl tools/wiimctl.cpp)
target_link_libraries(wiimctl wiim_core)

enable_testing()
add_test(NAME core_tests COMMAND core_tests)
