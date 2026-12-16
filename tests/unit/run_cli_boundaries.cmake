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
     "unit throws;\nint main() { throw new InvalidOperationError(); return 0; }\n")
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

file(REMOVE_RECURSE "${WORK}")
