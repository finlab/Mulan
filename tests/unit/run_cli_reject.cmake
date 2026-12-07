# Run a CLI invocation that must fail with a specific status and message.
# Inputs: MUC, ARGS (;-list), EXPECT_STATUS, EXPECT_REGEX, optional FORBIDDEN_FILE.
execute_process(
  COMMAND "${MUC}" ${ARGS}
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL EXPECT_STATUS)
  message(FATAL_ERROR
          "expected exit ${EXPECT_STATUS}, got ${status}:\n${output}\n${errors}")
endif()
if(NOT "${output}${errors}" MATCHES "${EXPECT_REGEX}")
  message(FATAL_ERROR
          "output does not match '${EXPECT_REGEX}':\n${output}\n${errors}")
endif()
if(FORBIDDEN_FILE AND EXISTS "${FORBIDDEN_FILE}")
  message(FATAL_ERROR "unexpected artifact: ${FORBIDDEN_FILE}")
endif()