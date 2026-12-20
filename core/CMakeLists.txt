cmake_minimum_required(VERSION 3.16)
project(core-modules)

if (NOT TARGET CoreBase)
    add_subdirectory(base)
endif()
add_subdirectory(runtime)
add_subdirectory(app)
