cmake_minimum_required(VERSION 3.5 FATAL_ERROR)
project(at-scale-debug C)

find_package (PkgConfig REQUIRED)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/sysroot/include)
pkg_check_modules (SAFEC REQUIRED libsafec)
# Define HAVE_C99 to include sprintf_s macro in safec library
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DHAVE_C99")
include_directories (${SAFEC_INCLUDE_DIRS})
include_directories (${ASD_DIR}/include)
link_directories (${SAFEC_LIBRARY_DIRS})
link_directories (${ASD_DIR}/target)

if(NOT BUILD_UT)
    if(DBUS_SUPPORT)
        set(SYSTEMD_LIBS "-lsystemd")
    else()
        set(SYSTEMD_LIBS "")
    endif()
    add_executable(asd asd_main.c ext_network.c authenticate.c
            session.c config.c ext_tcp.c auth_none.c ext_tls.c
            auth_pam.c asd_target_interface.c asd_server_api.c
            logging.c)
    target_link_libraries(asd ${SYSTEMD_LIBS} -lssl -lcrypto -lpam
                          asd_target ${SAFEC_LIBRARIES})
    install (TARGETS asd DESTINATION bin)

    # Copy pam-asd to etc/pam.d
    install (
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/pam-asd
        DESTINATION /etc/pam.d/
        RENAME asd
    )
endif(NOT BUILD_UT)

if(BUILD_UT)
    add_subdirectory(tests)
endif()
