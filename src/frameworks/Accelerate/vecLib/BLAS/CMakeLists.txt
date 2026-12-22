project(BLAS)

set(DYLIB_INSTALL_NAME "/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A/libBLAS.dylib")
set(DYLIB_COMPAT_VERSION "1.0.0")
set(DYLIB_CURRENT_VERSION "1.0.0")

# Netlib sources (see ../netlib/README.md); the alias list adds the C and
# uppercase spellings that vecLib exports for each Fortran symbol.
set(NETLIB ${CMAKE_CURRENT_SOURCE_DIR}/../netlib)
include_directories(BEFORE ${NETLIB}/include ${NETLIB}/cblas)
file(GLOB NETLIB_SOURCES CONFIGURE_DEPENDS ${NETLIB}/blas/*.c ${NETLIB}/cblas/*.c)
list(APPEND NETLIB_SOURCES ${NETLIB}/cblas_runtime.c ${NETLIB}/f2c_runtime.c)
set_source_files_properties(${NETLIB_SOURCES} PROPERTIES COMPILE_FLAGS "-w -DADD_")

add_darling_library(BLAS SHARED
    src/BLAS.c
    ${NETLIB_SOURCES}
)
set_property(TARGET BLAS APPEND_STRING PROPERTY
	LINK_FLAGS " -Wl,-alias_list,${CMAKE_CURRENT_SOURCE_DIR}/BLAS.alias")
make_fat(BLAS)
target_link_libraries(BLAS system)
install(TARGETS BLAS DESTINATION libexec/darling/usr/lib)

set_property(TARGET BLAS PROPERTY DYLIB_INSTALL_NAME ${DYLIB_INSTALL_NAME})
set_property(TARGET BLAS PROPERTY DYLIB_BUILD_NAME libBLAS.dylib)
install(TARGETS BLAS DESTINATION libexec/darling/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/Versions/A)
InstallSymlink(
	Versions/A/libBLAS.dylib
	${CMAKE_INSTALL_PREFIX}/libexec/darling/System/Library/Frameworks/Accelerate.framework/Versions/A/Frameworks/vecLib.framework/libBLAS.dylib
)
