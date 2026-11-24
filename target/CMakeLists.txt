cmake_minimum_required(VERSION 3.5 FATAL_ERROR)
project(at-scale-debug-target C)

find_package (PkgConfig REQUIRED)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/sysroot/include)
pkg_check_modules (SAFEC REQUIRED libsafec)
# Define HAVE_C99 to include sprintf_s macro in safec library
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DHAVE_C99")
include_directories (${SAFEC_INCLUDE_DIRS})
include_directories (${ASD_DIR}/include)

if (EXISTS ${ASD_DIR}/../kernel-source/include/uapi/linux/jtag.h)
    include_directories(BEFORE ${ASD_DIR}/../kernel-source/include/uapi)
endif()

# Set APB_FREQ to EXTRA_OECMAKE on bb recipe to modify JTAG frequency
if(${APB_FREQ})
    add_definitions( -DAPB_FREQ=${APB_FREQ} )
endif(${APB_FREQ})

# Set I2C_STUB and/or I3C_STUB to EXTRA_OECMAKE on bb recipe to remove
# i2c/i3c features and dependencies respectively.
set(I2C_MSG_BUILDER "i2c_msg_builder.c")
set(I2C_HANDLER "i2c_handler.c")
set(I3C_HANDLER "i3c_handler.c")
set(SPP_HANDLER "spp_handler.c" "i3c_debug_handler.c")

if(${I2C_STUB})
    if(${I3C_STUB})
        set(I2C_MSG_BUILDER "i2c_msg_builder_stub.c")
    endif(${I3C_STUB})
endif(${I2C_STUB})

if(${I2C_STUB})
    set(I2C_HANDLER "i2c_handler_stub.c")
endif(${I2C_STUB})

if(${I3C_STUB})
    set(I3C_HANDLER "i3c_handler_stub.c")
endif(${I3C_STUB})

if(${SPP_STUB})
    set(SPP_HANDLER "spp_handler_stub.c")
endif(${SPP_STUB})

# FTDI/USB-JTAG support requires libftdi1 in the recipe's DEPENDS and
# -DFTDI_SUPPORT=ON in EXTRA_OECMAKE. Runtime selection remains controlled by
# per-chain config. Set FTDI_JTAG_STUB to forward FTDI operations to the
# platform JTAG driver instead of real FTDI hardware.
#
# Platforms whose recipe has not been updated with the libftdi1 DEPENDS yet
# leave FTDI_SUPPORT unset (defaults to OFF): libftdi is never looked up and a
# disabled handler is linked instead, so the build still succeeds and ASD
# still starts, it just returns an error if an FTDI/USB-JTAG chain is used.
option(FTDI_SUPPORT "Enable FTDI/USB-JTAG support (requires libftdi1)" OFF)

if(FTDI_SUPPORT)
    pkg_check_modules(LIBFTDI REQUIRED libftdi1)
    include_directories(${LIBFTDI_INCLUDE_DIRS})
    set(FTDI_HANDLER "ftdi_handler.c")
    if(FTDI_JTAG_STUB)
        set(FTDI_HANDLER "ftdi_handler_jtag_stub.c")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DHAVE_FTDI_JTAG_STUB")
    endif()
    set(FTDI_SOURCES ${FTDI_HANDLER} "mpsse.c" "ftdi_gpio.c")
    set(FTDI_LIBS ${LIBFTDI_LIBRARIES})
else()
    message(STATUS "FTDI_SUPPORT is OFF: building without libftdi")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DFTDI_DISABLED")
    set(FTDI_SOURCES "ftdi_handler.c" "ftdi_gpio.c")
    set(FTDI_LIBS "")
endif()

# DBUS_SUPPORT=OFF (top level option) links the dbus stub and drops
# libsystemd.
if(DBUS_SUPPORT)
    set(DBUS_HELPER "dbus_helper.c")
    set(DBUS_LIBS "-lsystemd")
else()
    set(DBUS_HELPER "dbus_helper_stub.c")
    set(DBUS_LIBS "")
endif()

if(NOT BUILD_UT)
    add_library(asd_target STATIC asd_msg.c jtag_handler.c
            target_handler.c ${I2C_MSG_BUILDER} ${I2C_HANDLER}
            ${I3C_HANDLER} gpio.c ${DBUS_HELPER} vprobe_handler.c
            ${SPP_HANDLER} asd_target_api.c asd_server_interface.c
            ${FTDI_SOURCES})
    target_link_libraries(asd_target -lm ${DBUS_LIBS} -lgpiod ${FTDI_LIBS})
endif(NOT BUILD_UT)

if(BUILD_UT)
    add_subdirectory(tests)
endif()
