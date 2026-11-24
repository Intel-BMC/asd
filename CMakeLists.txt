cmake_minimum_required(VERSION 3.5 FATAL_ERROR)
project(at-scale-debug C)

find_package (PkgConfig REQUIRED)
set(ASD_DIR ${PROJECT_SOURCE_DIR})

# Enable debug symbols and disable optimization for Debug builds
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -O0 -DDEBUG")
    message(STATUS "Debug build configuration enabled with symbols")
endif()

# Enable testing at root level when BUILD_UT is ON
# This allows CTest to discover tests from subdirectories
if(BUILD_UT)
    enable_testing()
endif()

# DBUS_SUPPORT is ON by default. Set -DDBUS_SUPPORT=OFF in the recipe's
# EXTRA_OECMAKE to build without dbus and without libsystemd (no sd-bus,
# no sd-journal). Platform config then comes from
# target/platform_local_config.h and the command line. Unit tests always
# build with dbus mocks and ignore this option.
option(DBUS_SUPPORT "Enable dbus/libsystemd integration" ON)
if(NOT DBUS_SUPPORT AND NOT BUILD_UT)
    message(STATUS "DBUS_SUPPORT is OFF: building without dbus/libsystemd")
else()
    add_definitions(-DASD_DBUS_SUPPORT)
endif()

add_subdirectory(jtag_test)
add_subdirectory(server)
add_subdirectory(target)
add_subdirectory(i3c_dbg_test)

# Only build the standalone ftdi_test tool against real libftdi when FTDI
# support is enabled. Unit test builds keep exercising it via mocks/wraps
# regardless, since BUILD_UT never links against real libftdi here.
if(BUILD_UT OR FTDI_SUPPORT)
    add_subdirectory(ftdi_test)
endif()
