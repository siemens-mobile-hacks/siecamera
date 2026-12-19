# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)
project(siecamera C)

set(SIECAMERA_SOURCES src/siecamera_cif.c src/siecamera_sensor.c src/siecamera_frame.c src/siecamera_jpeg.c
	src/siecamera_bmp.c src/siecamera_mp4.c src/siecamera_dct.c src/siecamera_m4v.c)
add_library(siecamera STATIC ${SIECAMERA_SOURCES})
target_include_directories(siecamera PUBLIC include)
set_target_properties(siecamera PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(siecamera PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Werror)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
	enable_testing()
	set(SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all)
	add_executable(test_siecamera tests/test_siecamera.c ${SIECAMERA_SOURCES})
	target_include_directories(test_siecamera PRIVATE include)
	set_target_properties(test_siecamera PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
	target_compile_options(test_siecamera PRIVATE -g -O1 -Wall -Wextra -Wpedantic -Wshadow -Werror
		-UNDEBUG ${SANITIZE})
	target_link_options(test_siecamera PRIVATE ${SANITIZE})
	set(JPEGS "${CMAKE_CURRENT_BINARY_DIR}/jpeg")
	file(MAKE_DIRECTORY "${JPEGS}")
	add_test(NAME siecamera COMMAND test_siecamera "${JPEGS}")
	find_package(Python3 COMPONENTS Interpreter)
	if(Python3_FOUND)
		add_test(NAME siecamera.jpeg_decode
			COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_jpeg.py" "${JPEGS}")
		set_tests_properties(siecamera.jpeg_decode PROPERTIES DEPENDS siecamera SKIP_RETURN_CODE 77)
		add_executable(mp4mux tests/mp4mux.c ${SIECAMERA_SOURCES})
		target_include_directories(mp4mux PRIVATE include)
		target_compile_options(mp4mux PRIVATE -g -O1 -Wall -Wextra -Werror -UNDEBUG ${SANITIZE})
		target_link_options(mp4mux PRIVATE ${SANITIZE})
		add_test(NAME siecamera.mp4
			COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_mp4.py"
			$<TARGET_FILE:mp4mux> "${CMAKE_CURRENT_BINARY_DIR}/mp4")
		set_tests_properties(siecamera.mp4 PROPERTIES SKIP_RETURN_CODE 77)
		add_executable(m4venc tests/m4venc.c ${SIECAMERA_SOURCES})
		target_include_directories(m4venc PRIVATE include)
		target_compile_options(m4venc PRIVATE -g -O2 -Wall -Wextra -Werror -UNDEBUG ${SANITIZE})
		target_link_options(m4venc PRIVATE ${SANITIZE})
		add_test(NAME siecamera.m4v
			COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_m4v.py"
			$<TARGET_FILE:m4venc> "${CMAKE_CURRENT_BINARY_DIR}/m4v")
		set_tests_properties(siecamera.m4v PROPERTIES SKIP_RETURN_CODE 77)
		add_test(NAME siecamera.raw_tool
			COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_raw_tool.py")
		set_tests_properties(siecamera.raw_tool PROPERTIES SKIP_RETURN_CODE 77)
	endif()
endif()
