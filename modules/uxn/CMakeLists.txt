cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(solaros_native_uxn)

include(elf_loader)
project_elf(solaros_native_uxn)
