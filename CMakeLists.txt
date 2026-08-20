cmake_minimum_required(VERSION 3.24)

project(led_vdis_renderer VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "LED VDIS Renderer targets Windows 10/11 only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(vdis_core
  src/Core.cpp
)
target_include_directories(vdis_core PUBLIC src)
target_compile_features(vdis_core PUBLIC cxx_std_20)

add_executable(led-vdis-renderer
  src/main.cpp
  src/Renderer.cpp
  src/ViconSource.cpp
)
target_link_libraries(led-vdis-renderer PRIVATE
  vdis_core
  d3d11
  dxgi
  d3dcompiler
  windowscodecs
  ole32
  shell32
)
target_compile_definitions(led-vdis-renderer PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

if(MSVC)
  target_compile_options(vdis_core PRIVATE /W4 /permissive- /EHsc)
  target_compile_options(led-vdis-renderer PRIVATE /W4 /permissive- /EHsc)
endif()

# The Vicon integration is compiled only when a DataStream SDK root is supplied.
# The official installer normally places DataStreamClient.h, the import library,
# and the runtime DLL together below <root>/Win64.
set(VICON_DATASTREAM_SDK_DIR "" CACHE PATH "Root of the Vicon DataStream SDK")
if(VICON_DATASTREAM_SDK_DIR)
  find_path(VICON_DATASTREAM_INCLUDE_DIR
    NAMES DataStreamClient.h
    HINTS "${VICON_DATASTREAM_SDK_DIR}"
    PATH_SUFFIXES include Include CPP Win64 Win64/CPP
    NO_DEFAULT_PATH
  )
  find_library(VICON_DATASTREAM_LIBRARY
    NAMES ViconDataStreamSDK_CPP
    HINTS "${VICON_DATASTREAM_SDK_DIR}"
    PATH_SUFFIXES lib lib/x64 lib/Win64 Lib Lib/x64 Lib/Win64 Win64 Win64/CPP
    NO_DEFAULT_PATH
  )
  if(NOT VICON_DATASTREAM_INCLUDE_DIR OR NOT VICON_DATASTREAM_LIBRARY)
    message(FATAL_ERROR
      "Vicon SDK was requested but its header or import library was not found under: "
      "${VICON_DATASTREAM_SDK_DIR}")
  endif()
  target_compile_definitions(led-vdis-renderer PRIVATE LED_VDIS_HAS_VICON=1)
  target_include_directories(led-vdis-renderer PRIVATE "${VICON_DATASTREAM_INCLUDE_DIR}")
  target_link_libraries(led-vdis-renderer PRIVATE "${VICON_DATASTREAM_LIBRARY}")

  file(GLOB VICON_RUNTIME_DLLS
    "${VICON_DATASTREAM_SDK_DIR}/*.dll"
    "${VICON_DATASTREAM_SDK_DIR}/bin/*.dll"
    "${VICON_DATASTREAM_SDK_DIR}/bin/x64/*.dll"
    "${VICON_DATASTREAM_SDK_DIR}/bin/Win64/*.dll"
    "${VICON_DATASTREAM_SDK_DIR}/Win64/*.dll"
    "${VICON_DATASTREAM_SDK_DIR}/Win64/CPP/*.dll")
  foreach(VICON_DLL IN LISTS VICON_RUNTIME_DLLS)
    add_custom_command(TARGET led-vdis-renderer POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VICON_DLL}" "$<TARGET_FILE_DIR:led-vdis-renderer>")
  endforeach()
else()
  target_compile_definitions(led-vdis-renderer PRIVATE LED_VDIS_HAS_VICON=0)
  message(STATUS "Vicon SDK not configured; --simulate remains available.")
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(vdis-core-tests tests/core_tests.cpp)
  target_link_libraries(vdis-core-tests PRIVATE vdis_core)
  if(MSVC)
    target_compile_options(vdis-core-tests PRIVATE /W4 /permissive- /EHsc)
  endif()
  add_test(NAME vdis-core-tests COMMAND vdis-core-tests)
endif()
