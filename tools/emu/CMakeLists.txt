cmake_minimum_required(VERSION 3.18)
project(emu CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Gui)
add_subdirectory(${CMAKE_SOURCE_DIR}/../../ui ui) # the real UI (entry), linked to librmanki_core.so
add_executable(fakeqtfb ${CMAKE_SOURCE_DIR}/../fakeqtfb/fakeqtfb.cpp)
target_include_directories(fakeqtfb PRIVATE ${CMAKE_SOURCE_DIR}/../../ui)
target_link_libraries(fakeqtfb PRIVATE Qt6::Gui)
