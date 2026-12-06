find_package(GTest REQUIRED)
include_directories(${GTEST_INCLUDE_DIRS})

# Stands in for libsbig: a shared library whose fopen()/open() calls must reach the driver's
# interposed versions.
add_library(sbig_fpga_probe SHARED fpga_probe.c)

add_executable(test-sbig-fpga test_sbig_fpga.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../sbig_fpga.cpp)
target_include_directories(test-sbig-fpga PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(test-sbig-fpga sbig_fpga_probe ${GTEST_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT} ${CMAKE_DL_LIBS})
add_test(NAME test-sbig-fpga COMMAND test-sbig-fpga)

# The driver sources linked against a fake libsbig defined in the test, not against libsbig.
add_executable(test-sbig-readout test_sbig_readout.cpp ${sbigccd_SRCS})
target_link_libraries(test-sbig-readout ${INDI_LIBRARIES} ${CFITSIO_LIBRARIES} ${M_LIB} ${ZLIB_LIBRARY}
    ${USB1_LIBRARIES} ${GTEST_LIBRARIES} ${CMAKE_THREAD_LIBS_INIT} ${CMAKE_DL_LIBS})
add_test(NAME test-sbig-readout COMMAND test-sbig-readout)
