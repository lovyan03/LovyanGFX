cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED EXTRA_COMPONENT_DIRS)
    set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../..")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(LovyanGFX-bmgr-lcd)
