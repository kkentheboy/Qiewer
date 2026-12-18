# Generate the shipping translation unit from the same checked-in GUI source.
# Each edit is anchored: refactors must preserve the production guard.
file(READ "${INPUT}" source)

# Reconstruct the original main body before applying any production guards.
# The other class-body includes retain their own existing preprocessor guards.
get_filename_component(source_dir "${INPUT}" DIRECTORY)
if(NOT QIEWER_VIEWER_APP_SLICES)
    message(FATAL_ERROR "ViewerApp slice inputs were not supplied")
endif()
foreach(slice IN LISTS QIEWER_VIEWER_APP_SLICES)
    get_filename_component(slice_name "${slice}" NAME)
    string(REPLACE "." "\\." slice_pattern "${slice_name}")
    string(REGEX MATCHALL "(^|\n)[ \t]*#[ \t]*include[ \t]*\"[^\"\n]*${slice_pattern}\"[^\n]*"
        slice_directives "${source}")
    set(expected_directive "\n#include \"${slice_name}\"")
    if(NOT slice_directives STREQUAL expected_directive)
        message(FATAL_ERROR "Expected one canonical ViewerApp slice include: ${slice}")
    endif()
    file(READ "${source_dir}/${slice_name}" fragment)
    if(NOT fragment MATCHES "\n$")
        message(FATAL_ERROR "ViewerApp slice must end in a newline: ${slice}")
    endif()
    string(REPLACE "${expected_directive}\n" "\n${fragment}" source "${source}")
endforeach()
foreach(slice IN LISTS QIEWER_VIEWER_APP_SLICES)
    get_filename_component(slice_name "${slice}" NAME)
    string(REPLACE "." "\\." slice_pattern "${slice_name}")
    if(source MATCHES "#[ \t]*include[ \t]*\"[^\"\n]*${slice_pattern}\"")
        message(FATAL_ERROR "Unexpanded ViewerApp slice: ${slice}")
    endif()
endforeach()

# A new embedded test include must be consciously placed inside the protected
# block. Never generate a shipping TU containing an unguarded test include.
string(REGEX MATCHALL [=[#[ 	]*include[ 	]+"viewer_app_[^"]*_tests\.inc"]=] gui_test_includes "${source}")
list(LENGTH gui_test_includes gui_test_include_count)
if(NOT gui_test_include_count EQUAL 6)
    message(FATAL_ERROR "Unexpected embedded GUI test include count: ${gui_test_include_count}")
endif()
set(expected_test_block [=[    #include "viewer_app_input_tests.inc"
    #include "viewer_app_edit_session_tests.inc"
    #include "viewer_app_async_terminal_tests.inc"
    #include "viewer_app_format_loading_tests.inc"
    #include "viewer_app_cache_budget_tests.inc"
    #include "viewer_app_stage3_tests.inc"]=])
string(FIND "${source}" "${expected_test_block}" test_block_offset)
if(test_block_offset EQUAL -1)
    message(FATAL_ERROR "Embedded GUI tests no longer form one protected block")
endif()
macro(require_replace before after)
    string(FIND "${source}" "${before}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Production GUI test-hook anchor missing: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" source "${source}")
endmacro()
require_replace("bool ControlledGuiValidationMode() noexcept {\n" "bool ControlledGuiValidationMode() noexcept {\n#if defined(QIEWER_ENABLE_TEST_HOOKS)\n")
require_replace("return length > 0u && length < std::size(value) && value[0] != L'0';\n}" "return length > 0u && length < std::size(value) && value[0] != L'0';\n#else\n    return false;\n#endif\n}")
require_replace("case kMessageControlledInputRoutingTest:\n" "case kMessageControlledInputRoutingTest:\n#if defined(QIEWER_ENABLE_TEST_HOOKS)\n")
require_replace("                return -1;\n\n            case kMessageExplorerOrderReady:" "#endif\n                return -1;\n\n            case kMessageExplorerOrderReady:")
require_replace("    #include \"viewer_app_input_tests.inc\"" "#if defined(QIEWER_ENABLE_TEST_HOOKS)\n    #include \"viewer_app_input_tests.inc\"")
# The async-terminal include also owns production heavy-operation admission
# and cancellation. Its controlled portions now have internal compile guards.
require_replace("    #include \"viewer_app_async_terminal_tests.inc\"" "#endif\n    #include \"viewer_app_async_terminal_tests.inc\"\n#if defined(QIEWER_ENABLE_TEST_HOOKS)")
require_replace("    #include \"viewer_app_stage3_tests.inc\"" "    #include \"viewer_app_stage3_tests.inc\"\n#endif")
require_replace("GetEnvironmentVariableW(" "::qiewer::test_hooks::ReadEnvironmentVariable(")
string(FIND "${source}" "GetEnvironmentVariableW(" raw_read)
if(NOT raw_read EQUAL -1)
    message(FATAL_ERROR "Unguarded production GUI environment read")
endif()
set(source "#include \"test_hooks.h\"\n${source}")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" old)
    if(old STREQUAL source)
        return()
    endif()
endif()
file(WRITE "${OUTPUT}" "${source}")
