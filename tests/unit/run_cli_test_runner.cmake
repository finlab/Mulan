# Verify muc test filtering, option forwarding, private-unit harnesses, and
# diagnostics for invalid test signatures.
if(NOT DEFINED MUC OR NOT DEFINED CC OR NOT DEFINED WORK)
  message(FATAL_ERROR "MUC, CC and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(expect_status_and_output status output errors expected regex)
  if(NOT status EQUAL expected)
    message(FATAL_ERROR "expected status ${expected}, got ${status}:\n${output}\n${errors}")
  endif()
  if(NOT "${output}${errors}" MATCHES "${regex}")
    message(FATAL_ERROR "output does not match '${regex}':\n${output}\n${errors}")
  endif()
endfunction()

# Private units cannot be named by `use`; muc test copies the unit as a public unit and
# drives its test functions from a separate harness unit.
file(MAKE_DIRECTORY "${WORK}/private_suite")
file(WRITE "${WORK}/private_suite/test_priv.mu"
     "private unit test_priv;\npublic void test_x() { }\n")
execute_process(
  COMMAND "${MUC}" test private_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "private-unit tests failed:\n${output}\n${errors}")
endif()

# --filter matches test function names in addition to file paths.
file(MAKE_DIRECTORY "${WORK}/filter_suite")
file(WRITE "${WORK}/filter_suite/test_plain.mu"
     "unit test_plain;\npublic void test_a() { }\npublic void test_b() { }\n")
execute_process(
  COMMAND "${MUC}" test filter_suite --filter test_a --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "filter by function name failed:\n${output}\n${errors}")
endif()
if(NOT "${output}" MATCHES "test_plain.mu:test_a")
  message(FATAL_ERROR "filtered test did not run:\n${output}")
endif()
if("${output}" MATCHES "test_plain.mu:test_b")
  message(FATAL_ERROR "filter ran an unselected test:\n${output}")
endif()

# Invalid signatures are reported as diagnostics instead of falling back to a
# program-mode link failure.
file(MAKE_DIRECTORY "${WORK}/param_suite")
file(WRITE "${WORK}/param_suite/test_param.mu"
     "unit test_param;\npublic void test_param(int x) { }\n")
execute_process(
  COMMAND "${MUC}" test param_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 1
  "test function 'test_param' must take no parameters")
if("${output}${errors}" MATCHES "WinMain")
  message(FATAL_ERROR "parameter rejection leaked a WinMain link error:\n${output}\n${errors}")
endif()

file(MAKE_DIRECTORY "${WORK}/return_suite")
file(WRITE "${WORK}/return_suite/test_long.mu"
     "unit test_long;\npublic long test_x() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" test return_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 1
  "test function 'test_x' must return void or int")
if("${output}${errors}" MATCHES "WinMain")
  message(FATAL_ERROR "return-type rejection leaked a WinMain link error:\n${output}\n${errors}")
endif()

# -I, --define and --release are forwarded to test discovery and harnesses.
file(MAKE_DIRECTORY "${WORK}/incdir")
file(WRITE "${WORK}/incdir/mylib.mu" "unit mylib;\npublic int lib_val() { return 1; }\n")
file(MAKE_DIRECTORY "${WORK}/option_suite")
file(WRITE "${WORK}/option_suite/test_opts.mu"
     "unit test_opts;\nuse mylib;\npublic void test_one() { }\n")
execute_process(
  COMMAND "${MUC}" test option_suite -I incdir --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_opts.mu:test_one")

file(MAKE_DIRECTORY "${WORK}/define_suite")
file(WRITE "${WORK}/define_suite/test_define.mu"
     "unit test_define;\nuse std.comptime;\n#if is_defined(\"FEATURE\") {\npublic void test_feature() { }\n}\n")
execute_process(
  COMMAND "${MUC}" test define_suite --define FEATURE=1 --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_define.mu:test_feature")

file(MAKE_DIRECTORY "${WORK}/release_suite")
file(WRITE "${WORK}/release_suite/test_profile.mu"
     "unit test_profile;\nuse std.comptime;\n#if is_debug_build {\npublic void test_dbg() { }\n}\n#else {\npublic void test_rel() { }\n}\n")
execute_process(
  COMMAND "${MUC}" test release_suite --release --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_profile.mu:test_rel")

# A file path passed to muc test is diagnosed as "not a directory", not "does not exist".
file(WRITE "${WORK}/plain.mu" "unit plain;\nint main() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" test plain.mu --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 1 "is not a directory")

# A test found from a parent directory keeps its file-stem unit name, so a default
# visibility test function in a public unit is reachable without an explicit `public`.
file(MAKE_DIRECTORY "${WORK}/nested_root/area")
file(WRITE "${WORK}/nested_root/area/test_solo.mu"
     "public unit;\nint test_solo() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" test nested_root --filter solo --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_solo.mu:test_solo")

# `"private unit"` inside a string literal is not a unit header: the test file must not be
# rewritten as a private unit.
file(MAKE_DIRECTORY "${WORK}/string_suite")
file(WRITE "${WORK}/string_suite/test_str.mu"
     "public unit;\nint test_str() {\n    String s = \"private unit\";\n    return if s.length() > 0 { 0 } else { 1 };\n}\n")
execute_process(
  COMMAND "${MUC}" test string_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_str.mu:test_str")

# A generic test_* function cannot be called without type arguments and is not listed.
file(MAKE_DIRECTORY "${WORK}/generic_suite")
file(WRITE "${WORK}/generic_suite/test_generic.mu"
     "public unit;\nint test_generic<T>() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" test generic_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "skipped: no tests")

# Default-visibility test functions in a private unit are discovered and run; a failing one
# fails the run instead of being silently skipped.
file(MAKE_DIRECTORY "${WORK}/private_default_suite")
file(WRITE "${WORK}/private_default_suite/test_privdef.mu"
     "private unit;\nint test_ok() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" test private_default_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 0 "test_privdef.mu:test_ok")
if(NOT "${output}" MATCHES "1 passed, 0 failed")
  message(FATAL_ERROR "skipped tests were counted as passed:\n${output}\n${errors}")
endif()

file(MAKE_DIRECTORY "${WORK}/private_fail_suite")
file(WRITE "${WORK}/private_fail_suite/test_privfail.mu"
     "private unit;\nint test_bad() { return 5; }\n")
execute_process(
  COMMAND "${MUC}" test private_fail_suite --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
expect_status_and_output("${status}" "${output}" "${errors}" 1
  "FAIL: .*test_privfail.mu:test_bad")

file(REMOVE_RECURSE "${WORK}")
