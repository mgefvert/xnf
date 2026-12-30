# -----------------------------------------------------------------------------
# Build the freestanding BIOS kernel with NASM and MinGW, without runtime libraries.
# Also models sources for CLion and optionally includes disposable guest test entry points.
# -----------------------------------------------------------------------------

cmake_minimum_required(VERSION 3.20)
project(xnf LANGUAGES C)

option(XNF_BUILD_TESTS "Include disposable kernel/QEMU test entry points" OFF)
set(XNF_NEWLIB_ARCHIVE "" CACHE FILEPATH "Official Newlib source archive for the optional PE32 programs")

find_program(NASM_EXECUTABLE nasm REQUIRED)
find_program(QEMU_EXECUTABLE qemu-system-i386 REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# The available CLion MinGW GCC targets x86_64 by default; -m32 emits
# 32-bit i386 objects. Linking uses the matching MinGW GNU tools.
file(GLOB XNF_MINGW_HINT_DIRS "$ENV{ProgramFiles}/JetBrains/CLion*/bin/mingw/bin")
find_program(KERNEL_C_COMPILER
    NAMES x86_64-w64-mingw32-gcc gcc
    HINTS ${XNF_MINGW_HINT_DIRS}
    REQUIRED
)
get_filename_component(KERNEL_C_COMPILER_DIR "${KERNEL_C_COMPILER}" DIRECTORY)
find_program(KERNEL_LINKER
    NAMES ld
    HINTS "${KERNEL_C_COMPILER_DIR}"
    NO_DEFAULT_PATH
    REQUIRED
)
find_program(KERNEL_OBJCOPY
    NAMES objcopy
    HINTS "${KERNEL_C_COMPILER_DIR}"
    NO_DEFAULT_PATH
    REQUIRED
)

find_program(KERNEL_NM NAMES nm HINTS "${KERNEL_C_COMPILER_DIR}" NO_DEFAULT_PATH REQUIRED)

set(KERNEL_BIN "${CMAKE_BINARY_DIR}/kernel.bin")
set(KERNEL_ASM_OBJECT "${CMAKE_BINARY_DIR}/kernel_asm.obj")
set(KERNEL_LINKED_EXE "${CMAKE_BINARY_DIR}/kernel_linked.exe")
set(STAGE2_BIN "${CMAKE_BINARY_DIR}/stage2.bin")
set(STAGE2_LINKED "${CMAKE_BINARY_DIR}/stage2_linked.exe")
set(BOOT_BIN "${CMAKE_BINARY_DIR}/boot.bin")
set(DISK_IMAGE "${CMAKE_BINARY_DIR}/xnf.img")

# Keep the user linker and kernel loader on the same fixed image base.
set(USER_IMAGE_BASE 0x10000000)
# The PIT setup and the software clock account for the same hardware divisor.
set(XNF_PIT_DIVISOR 11932)
set(BOOT_VOLUME_BIN "${CMAKE_BINARY_DIR}/boot_volume.bin")
set(USER_CMD "${CMAKE_BINARY_DIR}/cmd.x")
set(BOOT_VOLUME_PROGRAMS "${USER_CMD}")
if(XNF_NEWLIB_ARCHIVE)
    set(USER_NEWLIB_PROBE "${CMAKE_BINARY_DIR}/newlib.x")
    list(APPEND BOOT_VOLUME_PROGRAMS "${USER_NEWLIB_PROBE}")
    # Interactive programs run on the normal boot path.
    if(NOT XNF_BUILD_TESTS)
        set(USER_SAYTIME "${CMAKE_BINARY_DIR}/saytime.x")
        list(APPEND BOOT_VOLUME_PROGRAMS "${USER_SAYTIME}")
    endif()
endif()

set(BOOT_VOLUME_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/disks/boot")
file(GLOB_RECURSE BOOT_VOLUME_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES true "${BOOT_VOLUME_SOURCE}/*")
add_custom_command(
    OUTPUT "${BOOT_VOLUME_BIN}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_boot_volume.py"
        "${BOOT_VOLUME_SOURCE}" "${BOOT_VOLUME_BIN}" ${BOOT_VOLUME_PROGRAMS}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_boot_volume.py"
        "${BOOT_VOLUME_SOURCE}" ${BOOT_VOLUME_FILES} ${BOOT_VOLUME_PROGRAMS}
    VERBATIM
)
add_custom_command(
    OUTPUT "${KERNEL_ASM_OBJECT}"
    COMMAND "${NASM_EXECUTABLE}"
        -f win32
        "-DPIT_CHANNEL0_DIVISOR=${XNF_PIT_DIVISOR}"
        "-I${CMAKE_CURRENT_SOURCE_DIR}/kernel/arch/i386/"
        -o "${KERNEL_ASM_OBJECT}"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/kernel.asm"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/kernel.asm"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/arch/i386/paging.asm"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/arch/i386/interrupts.asm"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/arch/i386/threads.asm"
    VERBATIM
)

# Keep the link order explicit so moving files between subsystems does not
# rearrange the boot image. The IDE target uses the same source list.
set(KERNEL_C_SOURCES
    kernel/src/mem/address_space.c
    kernel/boot/boot_memory.c
    kernel/boot/boot_ram.c
    kernel/src/drivers/clock.c
    kernel/src/drivers/conio.c
    kernel/src/io/file.c
    kernel/src/proc/executable.c
    kernel/src/io/fat32.c
    kernel/src/drivers/ramdisk.c
    kernel/src/io/volume.c
    kernel/src/io/system_volume.c
    kernel/src/core/helpers.c
    kernel/arch/i386/interrupts.c
    kernel/src/core/kernel.c
    kernel/src/drivers/keyboard.c
    kernel/src/mem/kheap.c
    kernel/src/mem/memory.c
    kernel/src/core/object.c
    kernel/src/mem/paging.c
    kernel/src/core/panic.c
    kernel/src/mem/pmm.c
    kernel/src/proc/preempt.c
    kernel/src/proc/process.c
    kernel/src/drivers/rtc.c
    kernel/src/proc/scheduler.c
    kernel/src/proc/syscall.c
    kernel/src/io/terminal.c
    kernel/src/mem/vmm.c
)
list(TRANSFORM KERNEL_C_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
if(XNF_BUILD_TESTS)
    set(USER_HELLO_OBJECT "${CMAKE_BINARY_DIR}/user_hello.obj")
    set(USER_HELLO_LINKED "${CMAKE_BINARY_DIR}/user_hello_linked.exe")
    set(USER_HELLO_BIN "${CMAKE_BINARY_DIR}/user_hello.bin")
    set(HELLO_TEST_IMAGE_OBJECT "${CMAKE_BINARY_DIR}/hello_test_image.obj")
    add_custom_command(
        OUTPUT "${USER_HELLO_BIN}"
        BYPRODUCTS "${USER_HELLO_OBJECT}" "${USER_HELLO_LINKED}"
        COMMAND "${NASM_EXECUTABLE}" -f win32
            -o "${USER_HELLO_OBJECT}" "${CMAKE_CURRENT_SOURCE_DIR}/user/hello/hello.asm"
        COMMAND "${KERNEL_LINKER}" -mi386pe --image-base 0 --disable-reloc-section
            "--defsym=USER_IMAGE_BASE=${USER_IMAGE_BASE}" "-T${CMAKE_CURRENT_SOURCE_DIR}/user/hello/hello.ld"
            -o "${USER_HELLO_LINKED}" "${USER_HELLO_OBJECT}"
        COMMAND "${KERNEL_OBJCOPY}" -O binary --only-section=.text
            "${USER_HELLO_LINKED}" "${USER_HELLO_BIN}"
        DEPENDS user/hello/hello.asm user/hello/hello.ld
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${HELLO_TEST_IMAGE_OBJECT}"
        COMMAND "${NASM_EXECUTABLE}" -f win32 "-DUSER_IMAGE_BASE=${USER_IMAGE_BASE}"
            -o "${HELLO_TEST_IMAGE_OBJECT}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/kernel/hello_image.asm"
        DEPENDS "${USER_HELLO_BIN}" tests/kernel/hello_image.asm
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        VERBATIM
    )

    file(GLOB KERNEL_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/kernel/*.c")
    list(APPEND KERNEL_C_SOURCES ${KERNEL_TEST_SOURCES})
    foreach(USER_TEST_PROGRAM IN ITEMS user_preempt user_syscalls user_fileio)
        set(USER_TEST_ASM "${CMAKE_CURRENT_SOURCE_DIR}/tests/kernel/${USER_TEST_PROGRAM}.asm")
        set(USER_TEST_OBJECT "${CMAKE_BINARY_DIR}/${USER_TEST_PROGRAM}.obj")
        add_custom_command(
            OUTPUT "${USER_TEST_OBJECT}"
            COMMAND "${NASM_EXECUTABLE}" -f win32 -o "${USER_TEST_OBJECT}" "${USER_TEST_ASM}"
            DEPENDS "${USER_TEST_ASM}"
            VERBATIM
        )
        list(APPEND USER_TEST_OBJECTS "${USER_TEST_OBJECT}")
    endforeach()
    # Keep disposable test code compact.
    set_source_files_properties(${KERNEL_TEST_SOURCES} PROPERTIES COMPILE_OPTIONS "-Os")
endif()
file(GLOB KERNEL_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/kernel/include/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h"
)

# Keep the C files in CMake's code model so CLion can resolve their headers.
# The real kernel objects are still built by the custom MinGW commands below.
add_library(kernel_c_model OBJECT EXCLUDE_FROM_ALL ${KERNEL_C_SOURCES})
target_sources(kernel_c_model PRIVATE kernel/boot/stage2.c)
set_source_files_properties(kernel/boot/stage2.c PROPERTIES COMPILE_OPTIONS "-Os")
target_include_directories(kernel_c_model PRIVATE kernel/include include)
# Explicit i686 minimum; assembly checks CPUID before entering C. Keep the
# IDE model and actual freestanding compile flags identical.
set(KERNEL_C_FLAGS
    -DXNF_PIT_DIVISOR=${XNF_PIT_DIVISOR}
    # Freestanding compilation still needs explicit exclusions: GCC must not
    # emit PIE relocations, stack-protector calls, or SSE/MMX state we do not set up.
    -m32 -march=i686 -mno-sse -mno-mmx
    -ffreestanding -fno-builtin -fno-pie -fno-stack-protector
    -fno-asynchronous-unwind-tables -fno-unwind-tables
    -Wall -Wextra -Werror
)
if(XNF_BUILD_TESTS)
    list(APPEND KERNEL_C_FLAGS -DXNF_BUILD_TESTS=1)
    if(XNF_NEWLIB_ARCHIVE)
        list(APPEND KERNEL_C_FLAGS -DXNF_NEWLIB_PROBE=1)
    endif()
endif()
target_compile_options(kernel_c_model PRIVATE ${KERNEL_C_FLAGS})

add_library(cmd_c_model OBJECT EXCLUDE_FROM_ALL user/cmd/cmd.c)
target_include_directories(cmd_c_model PRIVATE include)
target_compile_options(cmd_c_model PRIVATE ${KERNEL_C_FLAGS} -Os)
set(USER_START_OBJECT "${CMAKE_BINARY_DIR}/user_start.obj")
set(USER_LINK_OPTIONS
    -mi386pe "--image-base=${USER_IMAGE_BASE}" --subsystem native
    --disable-reloc-section --disable-dynamicbase --no-insert-timestamp --strip-all
    "--defsym=USER_IMAGE_BASE=${USER_IMAGE_BASE}" "-T${CMAKE_CURRENT_SOURCE_DIR}/user/runtime/program.ld")
add_custom_command(
    OUTPUT "${USER_START_OBJECT}"
    COMMAND "${NASM_EXECUTABLE}" -f win32 -o "${USER_START_OBJECT}" "${CMAKE_CURRENT_SOURCE_DIR}/user/runtime/start.asm"
    DEPENDS user/runtime/start.asm
    VERBATIM
)

set(CMD_C_OBJECT "${CMAKE_BINARY_DIR}/cmd_c.obj")
add_custom_command(
    OUTPUT "${USER_CMD}"
    BYPRODUCTS "${CMD_C_OBJECT}"
    COMMAND "${KERNEL_C_COMPILER}" ${KERNEL_C_FLAGS} -Os
        "-I${CMAKE_CURRENT_SOURCE_DIR}/include" -c "${CMAKE_CURRENT_SOURCE_DIR}/user/cmd/cmd.c" -o "${CMD_C_OBJECT}"
    COMMAND "${KERNEL_LINKER}" ${USER_LINK_OPTIONS}
        -o "${USER_CMD}" "${USER_START_OBJECT}" "${CMD_C_OBJECT}"
    DEPENDS user/cmd/cmd.c user/runtime/program.ld include/xnf_abi.h include/types.h "${USER_START_OBJECT}"
    VERBATIM
)

if(XNF_NEWLIB_ARCHIVE)
    include(cmake/NewlibProbe.cmake)
endif()

set(KERNEL_C_OBJECTS)
# Each custom compile is the real build; kernel_c_model exists only for the IDE.
foreach(KERNEL_C_SOURCE IN LISTS KERNEL_C_SOURCES)
    # Mirror the source path so different subsystems can reuse a basename.
    file(RELATIVE_PATH KERNEL_C_PATH "${CMAKE_CURRENT_SOURCE_DIR}" "${KERNEL_C_SOURCE}")
    string(REGEX REPLACE "\\.c$" ".obj" KERNEL_C_PATH "${KERNEL_C_PATH}")
    set(KERNEL_C_OBJECT "${CMAKE_BINARY_DIR}/objects/${KERNEL_C_PATH}")
    get_filename_component(KERNEL_C_OBJECT_DIR "${KERNEL_C_OBJECT}" DIRECTORY)
    set(KERNEL_SOURCE_FLAGS)
    if(KERNEL_C_SOURCE IN_LIST KERNEL_TEST_SOURCES)
        list(APPEND KERNEL_SOURCE_FLAGS -Os)
    endif()

    add_custom_command(
        OUTPUT "${KERNEL_C_OBJECT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${KERNEL_C_OBJECT_DIR}"
        COMMAND "${KERNEL_C_COMPILER}"
            ${KERNEL_C_FLAGS}
            ${KERNEL_SOURCE_FLAGS}
            "-I${CMAKE_CURRENT_SOURCE_DIR}/kernel/include" "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
            -c "${KERNEL_C_SOURCE}"
            -o "${KERNEL_C_OBJECT}"
        DEPENDS
            "${KERNEL_C_SOURCE}"
            ${KERNEL_HEADERS}
        VERBATIM
    )

    list(APPEND KERNEL_C_OBJECTS "${KERNEL_C_OBJECT}")
endforeach()

add_custom_command(
    OUTPUT "${KERNEL_BIN}" "${KERNEL_LINKED_EXE}"
    # MinGW ld is PE-targeted. Its temporary image uses physical section
    # addresses; objcopy shifts only the file offsets to make a raw kernel.
    COMMAND "${KERNEL_LINKER}"
        -mi386pe
        --image-base 0
        --disable-reloc-section
        "-T${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/kernel.ld"
        -o "${KERNEL_LINKED_EXE}"
        "${KERNEL_ASM_OBJECT}"
        ${HELLO_TEST_IMAGE_OBJECT}
        ${USER_TEST_OBJECTS}
        ${KERNEL_C_OBJECTS}
    COMMAND "${KERNEL_OBJCOPY}"
        --change-addresses -0x100000
        -O binary
        "${KERNEL_LINKED_EXE}"
        "${KERNEL_BIN}"
    DEPENDS
        "${KERNEL_ASM_OBJECT}"
        ${HELLO_TEST_IMAGE_OBJECT}
        ${USER_TEST_OBJECTS}
        ${KERNEL_C_OBJECTS}
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/kernel.ld"
    VERBATIM
)

set(STAGE2_ASM_OBJECT "${CMAKE_BINARY_DIR}/stage2_asm.obj")
set(STAGE2_C_OBJECT "${CMAKE_BINARY_DIR}/stage2_c.obj")
set(STAGE2_RAM_OBJECT "${CMAKE_BINARY_DIR}/stage2_ram.obj")
add_custom_command(
    OUTPUT "${STAGE2_BIN}" "${STAGE2_LINKED}"
    BYPRODUCTS "${STAGE2_ASM_OBJECT}" "${STAGE2_C_OBJECT}" "${STAGE2_RAM_OBJECT}"
    COMMAND "${NASM_EXECUTABLE}" -f win32 -o "${STAGE2_ASM_OBJECT}"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/stage2.asm"
    COMMAND "${KERNEL_C_COMPILER}" ${KERNEL_C_FLAGS} -Os
        "-I${CMAKE_CURRENT_SOURCE_DIR}/kernel/include" "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
        -c "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/stage2.c" -o "${STAGE2_C_OBJECT}"
    COMMAND "${KERNEL_C_COMPILER}" ${KERNEL_C_FLAGS} -Os
        "-I${CMAKE_CURRENT_SOURCE_DIR}/kernel/include" "-I${CMAKE_CURRENT_SOURCE_DIR}/include"
        -c "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/boot_ram.c" -o "${STAGE2_RAM_OBJECT}"
    COMMAND "${KERNEL_LINKER}" -mi386pe --image-base 0 --disable-reloc-section
        "-T${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/stage2.ld"
        -o "${STAGE2_LINKED}" "${STAGE2_ASM_OBJECT}" "${STAGE2_C_OBJECT}" "${STAGE2_RAM_OBJECT}"
    COMMAND "${KERNEL_OBJCOPY}" -O binary "${STAGE2_LINKED}" "${STAGE2_BIN}"
    DEPENDS kernel/boot/stage2.asm kernel/boot/stage2.c kernel/boot/boot_ram.c
        kernel/boot/stage2.ld ${KERNEL_HEADERS}
    VERBATIM
)

add_custom_command(
    OUTPUT "${BOOT_BIN}"
    COMMAND "${NASM_EXECUTABLE}" -f bin -o "${BOOT_BIN}"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/boot.asm"
    DEPENDS kernel/boot/boot.asm
    VERBATIM
)

add_custom_command(
    OUTPUT "${DISK_IMAGE}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_disk_image.py"
        "${BOOT_BIN}" "${STAGE2_BIN}" "${KERNEL_BIN}" "${BOOT_VOLUME_BIN}"
        "${KERNEL_LINKED_EXE}" "${KERNEL_NM}" "${DISK_IMAGE}"
    DEPENDS "${BOOT_BIN}" "${STAGE2_BIN}" "${KERNEL_BIN}" "${KERNEL_LINKED_EXE}"
        "${BOOT_VOLUME_BIN}" cmake/build_disk_image.py
    VERBATIM
)

add_custom_target(boot ALL DEPENDS "${DISK_IMAGE}")

add_custom_target(run
    COMMAND "${QEMU_EXECUTABLE}" -drive "format=raw,file=xnf.img"
    DEPENDS boot
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    USES_TERMINAL
    VERBATIM
)
