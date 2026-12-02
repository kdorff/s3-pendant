cmake_minimum_required(VERSION 3.16)

# Register top-level board/ BSP as an ESP-IDF component
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/board")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(s3_pendant)
