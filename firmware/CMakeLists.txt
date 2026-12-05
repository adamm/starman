# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# ESP-IDF runs `git describe --always --tags --dirty`, which can pick a tag
# reached through a merged branch. Follow only first parents instead. Using
# its git_describe() keeps the reconfigure-on-new-commit dependency.
git_describe(PROJECT_VER "${CMAKE_CURRENT_LIST_DIR}" --first-parent)

project(starman)
