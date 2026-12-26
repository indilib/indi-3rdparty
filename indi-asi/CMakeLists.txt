cmake_minimum_required(VERSION 3.16)
PROJECT(indi_asi CXX C)

LIST(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake_modules/")
LIST(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake_modules/")
include(GNUInstallDirs)

find_package(ASI REQUIRED)
find_package(CFITSIO REQUIRED)
find_package(INDI REQUIRED)
find_package(ZLIB REQUIRED)
find_package(USB1 REQUIRED)
find_package(Threads REQUIRED)

if(INDI_HIDAPILIB)
    set(HIDAPILIB "")
    message(STATUS "Using indi bundled hid library")
else(INDI_HIDAPILIB)
    # We need to explicitly link against libhidapi-libusb, as the ASI driver
    # libraries are linked statically against libhidapi-hidraw, which is the
    # wrong backend in our case. The hidapi library must be linked prior to
    # the ASI libraries to get priority during symbol resolution.
    find_package(hidapi REQUIRED)
    add_definitions(-D_USE_SYSTEM_HIDAPILIB)
    set(HIDAPILIB -Wl,--push-state,--no-as-needed hidapi::libusb -Wl,--pop-state)
    message(STATUS "Using system provided hid library")
endif(INDI_HIDAPILIB)

set(ASI_VERSION_MAJOR 2)
set(ASI_VERSION_MINOR 9)

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/config.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config.h )
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/indi_asi.xml.cmake ${CMAKE_CURRENT_BINARY_DIR}/indi_asi.xml)

include_directories( ${CMAKE_CURRENT_BINARY_DIR})
include_directories( ${CMAKE_CURRENT_SOURCE_DIR})
include_directories( ${INDI_INCLUDE_DIR})
include_directories( ${ASI_INCLUDE_DIR})
include_directories( ${CFITSIO_INCLUDE_DIR})

include(CMakeCommon)

########### indi_asi_ccd ###########
set(indi_asi_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_base.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_ccd.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_ccd_hotplug_handler.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/usb_utils.cpp
   )

add_executable(indi_asi_ccd ${indi_asi_SRCS})
target_link_libraries(indi_asi_ccd ${INDI_LIBRARIES} ${HIDAPILIB} ${CFITSIO_LIBRARIES} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${ZLIB_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})

########### indi_asi_single_ccd ###########
set(indi_asi_single_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_base.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_single_ccd.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/usb_utils.cpp
   )

add_executable(indi_asi_single_ccd ${indi_asi_single_SRCS})
target_link_libraries(indi_asi_single_ccd ${INDI_LIBRARIES} ${HIDAPILIB} ${CFITSIO_LIBRARIES} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${ZLIB_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})

########### indi_asi_wheel ###########
set(indi_asi_wheel_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_wheel.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_wheel_hotplug_handler.cpp
   )

add_executable(indi_asi_wheel ${indi_asi_wheel_SRCS})
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(indi_asi_wheel ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(indi_asi_wheel ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### indi_asi_st4 ###########
# USB2ST4Conv is not available for MacOS arm64
if(NOT (APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"))
add_executable(indi_asi_st4 ${CMAKE_CURRENT_SOURCE_DIR}/asi_st4.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(indi_asi_st4 ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(indi_asi_st4 ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()
endif()

########### indi_asi_focuser ###########
set(indi_asi_focuser_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_focuser.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_focuser_hotplug_handler.cpp
   )

add_executable(indi_asi_focuser ${indi_asi_focuser_SRCS})
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(indi_asi_focuser ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(indi_asi_focuser ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### indi_asi_rotator ###########
set(indi_asi_rotator_SRCS
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_rotator.cpp
   ${CMAKE_CURRENT_SOURCE_DIR}/asi_rotator_hotplug_handler.cpp
   )

add_executable(indi_asi_rotator ${indi_asi_rotator_SRCS})
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(indi_asi_rotator ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${LIBUSB_LIBRARIES})
ELSE()
target_link_libraries(indi_asi_rotator ${INDI_LIBRARIES} ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### asi_camera_test ###########
add_executable(asi_camera_test ${CMAKE_CURRENT_SOURCE_DIR}/asi_camera_test.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(asi_camera_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES})
ELSE()
target_link_libraries(asi_camera_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### asi_multi_camera_test ###########
add_executable(asi_multi_camera_test ${CMAKE_CURRENT_SOURCE_DIR}/asi_multi_camera_test.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(asi_multi_camera_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES})
ELSE()
target_link_libraries(asi_multi_camera_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### asi_camera_bench ###########
add_executable(asi_camera_bench ${CMAKE_CURRENT_SOURCE_DIR}/asi_camera_bench.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(asi_camera_bench ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES})
ELSE()
target_link_libraries(asi_camera_bench ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

########### asi_wheel_test ###########
add_executable(asi_wheel_test ${CMAKE_CURRENT_SOURCE_DIR}/asi_wheel_test.cpp)
IF (APPLE)
set(CMAKE_EXE_LINKER_FLAGS "-framework IOKit -framework CoreFoundation")
target_link_libraries(asi_wheel_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES})
ELSE()
target_link_libraries(asi_wheel_test ${HIDAPILIB} ${ASI_LIBRARIES} ${USB1_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
ENDIF()

#####################################

if (CMAKE_SYSTEM_NAME MATCHES "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm*")
target_link_libraries(indi_asi_ccd rt)
target_link_libraries(indi_asi_single_ccd rt)
target_link_libraries(indi_asi_wheel rt)
if(NOT (APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"))
target_link_libraries(indi_asi_st4 rt)
endif()
target_link_libraries(indi_asi_focuser rt)
target_link_libraries(indi_asi_rotator rt)
target_link_libraries(asi_camera_test rt)
target_link_libraries(asi_multi_camera_test rt)
target_link_libraries(asi_camera_bench rt)
target_link_libraries(asi_wheel_test rt)
endif (CMAKE_SYSTEM_NAME MATCHES "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm*")

install(TARGETS indi_asi_ccd RUNTIME DESTINATION bin)
install(TARGETS indi_asi_single_ccd RUNTIME DESTINATION bin)
install(TARGETS indi_asi_wheel RUNTIME DESTINATION bin)
if(NOT (APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"))
  install(TARGETS indi_asi_st4 RUNTIME DESTINATION bin)
endif()
install(TARGETS indi_asi_focuser RUNTIME DESTINATION bin)
install(TARGETS indi_asi_rotator RUNTIME DESTINATION bin)
install(TARGETS asi_camera_test RUNTIME DESTINATION bin)
install(TARGETS asi_multi_camera_test RUNTIME DESTINATION bin)
install(TARGETS asi_camera_bench RUNTIME DESTINATION bin)
install(TARGETS asi_wheel_test RUNTIME DESTINATION bin)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/indi_asi.xml DESTINATION ${INDI_DATA_DIR})

if(INDI_BUILD_UNITTESTS)
    enable_testing()
    add_executable(test_asi_cooler_power tests/test_cooler_power.cpp)
    add_test(NAME asi_cooler_power COMMAND test_asi_cooler_power)

    # Built with a fake EAF library instead of ${ASI_LIBRARIES}
    add_executable(test_asi_focuser_retarget tests/test_focuser_retarget.cpp ${indi_asi_focuser_SRCS})
    target_link_libraries(test_asi_focuser_retarget ${INDI_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT})
    add_test(NAME asi_focuser_retarget COMMAND test_asi_focuser_retarget)
    set_tests_properties(asi_focuser_retarget PROPERTIES DISABLED TRUE)
endif()
