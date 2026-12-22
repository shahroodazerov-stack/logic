# Guest programs for the Linux-only roadmap gates. Included from
# src/CMakeLists.txt once the Darwin toolchain and framework targets exist.
# Each program checks documented contracts and prints one RESULT line; run them
# with tools/compat/logic-pro/linux_gates.py. They are not installed.
include(darling_exe)

function(add_guest_test name source)
	add_darling_executable(guest_${name} ${source})
	target_link_libraries(guest_${name} ${ARGN})
	set_target_properties(guest_${name} PROPERTIES
		OUTPUT_NAME ${name}
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/guest-tests")
endfunction()

add_guest_test(vdsp src/vdsp.c Accelerate)
add_guest_test(vforce src/vforce.c Accelerate)
add_guest_test(linalg src/linalg.c Accelerate)
add_guest_test(timeline src/timeline.cpp cxx)
add_guest_test(hal src/hal.c CoreAudio CoreFoundation)
set_target_properties(guest_timeline PROPERTIES CXX_STANDARD 17)
