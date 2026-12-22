project(auval)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")

add_darling_executable(auval auval.cpp ../AudioToolbox/AudioComponentValidation.cpp)
target_link_libraries(auval system cxx CoreFoundation AudioToolbox)
install(TARGETS auval DESTINATION libexec/darling/usr/bin)
