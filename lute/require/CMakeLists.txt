add_library(Lute.Require)

target_sources(Lute.Require PRIVATE
    include/lute/batteriesvfs.h
    include/lute/bundlevfs.h
    include/lute/clivfs.h
    include/lute/filevfs.h
    include/lute/lutevfs.h
    include/lute/modulepath.h
    include/lute/mountsource.h
    include/lute/options.h
    include/lute/packagerequirevfs.h
    include/lute/packagevfs.h
    include/lute/require.h
    include/lute/requirevfs.h
    include/lute/stdlibvfs.h
    include/lute/userlandvfs.h

    src/batteriesvfs.cpp
    src/bundlevfs.cpp
    src/clivfs.cpp
    src/filevfs.cpp
    src/lutevfs.cpp
    src/modulepath.cpp
    src/mountsource.cpp
    src/options.cpp
    src/packagerequirevfs.cpp
    src/packagevfs.cpp
    src/require.cpp
    src/requirevfs.cpp
    src/stdlibvfs.cpp
    src/userlandvfs.cpp
)

target_compile_features(Lute.Require PUBLIC cxx_std_17)
target_include_directories(Lute.Require PUBLIC include)
target_link_libraries(Lute.Require PUBLIC Luau.Require Luau.Compiler Lute.Mounts PRIVATE Luau.CLI.lib Luau.CodeGen Lute.Common Lute.Std Lute.CLI.Commands Lute.Batteries Lute.Std Lute.Lute Lute.Crypto Lute.Fs Lute.IO Lute.Luau Lute.Net Lute.Syntax Lute.Task Lute.VM Lute.Process Lute.System Lute.Time Lute.Runtime Lute.Debug)
target_compile_options(Lute.Require PRIVATE ${LUTE_OPTIONS})

option(LUTE_PRECOMPILE_BUILTINS "Precompile embedded Luau modules with the standard CLI flags" OFF)
if (LUTE_PRECOMPILE_BUILTINS AND NOT LUTE_STDLESS AND NOT CMAKE_CROSSCOMPILING)
    # Build the host tool from the same compiler, options and embedded sources.
    # It must not depend on Lute.Require, which consumes its output.
    set(_lute_tables ../std/src/generated ../batteries/generated ../cli/generated)
    add_executable(Lute.Precompile
        tools/precompile.cpp
        ../cli/src/luauflags.cpp
        src/options.cpp
        ../std/src/generated/modules.cpp
        ../batteries/generated/batteries.cpp
        ../cli/generated/commands.cpp)
    target_compile_features(Lute.Precompile PRIVATE cxx_std_17)
    target_compile_options(Lute.Precompile PRIVATE ${LUTE_OPTIONS})
    target_include_directories(Lute.Precompile PRIVATE include ../cli/include ${_lute_tables} ${ZLIB_INCLUDE_DIR})
    target_link_libraries(Lute.Precompile PRIVATE Luau.Compiler zlibstatic)

    set(_lute_code "${CMAKE_CURRENT_BINARY_DIR}/builtin.inc")
    add_custom_command(OUTPUT "${_lute_code}"
        COMMAND Lute.Precompile "${_lute_code}.tmp"
        COMMAND ${CMAKE_COMMAND} -E rename "${_lute_code}.tmp" "${_lute_code}"
        DEPENDS Lute.Precompile
        COMMENT "Compiling embedded Luau modules"
        VERBATIM)
    target_sources(Lute.Require PRIVATE "${_lute_code}" include/lute/builtin.h src/builtin.cpp)
    target_include_directories(Lute.Require PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${_lute_tables} ${ZLIB_INCLUDE_DIR})
    target_link_libraries(Lute.Require PRIVATE zlibstatic)
    target_compile_definitions(Lute.Require PUBLIC LUTE_PRECOMPILE_BUILTINS=1)
endif()
