cmake_minimum_required(VERSION 3.22)
project(TabProof VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_executable(tabproof tabproof.cpp
  C:/temp/GitHub/fm1-laboratory/plugin/src/Fm1Layout.cpp
  C:/temp/GitHub/fm1-laboratory/plugin/src/Fm1ParameterDirectory.cpp
  C:/temp/GitHub/fm1-laboratory/plugin/src/Fm1Protocol.cpp
  C:/temp/GitHub/fm1-laboratory/plugin/src/Fm1Telemetry.cpp)
target_include_directories(tabproof PRIVATE C:/temp/GitHub/fm1-laboratory/plugin/src)
