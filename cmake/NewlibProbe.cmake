# Build Newlib applications with the same COFF compiler, PE32 linker,
# and startup as cmd.x.
find_program(KERNEL_AR NAMES ar HINTS "${KERNEL_C_COMPILER_DIR}" NO_DEFAULT_PATH REQUIRED)

set(NEWLIB_BUILD "${CMAKE_BINARY_DIR}/newlib-probe")
set(NEWLIB_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib/include")
set(NEWLIB_LIBRARY "${NEWLIB_BUILD}/libnewlib_probe.a")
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
    "-I${NEWLIB_INCLUDE}" -isystem "${NEWLIB_BUILD}/include" "-I${CMAKE_CURRENT_SOURCE_DIR}/include")
add_custom_command(
    OUTPUT "${NEWLIB_HOOKS_OBJECT}"
    COMMAND "${KERNEL_C_COMPILER}" ${NEWLIB_USER_FLAGS}
        -c "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib/hooks.c" -o "${NEWLIB_HOOKS_OBJECT}"
    DEPENDS user/newlib/hooks.c include/xnf_abi.h include/types.h ${NEWLIB_CONFIG_HEADERS} "${NEWLIB_LIBRARY}"
    VERBATIM
)

function(add_newlib_program output source object_name map_name)
    set(object "${NEWLIB_BUILD}/${object_name}.obj")
    set(map "${NEWLIB_BUILD}/${map_name}.map")
    add_custom_command(
        OUTPUT "${output}"
        BYPRODUCTS "${object}" "${map}"
        COMMAND "${KERNEL_C_COMPILER}" ${NEWLIB_USER_FLAGS}
            -c "${CMAKE_CURRENT_SOURCE_DIR}/${source}" -o "${object}"
        COMMAND "${KERNEL_LINKER}" ${USER_LINK_OPTIONS} "-Map=${map}"
            -o "${output}" "${USER_START_OBJECT}" "${object}"
            "${NEWLIB_HOOKS_OBJECT}" "${NEWLIB_LIBRARY}" ${ARGN}
        DEPENDS "${source}" user/runtime/program.ld ${NEWLIB_CONFIG_HEADERS}
            "${USER_START_OBJECT}" "${NEWLIB_HOOKS_OBJECT}" "${NEWLIB_LIBRARY}" ${ARGN}
        VERBATIM
    )
endfunction()

add_newlib_program("${USER_NEWLIB_PROBE}" user/newlib/probe.c probe newlib)
if(USER_SAYTIME)
    set(NEWLIB_DIVISION_OBJECT "${CMAKE_BINARY_DIR}/user_divmoddi4.obj")
    add_custom_command(
        OUTPUT "${NEWLIB_DIVISION_OBJECT}"
        COMMAND "${KERNEL_C_COMPILER}" ${KERNEL_C_FLAGS} -Os
            -c "${CMAKE_CURRENT_SOURCE_DIR}/user/newlib/divmoddi4.c" -o "${NEWLIB_DIVISION_OBJECT}"
        DEPENDS user/newlib/divmoddi4.c
        VERBATIM
    )
    add_newlib_program("${USER_SAYTIME}" user/saytime/saytime.c saytime saytime "${NEWLIB_DIVISION_OBJECT}")
endif()
