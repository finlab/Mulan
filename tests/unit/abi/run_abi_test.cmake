# The Mulan object references symbols defined in the C helper, so the driver's
# standalone link must fail after it has emitted this test's object.
file(REMOVE "${OUTPUT}.o")
execute_process(
  COMMAND "${MUC}" build "${SOURCE}" -o "${OUTPUT}" --cc "${CC}"
  RESULT_VARIABLE muc_status
  OUTPUT_VARIABLE muc_out
  ERROR_VARIABLE muc_err)
if(muc_status EQUAL 0 OR NOT EXISTS "${OUTPUT}.o")
  message(FATAL_ERROR "Expected an object requiring the C helper:\n${muc_out}\n${muc_err}")
endif()
execute_process(
  COMMAND "${MUC}" --eh-runtime-objects --cc "${CC}"
  RESULT_VARIABLE runtime_status
  OUTPUT_VARIABLE runtime_out
  ERROR_VARIABLE runtime_err)
if(NOT runtime_status EQUAL 0)
  message(FATAL_ERROR "Cannot obtain the exception runtime objects:\n${runtime_err}")
endif()
string(REPLACE "\r\n" "\n" runtime_out "${runtime_out}")
string(REPLACE "\n" ";" runtime_objects "${runtime_out}")
list(REMOVE_ITEM runtime_objects "")
execute_process(
  COMMAND "${CC}" "${OUTPUT}.o" "${HELPER}" ${runtime_objects} -o "${OUTPUT}"
  RESULT_VARIABLE link_status)
if(NOT link_status EQUAL 0)
  message(FATAL_ERROR "C link failed: ${link_status}")
endif()
execute_process(COMMAND "${OUTPUT}" RESULT_VARIABLE run_status)
if(NOT run_status EQUAL 0)
  message(FATAL_ERROR "C interop probe failed with exit code ${run_status}")
endif()
