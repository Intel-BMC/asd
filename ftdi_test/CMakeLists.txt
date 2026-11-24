cmake_minimum_required(VERSION 2.8.10 FATAL_ERROR)
project(at-scale-debug-ftdi-test C)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/sysroot/include)
pkg_check_modules (SAFEC REQUIRED libsafec)
# Define HAVE_C99 to include sprintf_s macro in safec library
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DHAVE_C99")
include_directories (${SAFEC_INCLUDE_DIRS})
include_directories (${ASD_DIR}/include)
include_directories (${ASD_DIR}/target)
link_directories (${SAFEC_LIBRARY_DIRS})

# Set APB_FREQ to EXTRA_OECMAKE on bb recipe to modify JTAG frequency
if(${APB_FREQ})
    add_definitions( -DAPB_FREQ=${APB_FREQ} )
endif(${APB_FREQ})

if(NOT BUILD_UT)
    pkg_check_modules(LIBFTDI REQUIRED libftdi1)
    include_directories(${LIBFTDI_INCLUDE_DIRS})
    set(FTDI_TEST_HANDLER ${ASD_DIR}/target/ftdi_handler.c)
    set(FTDI_TEST_JTAG_SOURCE "")
    if(FTDI_JTAG_STUB)
        set(FTDI_TEST_HANDLER ${ASD_DIR}/target/ftdi_handler_jtag_stub.c)
        set(FTDI_TEST_JTAG_SOURCE ${ASD_DIR}/target/jtag_handler.c)
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DHAVE_FTDI_JTAG_STUB")
    endif()
    add_executable(ftdi_test ftdi_test.c
            ${ASD_DIR}/target/mpsse.c
            ${ASD_DIR}/server/logging.c
            ${FTDI_TEST_HANDLER}
            ${FTDI_TEST_JTAG_SOURCE})
    target_link_libraries(ftdi_test -lm ${LIBFTDI_LIBRARIES} ${SAFEC_LIBRARIES})
    install (TARGETS ftdi_test DESTINATION bin)
endif(NOT BUILD_UT)
