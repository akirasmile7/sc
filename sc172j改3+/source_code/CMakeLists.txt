cmake_minimum_required(VERSION 2.8)

set(CMAKE_LEGACY_CYGWIN_WIN32 0) # Remove when CMake >= 2.8.4 is required

project(sc)

find_package(OpenMP)
if (OPENMP_FOUND) 
    set (CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${OpenMP_CXX_FLAGS}")
endif ()

add_executable(sc main.cpp sca.cpp cipher.c)

add_definitions(-DHAVE_SYS_STAT_H -DHAVE_UNISTD_H)

INCLUDE(FindPCSCLite.cmake)
if (PCSC-LITE_FOUND)
	include_directories(${PCSCLITE_INCLUDE_DIR})
	target_link_libraries(sc ${PCSCLITE_LIBRARY})
else ()
	target_link_libraries(sc winscard)
endif ()
