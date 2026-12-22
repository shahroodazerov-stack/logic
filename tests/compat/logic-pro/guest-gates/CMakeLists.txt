# Guest programs for the Linux-only roadmap gates. Included from
# src/CMakeLists.txt once the Darwin toolchain and framework targets exist.
# Each program checks documented contracts and prints one RESULT line; run them
# with tools/compat/logic-pro/linux_gates.py. They are not installed.
#
# Every source whose first line is "LINK: <libraries>" in a comment is one
# program, named after the file.
include(darling_exe)

file(GLOB sources CONFIGURE_DEPENDS src/*.c src/*.cpp src/*.m src/*.mm)
foreach(source ${sources} ${DARLING_EXTRA_GUEST_TESTS})
	file(STRINGS ${source} first LIMIT_COUNT 1)
	if (first MATCHES "LINK:([^*]*)")
		get_filename_component(name ${source} NAME_WE)
		separate_arguments(libraries UNIX_COMMAND "${CMAKE_MATCH_1}")
		add_darling_executable(guest_${name} ${source})
		target_link_libraries(guest_${name} ${libraries})
		set_target_properties(guest_${name} PROPERTIES
			OUTPUT_NAME ${name}
			CXX_STANDARD 17
			RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/guest-tests")
		set_property(SOURCE ${source} APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/check.h)
	endif()
endforeach()
