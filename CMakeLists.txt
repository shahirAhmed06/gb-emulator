cmake_minimum_required(VERSION 3.16)
project(gameboy CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(gbcore STATIC
  core/cartridge.cpp
  core/timer.cpp
  core/serial.cpp
  core/joypad.cpp
  core/ppu.cpp
  core/apu.cpp
  core/cpu.cpp
  core/gb.cpp
  core/disasm.cpp
)
target_include_directories(gbcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(gbcore PRIVATE -Wall -Wextra)
endif()

add_executable(gb_test harness/main.cpp)
target_link_libraries(gb_test PRIVATE gbcore)
target_include_directories(gb_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
# Static-link the runtime on MinGW so the harness runs without MSYS2 DLLs on PATH.
if(MINGW)
  target_link_options(gb_test PRIVATE -static)
endif()

option(GB_FRONTEND "Build the SDL2 frontend" ON)
if(GB_FRONTEND)
  find_package(SDL2 CONFIG)
  if(SDL2_FOUND)
    add_executable(gb frontend/main.cpp)
    if(MINGW AND TARGET SDL2::SDL2-static)
      # Fully self-contained exe: static runtime + static SDL2
      target_link_libraries(gb PRIVATE mingw32 gbcore SDL2::SDL2main SDL2::SDL2-static)
      target_link_options(gb PRIVATE -static)
    else()
      target_link_libraries(gb PRIVATE gbcore SDL2::SDL2main SDL2::SDL2)
      if(MINGW)
        target_link_libraries(gb PRIVATE mingw32)
      endif()
    endif()
    if(WIN32)
      target_link_libraries(gb PRIVATE comdlg32)  # ROM-picker dialog
    endif()
  else()
    message(WARNING "SDL2 not found - frontend will not be built")
  endif()
endif()
