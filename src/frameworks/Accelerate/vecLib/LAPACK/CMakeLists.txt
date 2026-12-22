project(LAPACK)

set(DYLIB_INSTALL_NAME "/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/libLAPACK.dylib")
set(DYLIB_COMPAT_VERSION "1.0.0")
set(DYLIB_CURRENT_VERSION "1.0.0")

# Netlib sources (see ../netlib/README.md); the alias list adds the C and
# uppercase spellings that vecLib exports for each Fortran symbol.
set(NETLIB ${CMAKE_CURRENT_SOURCE_DIR}/../netlib)
include_directories(BEFORE ${NETLIB}/include ${NETLIB}/cblas)
file(GLOB NETLIB_SOURCES CONFIGURE_DEPENDS ${NETLIB}/lapack/*.c)
list(APPEND NETLIB_SOURCES ${NETLIB}/f2c_runtime.c)
set_source_files_properties(${NETLIB_SOURCES} PROPERTIES COMPILE_FLAGS "-w -DADD_")

add_darling_library(LAPACK SHARED
    src/LAPACK.c
    ${NETLIB_SOURCES}
)
set_property(TARGET LAPACK APPEND_STRING PROPERTY
	LINK_FLAGS " -Wl,-alias_list,${CMAKE_CURRENT_SOURCE_DIR}/LAPACK.alias")
make_fat(LAPACK)
target_link_libraries(LAPACK system BLAS)
install(TARGETS LAPACK DESTINATION libexec/darling/usr/lib)

set_property(TARGET LAPACK PROPERTY DYLIB_INSTALL_NAME ${DYLIB_INSTALL_NAME})
set_property(TARGET LAPACK PROPERTY DYLIB_BUILD_NAME libLAPACK.dylib)
install(TARGETS LAPACK DESTINATION libexec/darling/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A)
InstallSymlink(
	Versions/A/libLAPACK.dylib
	${CMAKE_INSTALL_PREFIX}/libexec/darling/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/libLAPACK.dylib
)
