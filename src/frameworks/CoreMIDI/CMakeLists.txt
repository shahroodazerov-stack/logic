project(CoreMIDI)

remove_sdk_framework(CoreMIDI)

set(DYLIB_COMPAT_VERSION "1.0.0")
set(DYLIB_CURRENT_VERSION "69.0.0")

set(FRAMEWORK_VERSION "A")

generate_sdk_framework(CoreMIDI
    VERSION ${FRAMEWORK_VERSION}
    HEADER "include/CoreMIDI"
)

set(CMAKE_CXX_STANDARD 20)

add_framework(CoreMIDI
    FAT
    CURRENT_VERSION
    VERSION ${FRAMEWORK_VERSION}

    SOURCES
        src/Properties.c
        src/PacketLists.cpp
        src/Conversion.cpp
        src/ThruParams.cpp
        src/Connection.cpp
        src/Services.cpp
        src/Setup.cpp
        src/Undocumented.c
        src/BLEMIDIAccessor.m
        src/Network.m

    DEPENDENCIES
        system
        objc
        cxx
        CoreFoundation
        Foundation
)

# The server behind the framework: it owns all MIDI objects, routes and
# schedules MIDI between processes and talks to the host's MIDI hardware.
include(darling_exe)

add_darling_executable(midiserver
    server/main.cpp
    server/Server.cpp
    server/Thru.cpp
    server/Alsa.cpp
    src/Properties.c
    src/PacketLists.cpp
    src/Conversion.cpp
    src/ThruParams.cpp
)
target_include_directories(midiserver PRIVATE ${CMAKE_SOURCE_DIR}/src/startup/mldr/elfcalls)
target_link_libraries(midiserver cxx CoreFoundation)
install(TARGETS midiserver DESTINATION libexec/darling/usr/libexec)
install(FILES server/org.darlinghq.midiserver.plist DESTINATION libexec/darling/System/Library/LaunchDaemons)
