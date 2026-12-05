cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME RS485_IO_RF_V2)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Link-time optimisation: about -22 KB flash at SPLC_LOG_LEVEL 3 (gcc 13.2.1 measurement, not run on
# a board yet). Needs the newlib stubs out of LTO: libc references _isatty/_fstat/... only from inside
# the archive, which LTO cannot see. -DMESHWF_LTO=OFF gives the previous build.
option(MESHWF_LTO "Build with -flto (smaller flash)" ON)
if(MESHWF_LTO)
    add_compile_options(-flto -ffat-lto-objects)
    add_link_options(-flto)
endif()

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

if(MESHWF_LTO)
    set_source_files_properties(Core/Src/syscalls.c Core/Src/sysmem.c PROPERTIES COMPILE_OPTIONS "-fno-lto")
endif()

# SynaptixSDK: SimplePLC + ST67W611 Wi-Fi + board glue. Split in modules
# (libs, components, services, ports, app); app/ attaches them to the executable.
add_subdirectory(SynaptixSDK)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)