cmake_minimum_required(VERSION 3.20)
project(NFSControllerFix LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # static CRT: single exe

add_executable(NFS-Controller-Fix WIN32
  src/ui.cpp src/core.cpp src/toast.cpp src/sound.cpp src/app.rc)
target_compile_definitions(NFS-Controller-Fix PRIVATE UNICODE _UNICODE)
target_link_libraries(NFS-Controller-Fix PRIVATE gdiplus dwmapi shell32 advapi32 user32 gdi32)
if(MSVC)
  target_compile_options(NFS-Controller-Fix PRIVATE /utf-8 /W3)
  target_link_options(NFS-Controller-Fix PRIVATE /MANIFEST:NO)  # manifest comes from app.rc
endif()
