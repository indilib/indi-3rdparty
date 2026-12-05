cmake_minimum_required(VERSION 3.16)
PROJECT(indi_playerone CXX C)

LIST(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake_modules/")
LIST(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake_modules/")
include(GNUInstallDirs)

find_package(PLAYERONE REQUIRED)
find_package(CFITSIO REQUIRED)
find_package(INDI REQUIRED)
find_package(ZLIB REQUIRED)
find_package(USB1 REQUIRED)
find_package(Threads REQUIRED)

set(PLAYERONE_VERSION_MAJOR 1)
set(PLAYERONE_VERSION_MINOR 29)

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/config.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config.h )
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/indi_playerone.xml.cmake ${CMAKE_CURRENT_BINARY_DIR}/indi_playerone.xml)

include_directories( ${CMAKE_CURRENT_BINARY_DIR})
include_directories( ${CMAKE_CURRENT_SOURCE_DIR})
include_directories( ${INDI_INCLUDE_DIR})
include_directories( ${PLAYERONE_INCLUDE_DIR})
include_directories( ${CFITSIO_INCLUDE_DIR})

include(CMakeCommon)

########### indi_playerone_ccd ###########
set(indi_playerone_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/playerone_base.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/playerone_ccd.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/playerone_ccd_hotplug_handler.cpp
   )

add_executable(indi_playerone_ccd ${indi_playerone_SRCS})
target_link_libraries(indi_playerone_ccd ${INDI_LIBRARIES} ${CFITSIO_LIBRARIES} ${PLAYERONE_LIBRARIES} ${USB1_LIBRARIES} ${ZLIB_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})

########### indi_playerone_single_ccd ###########
set(indi_playerone_single_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/playerone_base.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/playerone_single_ccd.cpp
   )

add_executable(indi_playerone_single_ccd ${indi_playerone_single_SRCS})
target_link_libraries(indi_playerone_single_ccd ${INDI_LIBRARIES} ${CFITSIO_LIBRARIES} ${PLAYERONE_LIBRARIES} ${USB1_LIBRARIES} ${ZLIB_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})

########### indi_playerone_wheel ###########
add_executable(indi_playerone_wheel
    ${CMAKE_CURRENT_SOURCE_DIR}/playerone_wheel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/playerone_wheel_hotplug_handler.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(indi_playerone_wheel ${INDI_LIBRARIES} ${PLAYERONE_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(indi_playerone_wheel ${INDI_LIBRARIES} ${PLAYERONE_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

if(INDI_BUILD_UNITTESTS)
    enable_testing()
    add_executable(playerone_camera_unit_test
        ${CMAKE_CURRENT_SOURCE_DIR}/playerone_camera_unit_test.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/playerone_base.cpp)
    target_link_libraries(playerone_camera_unit_test ${INDI_LIBRARIES} ${CFITSIO_LIBRARIES} ${ZLIB_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
    add_test(NAME playerone_camera_unit_test COMMAND playerone_camera_unit_test)
    foreach(scenario reverse repeat start-failure stop-failure reverse-stop-failure start-and-stop-failure disconnect-stop-failure)
        add_test(NAME playerone_camera_guide_${scenario} COMMAND playerone_camera_unit_test ${scenario})
    endforeach()
    add_test(NAME playerone_camera_blink_abort COMMAND playerone_camera_unit_test blink-abort)
    add_test(NAME playerone_camera_exposure_setup_abort COMMAND playerone_camera_unit_test exposure-setup-abort)
    add_test(NAME playerone_camera_exposure_read_abort COMMAND playerone_camera_unit_test exposure-read-abort)
    add_test(NAME playerone_camera_exposure_success COMMAND playerone_camera_unit_test exposure-success)
    foreach(scenario setting start ready read)
        add_test(NAME playerone_camera_exposure_${scenario}_failure
            COMMAND playerone_camera_unit_test exposure-${scenario}-failure)
    endforeach()
    add_test(NAME playerone_camera_exposure_timeout COMMAND playerone_camera_unit_test exposure-timeout)
    add_test(NAME playerone_camera_exposure_stale_failure COMMAND playerone_camera_unit_test exposure-stale-failure)
    add_test(NAME playerone_camera_power_config COMMAND playerone_camera_unit_test power-config)
    add_test(NAME playerone_camera_power_config_on COMMAND playerone_camera_unit_test power-config-on)
    add_test(NAME playerone_camera_worker_timeout COMMAND playerone_camera_unit_test worker-timeout)
    add_test(NAME playerone_camera_worker_disconnect COMMAND playerone_camera_unit_test worker-disconnect)
    add_test(NAME playerone_camera_worker_abort COMMAND playerone_camera_unit_test worker-abort)
    add_test(NAME playerone_camera_worker_stream_failure COMMAND playerone_camera_unit_test worker-stream-failure)
    add_test(NAME playerone_camera_worker_stream_stop_failure COMMAND playerone_camera_unit_test worker-stream-stop-failure)

    add_executable(playerone_wheel_unit_test
        ${CMAKE_CURRENT_SOURCE_DIR}/playerone_wheel_unit_test.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/playerone_wheel.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/playerone_wheel_hotplug_handler.cpp)
    target_compile_definitions(playerone_wheel_unit_test PRIVATE PLAYERONE_WHEEL_DISABLE_LOADER)
    target_link_libraries(playerone_wheel_unit_test ${INDI_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
    add_test(NAME playerone_wheel_unit_test COMMAND playerone_wheel_unit_test)
    add_test(NAME playerone_wheel_startup_ready_test COMMAND playerone_wheel_unit_test ready)
    add_test(NAME playerone_wheel_startup_timeout_test COMMAND playerone_wheel_unit_test timeout)
    add_test(NAME playerone_wheel_hotplug_test COMMAND playerone_wheel_unit_test hotplug)
endif()

########### playerone_camera_test ###########
add_executable(playerone_camera_test ${CMAKE_CURRENT_SOURCE_DIR}/playerone_camera_test.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(playerone_camera_test ${PLAYERONE_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(playerone_camera_test ${PLAYERONE_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### playerone_camera_bench ###########
add_executable(playerone_camera_bench ${CMAKE_CURRENT_SOURCE_DIR}/playerone_camera_bench.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(playerone_camera_bench ${PLAYERONE_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(playerone_camera_bench ${PLAYERONE_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

#####################################

if (CMAKE_SYSTEM_NAME MATCHES "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm*")
target_link_libraries(indi_playerone_ccd rt)
target_link_libraries(indi_playerone_single_ccd rt)
target_link_libraries(indi_playerone_wheel rt)
target_link_libraries(playerone_camera_test rt)
target_link_libraries(playerone_camera_bench rt)
endif (CMAKE_SYSTEM_NAME MATCHES "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm*")

install(TARGETS indi_playerone_ccd RUNTIME DESTINATION bin)
install(TARGETS indi_playerone_single_ccd RUNTIME DESTINATION bin)
install(TARGETS indi_playerone_wheel RUNTIME DESTINATION bin)
install(TARGETS playerone_camera_test RUNTIME DESTINATION bin)
install(TARGETS playerone_camera_bench RUNTIME DESTINATION bin)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/indi_playerone.xml DESTINATION ${INDI_DATA_DIR})
