# Verify compiler boundary diagnostics: prelude/exception mode and lexical
# error cascade behavior.
if(NOT DEFINED MUC OR NOT DEFINED CC OR NOT DEFINED WORK)
  message(FATAL_ERROR "MUC, CC and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# --eh=none compiles the empty program without the throwing implicit prelude, while
# explicit user throw/try is still rejected with E_EH_DISABLED.
file(WRITE "${WORK}/empty.mu" "unit empty;\nint main() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" --check empty.mu --eh=none
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "--eh=none rejected the empty program:\n${output}\n${errors}")
endif()
execute_process(
  COMMAND "${MUC}" build empty.mu --eh=none --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "--eh=none build of the empty program failed:\n${output}\n${errors}")
endif()
file(WRITE "${WORK}/throws.mu"
     "unit throws;\nint main() { throw new InvalidOperationException(); return 0; }\n")
execute_process(
  COMMAND "${MUC}" --check throws.mu --eh=none
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "--eh=none accepted a user throw")
endif()
if(NOT "${output}${errors}" MATCHES "E_EH_DISABLED")
  message(FATAL_ERROR "user throw did not report E_EH_DISABLED:\n${output}\n${errors}")
endif()

# A lexical error in the entry unit does not produce spurious cyclic-use diagnostics;
# a real dependency cycle is still reported.
file(WRITE "${WORK}/lex_cycle.mu"
     "unit lex_cycle;\nuse cstd.stdio;\nint main() { return '\\q' as int; }\n")
execute_process(
  COMMAND "${MUC}" --check lex_cycle.mu
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "lexical error was accepted")
endif()
if(NOT "${output}${errors}" MATCHES "E_LEX_INVALID_ESCAPE")
  message(FATAL_ERROR "lexical error was not reported:\n${output}\n${errors}")
endif()
if("${output}${errors}" MATCHES "cyclic 'use'")
  message(FATAL_ERROR "lexical error produced a spurious cyclic-use diagnostic:\n${output}\n${errors}")
endif()
file(WRITE "${WORK}/cycle_a.mu" "unit cycle_a;\nuse cycle_b;\nint main() { return 0; }\n")
file(WRITE "${WORK}/cycle_b.mu" "unit cycle_b;\nuse cycle_a;\npublic int f() { return 1; }\n")
execute_process(
  COMMAND "${MUC}" --check cycle_a.mu
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "dependency cycle was accepted")
endif()
if(NOT "${output}${errors}" MATCHES "cyclic 'use'")
  message(FATAL_ERROR "real dependency cycle was not reported:\n${output}\n${errors}")
endif()

# An empty -o value is a usage error instead of falling back to the default output name.
file(MAKE_DIRECTORY "${WORK}/emptyout")
file(WRITE "${WORK}/emptyout/out.mu" "unit out;\nint main() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" build out.mu -o "" --cc "${CC}"
  WORKING_DIRECTORY "${WORK}/emptyout" RESULT_VARIABLE status OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "empty -o was accepted:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "-o requires a non-empty output path")
  message(FATAL_ERROR "empty -o did not report a usage error:\n${output}\n${errors}")
endif()
if(EXISTS "${WORK}/emptyout/a.exe" OR EXISTS "${WORK}/emptyout/a.out")
  message(FATAL_ERROR "empty -o still produced a default output file")
endif()
file(WRITE "${WORK}/out.mu" "unit out;\nint main() { return 0; }\n")

# A missing --cc toolchain is reported with the muc: prefix instead of shell text.
execute_process(
  COMMAND "${MUC}" build out.mu -o nosuch.exe --cc muc_no_such_compiler_xyz
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "missing --cc was accepted:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "muc: cannot run linker 'muc_no_such_compiler_xyz'")
  message(FATAL_ERROR "missing --cc was not reported with the muc prefix:\n${output}\n${errors}")
endif()

# An invalid string escape is diagnosed once, by the lexer, pointing at the escape itself.
file(WRITE "${WORK}/bad_escape.mu"
     "unit bad_escape;\nconst String s = \"a\\q\";\nint main() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" --check bad_escape.mu
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "invalid escape was accepted:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "E_LEX_INVALID_ESCAPE")
  message(FATAL_ERROR "invalid escape was not reported by the lexer:\n${output}\n${errors}")
endif()
if("${output}${errors}" MATCHES "E_SEMA_UNSUPPORTED")
  message(FATAL_ERROR "invalid escape was reported twice:\n${output}\n${errors}")
endif()

# -o pointing at an existing directory is rejected instead of letting the linker create a
# sibling "<dir>.exe".
file(MAKE_DIRECTORY "${WORK}/odir")
execute_process(
  COMMAND "${MUC}" build out.mu -o odir --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "-o directory was accepted:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "is a directory")
  message(FATAL_ERROR "-o directory did not report a clear error:\n${output}\n${errors}")
endif()
if(EXISTS "${WORK}/odir.exe")
  message(FATAL_ERROR "-o directory created a sibling odir.exe")
endif()

# A non-ASCII source path reaches the front end normally (diagnostics, not an internal
# codecvt failure).
file(WRITE "${WORK}/测试文件.mu" "unit abc;\nint main() { return 0; }\n")
execute_process(
  COMMAND "${MUC}" --check "测试文件.mu"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "non-ASCII source path was accepted")
endif()
if("${output}${errors}" MATCHES "internal error")
  message(FATAL_ERROR "non-ASCII source path reported an internal error:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "E_UNIT_NAME_INVALID")
  message(FATAL_ERROR "non-ASCII source path was not diagnosed normally:\n${output}\n${errors}")
endif()

# --define preserves non-ASCII UTF-8 values.
execute_process(
  COMMAND "${MUC}" --dump-config --define "X=中文"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "--define with UTF-8 value failed:\n${output}\n${errors}")
endif()
if(NOT "${output}" MATCHES "define.X = \"中文\"")
  message(FATAL_ERROR "--define with UTF-8 value was mangled:\n${output}")
endif()

file(REMOVE_RECURSE "${WORK}")
