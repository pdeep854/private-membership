
macro(EVAL var)
    if (${ARGN})
        set(${var} ON)
    else ()
        set(${var} OFF)
    endif ()
endmacro()

option(FETCH_AUTO "automaticly download and build dependancies" OFF)
option(VERBOSE_FETCH "Verbose fetch" ON)


#option(FETCH_LIBOTE		"download and build libOTe" OFF))
EVAL(FETCH_LIBOTE_AUTO
(DEFINED FETCH_LIBOTE AND FETCH_LIBOTE) OR
((NOT DEFINED FETCH_LIBOTE) AND (FETCH_AUTO)))

#option(FETCH_LIBDIVIDE		"download and build libdivide" OFF))
EVAL(FETCH_LIBDIVIDE_AUTO
	(DEFINED FETCH_LIBDIVIDE AND FETCH_LIBDIVIDE) OR
	((NOT DEFINED FETCH_LIBDIVIDE) AND (FETCH_AUTO)))

message(STATUS "okvs options\n=======================================================")

message(STATUS "Option: FETCH_AUTO        = ${FETCH_AUTO}")
message(STATUS "Option: FETCH_LIBOTE      = ${FETCH_LIBOTE}")
message(STATUS "Option: VERBOSE_FETCH     = ${VERBOSE_FETCH}")

# ARM64 support: AVX intrinsics are x86_64-only; keep default OFF on all arches
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
    option(BAND_OKVS_ENABLE_AVX "build band okvs with AVX intrinsics on" OFF)
    if(BAND_OKVS_ENABLE_AVX)
        message(FATAL_ERROR "BAND_OKVS_ENABLE_AVX is not supported on ARM64")
    endif()
else()
    option(BAND_OKVS_ENABLE_AVX "build band okvs with AVX intrinsics on" OFF)
endif()


message("\n")
message(STATUS "Option: BAND_OKVS_ENABLE_AVX     = ${BAND_OKVS_ENABLE_AVX}")


set(OKVS_CPP_VER 17)