# Build a subset of unmodified Newlib sources and link the
# probe with the same COFF compiler, PE32 linker, and startup as cmd.x.
find_program(KERNEL_AR NAMES ar HINTS "${KERNEL_C_COMPILER_DIR}" NO_DEFAULT_PATH REQUIRED)

set(NEWLIB_BUILD "${CMAKE_BINARY_DIR}/newlib-probe")
set(NEWLIB_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib/include")
set(NEWLIB_LIBRARY "${NEWLIB_BUILD}/libnewlib_probe.a")
set(NEWLIB_PROBE_OBJECT "${NEWLIB_BUILD}/probe.obj")
set(NEWLIB_HOOKS_OBJECT "${NEWLIB_BUILD}/hooks.obj")
file(GLOB NEWLIB_CONFIG_HEADERS CONFIGURE_DEPENDS "${NEWLIB_INCLUDE}/*.h")
add_custom_command(
    OUTPUT "${NEWLIB_LIBRARY}"
    BYPRODUCTS "${NEWLIB_BUILD}/COPYING.NEWLIB"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/stage_newlib_probe.py"
        "${XNF_NEWLIB_ARCHIVE}" "${NEWLIB_BUILD}" "${KERNEL_C_COMPILER}" "${KERNEL_AR}"
        "${NEWLIB_INCLUDE}" ${KERNEL_C_FLAGS}
    DEPENDS "${XNF_NEWLIB_ARCHIVE}" cmake/stage_newlib_probe.py
        ${NEWLIB_CONFIG_HEADERS}
    VERBATIM
)

set(NEWLIB_USER_FLAGS ${KERNEL_C_FLAGS} -Os -D__SINGLE_THREAD__
    -U_WIN32 -U__WIN32 -U__WIN32__ -U__MINGW32__ -U__MINGW64__
    "-I${NEWLIB_INCLUDE}" -isystem "${NEWLIB_BUILD}/include" "-I${CMAKE_CURRENT_SOURCE_DIR}/inc")
add_custom_command(
    OUTPUT "${USER_NEWLIB_PROBE}"
    BYPRODUCTS "${NEWLIB_PROBE_OBJECT}" "${NEWLIB_HOOKS_OBJECT}" "${NEWLIB_BUILD}/newlib.map"
    COMMAND "${KERNEL_C_COMPILER}" ${NEWLIB_USER_FLAGS}
        -c "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib_probe.c" -o "${NEWLIB_PROBE_OBJECT}"
    COMMAND "${KERNEL_C_COMPILER}" ${NEWLIB_USER_FLAGS}
        -c "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib/hooks.c" -o "${NEWLIB_HOOKS_OBJECT}"
    COMMAND "${KERNEL_LINKER}" ${USER_LINK_OPTIONS} "-Map=${NEWLIB_BUILD}/newlib.map"
        -o "${USER_NEWLIB_PROBE}" "${USER_START_OBJECT}" "${NEWLIB_PROBE_OBJECT}"
        "${NEWLIB_HOOKS_OBJECT}" "${NEWLIB_LIBRARY}"
    DEPENDS user/newlib_probe.c user/newlib/hooks.c user/program.ld inc/xnf_abi.h inc/types.h ${NEWLIB_CONFIG_HEADERS}
        "${USER_START_OBJECT}" "${NEWLIB_LIBRARY}"
    VERBATIM
)
