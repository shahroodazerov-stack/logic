project(AudioToolbox)

include_directories(BEFORE ${CMAKE_CURRENT_BINARY_DIR})
# <os/workgroup_private.h>, behind the public headers
include_directories(AFTER ${CMAKE_SOURCE_DIR}/src/external/libdispatch)
include_directories(
	${CMAKE_CURRENT_SOURCE_DIR}/../include
	${CMAKE_CURRENT_SOURCE_DIR}/../include/AudioToolbox
)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")

set(audiotoolbox_sources
	AUComponent.cpp
	AudioConverter.cpp
	Codec.cpp
	PCM.cpp
	AudioFile.cpp
	AudioQueue.cpp
	AudioServices.cpp
	AUGraph.cpp
	AudioComponent.mm
	AudioComponentManager.mm
	AudioComponentValidation.cpp
	AudioUnitV3.mm
	AudioUnitUtilities.cpp
	AudioFileComponent.cpp
	AudioFileFormats.cpp
	ExtendedAudioFile.cpp
	AudioFormat.cpp
	MusicDevice.cpp
	MusicFile.cpp
	MusicPlayer.cpp
	MusicSequence.cpp
	AudioToolbox.cpp
	AudioHardwareService.cpp
)

add_framework(AudioToolbox
	FAT
	CURRENT_VERSION
    VERSION ${FRAMEWORK_AUDIOTOOLBOX_VERSION}

    SOURCES
        ${audiotoolbox_sources}

    DEPENDENCIES
        system
        cxx
		CoreFoundation
		CoreAudio
		CoreServices
		objc
		avformat
		swresample
		avcodec
		avutil
)

add_framework(AudioUnit
	FAT
	CURRENT_VERSION
	VERSION ${FRAMEWORK_AUDIOUNIT_VERSION}

	SOURCES
		AudioUnitVersion.c

	DEPENDENCIES
		AudioToolbox
)
set(AudioToolbox_BUILD ${CMAKE_CURRENT_BINARY_DIR}/AudioToolbox)

reexport(AudioUnit AudioToolbox ${AudioToolbox_BUILD})

