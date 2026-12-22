# Verify std.time/std.datetime core binaries do not embed the tzdata table,
# while a program importing std.datetime.tz does. The table header starts with
# ASCII "MTZ1" (hex 4d 54 5a 31).
if(NOT DEFINED MUC OR NOT DEFINED CC OR NOT DEFINED WORK OR NOT DEFINED LIBS OR NOT DEFINED SRC)
  message(FATAL_ERROR "MUC, CC, WORK, LIBS and SRC are required")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
  COMMAND "${MUC}" -I "${LIBS}" build "${SRC}/stdlib_datetime_core.mu"
          -o "${WORK}/datetime_core${EXT}" --run --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE core_status
  OUTPUT_VARIABLE core_out ERROR_VARIABLE core_err)
if(NOT core_status EQUAL 0)
  message(FATAL_ERROR "core datetime build/run failed:\n${core_out}\n${core_err}")
endif()
file(READ "${WORK}/datetime_core${EXT}" core_hex HEX)
string(FIND "${core_hex}" "4d545a31" core_magic)
if(NOT core_magic EQUAL -1)
  message(FATAL_ERROR "core std.datetime binary unexpectedly embeds the MTZ1 tzdata table")
endif()

execute_process(
  COMMAND "${MUC}" -I "${LIBS}" build "${SRC}/stdlib_datetime_tz.mu"
          -o "${WORK}/datetime_tz${EXT}" --run --cc "${CC}"
  WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE tz_status
  OUTPUT_VARIABLE tz_out ERROR_VARIABLE tz_err)
if(NOT tz_status EQUAL 0)
  message(FATAL_ERROR "tz datetime build/run failed:\n${tz_out}\n${tz_err}")
endif()
file(READ "${WORK}/datetime_tz${EXT}" tz_hex HEX)
string(FIND "${tz_hex}" "4d545a31" tz_magic)
if(tz_magic EQUAL -1)
  message(FATAL_ERROR "std.datetime.tz binary is missing the embedded MTZ1 tzdata table")
endif()

file(REMOVE_RECURSE "${WORK}")
