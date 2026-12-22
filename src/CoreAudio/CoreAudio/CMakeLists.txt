project(CoreAudio)

include_directories(BEFORE ${CMAKE_CURRENT_BINARY_DIR})
# <os/workgroup_private.h>, behind the public headers
include_directories(AFTER ${CMAKE_SOURCE_DIR}/src/external/libdispatch)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")

set(coreaudio_sources
	AudioHardware.cpp
	HAL.cpp
	HostTime.cpp
	IOEngine.cpp
	Listeners.cpp
	Pulse.cpp
	Server.cpp
)

add_framework(CoreAudio
	FAT
    CURRENT_VERSION
    VERSION "A"

    SOURCES
        ${coreaudio_sources}

    DEPENDENCIES
        system
        cxx
        CoreFoundation
        pulse
)
