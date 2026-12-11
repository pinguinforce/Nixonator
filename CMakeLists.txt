cmake_minimum_required(VERSION 3.16)
project(Nixonator VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM REQUIRED gtkmm-3.0)

add_executable(nixonator
    src/main.cpp
    src/utils.cpp
    src/nixos.cpp
)

target_include_directories(nixonator PRIVATE ${GTKMM_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nixonator PRIVATE ${GTKMM_LIBRARIES})
target_compile_options(nixonator PRIVATE ${GTKMM_CFLAGS_OTHER} -Wall -Wextra -pedantic)

install(TARGETS nixonator RUNTIME DESTINATION bin)
