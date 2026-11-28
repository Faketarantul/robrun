cmake_minimum_required(VERSION 3.20)
project(nzl-studio LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(include)

# --- Portable core (Linux + Windows) ---
add_library(nzl_core STATIC
  src/common/math3d.cpp
  src/common/settings.cpp
)

# --- Tests (Linux) ---
enable_testing()
add_executable(test_math3d tests/test_math3d.cpp)
target_link_libraries(test_math3d PRIVATE nzl_core)
add_test(NAME math3d COMMAND test_math3d)

add_executable(test_settings tests/test_settings.cpp)
target_link_libraries(test_settings PRIVATE nzl_core)
add_test(NAME settings COMMAND test_settings)

# --- Windows-only targets ---
if(WIN32)
  # Overlay (external GDI, transparent click-through). Console subsystem:
  # int main() entry + printf status/gate messages are the visible runtime
  # channel (menu also shows gate state).
  add_executable(nzl_overlay
    src/overlay/main.cpp
    src/overlay/memory.cpp
    src/overlay/menu.cpp
  )
  target_link_libraries(nzl_overlay PRIVATE nzl_core winmm)
  target_compile_definitions(nzl_overlay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

  # Driver (WDK). Built separately with msbuild; listed here for reference.
  # add_library(nzl_driver SHARED src/driver/driver.c)
  # target_include_directories(nzl_driver PRIVATE ${WDK_INCLUDE})
endif()
