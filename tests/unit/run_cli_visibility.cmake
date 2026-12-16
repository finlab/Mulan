# Verify library-boundary visibility: internal declarations stay in their
# declaring library even when the unit itself is public; public declarations
# remain reachable across libraries.
if(NOT DEFINED MUC OR NOT DEFINED WORK)
  message(FATAL_ERROR "MUC and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

file(MAKE_DIRECTORY "${WORK}/vis/libA")
file(WRITE "${WORK}/vis/libA/libA_sym.mu"
     "public unit libA_sym;\ninternal int hidden_fn() { return 1; }\npublic int pub_fn() { return 2; }\n")
file(WRITE "${WORK}/vis/libB_use.mu"
     "unit libB_use;\nuse libA.libA_sym;\nint main() { return hidden_fn() - 1; }\n")
execute_process(
  COMMAND "${MUC}" --check libB_use.mu -I .
  WORKING_DIRECTORY "${WORK}/vis" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "internal function was callable across libraries")
endif()
if(NOT "${output}${errors}" MATCHES "unknown function 'hidden_fn'")
  message(FATAL_ERROR "unexpected cross-library internal diagnostic:\n${output}\n${errors}")
endif()
file(WRITE "${WORK}/vis/libB_pub.mu"
     "unit libB_pub;\nuse libA.libA_sym;\nint main() { return pub_fn() - 2; }\n")
execute_process(
  COMMAND "${MUC}" --check libB_pub.mu -I .
  WORKING_DIRECTORY "${WORK}/vis" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "public function was not reachable across libraries:\n${output}\n${errors}")
endif()
file(WRITE "${WORK}/vis/libA/libA_same.mu"
     "unit libA_same;\nuse libA.libA_sym;\nint main() { return hidden_fn() - 1; }\n")
execute_process(
  COMMAND "${MUC}" --check libA/libA_same.mu -I .
  WORKING_DIRECTORY "${WORK}/vis" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "same-library internal function was rejected:\n${output}\n${errors}")
endif()

file(REMOVE_RECURSE "${WORK}")
