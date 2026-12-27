add_library(Lute.CLI.Commands STATIC)

if (LUTE_STDLESS)
    target_sources(Lute.CLI.Commands PRIVATE
        include/lute/clicommands.h
        src/clicommands_stub.cpp
    )
    target_compile_features(Lute.CLI.Commands PUBLIC cxx_std_17)
    target_include_directories(Lute.CLI.Commands PUBLIC include)
else()
    target_sources(Lute.CLI.Commands PRIVATE
        generated/commands.h
        generated/commands.cpp
        include/lute/clicommands.h
        src/clicommands.cpp
    )
    target_compile_features(Lute.CLI.Commands PUBLIC cxx_std_17)
    target_include_directories(Lute.CLI.Commands PUBLIC include generated)
endif()
target_compile_options(Lute.CLI.Commands PRIVATE ${LUTE_OPTIONS})

set(CLI_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${CLI_GENERATED_INCLUDE_DIR}/lute")
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/lute/version.h.in
    ${CLI_GENERATED_INCLUDE_DIR}/lute/version.h
    @ONLY
)

add_library(Lute.CLI.lib STATIC)

target_sources(Lute.CLI.lib PRIVATE
    include/lute/climain.h
    include/lute/compile.h
    include/lute/coverage.h
    include/lute/luauflags.h
    include/lute/packagerun.h
    include/lute/profiler.h
    include/lute/requiresetup.h
    include/lute/staticrequires.h
    include/lute/tc.h
    include/lute/uvstate.h

    src/climain.cpp
    src/compile.cpp
    src/coverage.cpp
    src/luauflags.cpp
    src/packagerun.cpp
    src/profiler.cpp
    src/requiresetup.cpp
    src/staticrequires.cpp
    src/tc.cpp
    src/uvstate.cpp
)

target_compile_features(Lute.CLI.lib PUBLIC cxx_std_17)
target_include_directories(Lute.CLI.lib PUBLIC include ${CLI_GENERATED_INCLUDE_DIR} ${ZLIB_INCLUDE_DIR})
target_link_libraries(Lute.CLI.lib PRIVATE Luau.Common Luau.Compiler Luau.Config Luau.CodeGen Luau.Analysis Luau.VM Lute.CLI.Commands Lute.Luau Lute.Process Lute.Require Lute.Runtime Luau.CLI.lib Lute.Common zlibstatic)
target_compile_options(Lute.CLI.lib PRIVATE ${LUTE_OPTIONS})

option(LUTE_COMPACT_HEAP "Prefer a lower heap target in the CLI at the cost of more frequent collections" OFF)
if (LUTE_COMPACT_HEAP)
    target_compile_definitions(Lute.CLI.lib PRIVATE LUTE_COMPACT_HEAP=1)
endif()

add_executable(Lute.CLI)

target_sources(Lute.CLI PRIVATE
    include/lute/clireporter.h

    src/clireporter.cpp
    src/main.cpp
)

set_target_properties(Lute.CLI PROPERTIES OUTPUT_NAME lute)
target_compile_features(Lute.CLI PUBLIC cxx_std_17)
target_link_libraries(Lute.CLI PRIVATE Lute.CLI.lib Lute.Common)
target_compile_options(Lute.CLI PRIVATE ${LUTE_OPTIONS})

if (APPLE AND LUTE_OPTIMIZE_SIZE AND NOT LUTE_ENABLE_SANITIZERS)
    target_link_options(Lute.CLI PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip_dylibs>")
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Cluster global initializers on fewer code pages. This changes their
        # addresses only. dyld still invokes them in the original order.
        set(_init_order "___cxx_global_var_init\n")
        foreach (_id RANGE 1 128)
            string(APPEND _init_order "___cxx_global_var_init.${_id}\n")
        endforeach()
        foreach (_lib IN ITEMS Luau.Common Luau.Ast Luau.Compiler Luau.Config Luau.Bytecode Luau.VM
                Luau.Analysis Luau.CodeGen Luau.Require Luau.CLI.lib Lute.CLI.lib Lute.Luau Lute.Require
                Lute.Runtime Lute.Process Lute.System Lute.Crypto Lute.Net Lute.VM)
            get_target_property(_files ${_lib} SOURCES)
            foreach (_file IN LISTS _files)
                if (_file MATCHES "[.]cpp$")
                    get_filename_component(_name "${_file}" NAME)
                    string(APPEND _init_order "__GLOBAL__sub_I_${_name}\n")
                endif()
            endforeach()
        endforeach()
        set(_order_file "${CMAKE_CURRENT_BINARY_DIR}/startup.order")
        file(GENERATE OUTPUT "${_order_file}" CONTENT "${_init_order}")
        set_property(TARGET Lute.CLI APPEND PROPERTY LINK_DEPENDS "${_order_file}")
        target_link_options(Lute.CLI PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-Wl,-order_file,${_order_file}>")
    endif()
endif()

if (LUTE_OPTIMIZE_SIZE AND NOT LUTE_ENABLE_SANITIZERS AND NOT MSVC AND CMAKE_STRIP)
    if (APPLE)
        # -x keeps dynamic symbols so dladdr backtraces still work.
        set(_lute_strip_args -x)
    else()
        set(_lute_strip_args "")
    endif()
    add_custom_command(TARGET Lute.CLI POST_BUILD
        COMMAND "$<IF:$<CONFIG:Debug>,true,${CMAKE_STRIP}>" ${_lute_strip_args} "$<TARGET_FILE:Lute.CLI>"
        COMMENT "Stripping symbols from $<TARGET_FILE_NAME:Lute.CLI> (skipped in Debug)"
        VERBATIM
    )
endif()
