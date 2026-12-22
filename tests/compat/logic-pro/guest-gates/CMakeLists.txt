# Guest programs for the Linux-only roadmap gates. Included from
# src/CMakeLists.txt once the Darwin toolchain and framework targets exist.
# Each program checks documented contracts and prints one RESULT line; run them
# with tools/compat/logic-pro/linux_gates.py. They are not installed.
#
# Every source whose first line is "LINK: <libraries>" in a comment is one
# program, named after the file. A second line "FLAGS: <options>" adds compiler
# options.
include(darling_exe)

file(GLOB sources CONFIGURE_DEPENDS src/*.c src/*.cpp src/*.m src/*.mm)
foreach(source ${sources} ${DARLING_EXTRA_GUEST_TESTS})
	file(STRINGS ${source} first LIMIT_COUNT 2)
	if (first MATCHES "LINK:([^*]*)")
		get_filename_component(name ${source} NAME_WE)
		separate_arguments(libraries UNIX_COMMAND "${CMAKE_MATCH_1}")
		string(REGEX MATCH "FLAGS:([^*]*)" flags "${first}")
		separate_arguments(flags UNIX_COMMAND "${CMAKE_MATCH_1}")
		add_darling_executable(guest_${name} ${source})
		target_link_libraries(guest_${name} ${libraries})
		target_compile_options(guest_${name} PRIVATE ${flags} $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>)
		set_target_properties(guest_${name} PROPERTIES
			OUTPUT_NAME ${name}
			CXX_STANDARD 17
			RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/guest-tests")
		set_property(SOURCE ${source} APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/check.h)
	endif()
endforeach()

# Audio Units for the tests to install, built the way a vendor would: from the public
# utility classes, linked against the public frameworks only.
set(AU_CLASSES ${CMAKE_SOURCE_DIR}/src/CoreAudio/CoreAudioUtilityClasses/CoreAudio)
set(AU_PUBLIC ${AU_CLASSES}/AudioUnits/AUPublic)
include(darling_bundle)
add_darling_bundle(guest_fixture_audiounits ""
	fixtures/audiounits.cpp
	${AU_PUBLIC}/AUBase/AUBase.cpp
	${AU_PUBLIC}/AUBase/AUDispatch.cpp
	${AU_PUBLIC}/AUBase/AUInputElement.cpp
	${AU_PUBLIC}/AUBase/AUOutputElement.cpp
	${AU_PUBLIC}/AUBase/AUPlugInDispatch.cpp
	${AU_PUBLIC}/AUBase/AUScopeElement.cpp
	${AU_PUBLIC}/AUBase/ComponentBase.cpp
	${AU_PUBLIC}/OtherBases/AUEffectBase.cpp
	${AU_PUBLIC}/OtherBases/AUMIDIBase.cpp
	${AU_PUBLIC}/OtherBases/MusicDeviceBase.cpp
	${AU_PUBLIC}/Utility/AUBuffer.cpp
	${AU_CLASSES}/PublicUtility/CAAudioChannelLayout.cpp
	${AU_CLASSES}/PublicUtility/CAAudioChannelLayoutObject.cpp
	${AU_CLASSES}/PublicUtility/CAHostTimeBase.cpp
	${AU_CLASSES}/PublicUtility/CAMutex.cpp
	${AU_CLASSES}/PublicUtility/CAStreamBasicDescription.cpp
	${AU_CLASSES}/PublicUtility/CAVectorUnit.cpp
)
target_include_directories(guest_fixture_audiounits PRIVATE
	${AU_PUBLIC}/AUBase ${AU_PUBLIC}/OtherBases ${AU_PUBLIC}/Utility ${AU_CLASSES}/PublicUtility)
target_link_libraries(guest_fixture_audiounits AudioUnit AudioToolbox CoreAudio CoreFoundation CoreServices cxx system)
set_target_properties(guest_fixture_audiounits PROPERTIES
	OUTPUT_NAME fixture_audiounits PREFIX "" SUFFIX "" CXX_STANDARD 17
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/guest-tests")
