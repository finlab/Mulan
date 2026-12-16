# Verify --dump-config escaping and --define name validation.
if(NOT DEFINED MUC)
  message(FATAL_ERROR "MUC is required")
endif()
execute_process(
  COMMAND "${MUC}" --dump-config --define "X=a\"b"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "--dump-config failed:\n${output}\n${errors}")
endif()
string(FIND "${output}" "define.X = \"a\\\"b\"" found)
if(found EQUAL -1)
  message(FATAL_ERROR "define value quote was not escaped:\n${output}")
endif()

foreach(bad_name a-b a.b "a b")
  execute_process(
    COMMAND "${MUC}" --dump-config --define "${bad_name}=1"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(NOT status EQUAL 2)
    message(FATAL_ERROR "define name '${bad_name}' was accepted (status ${status})")
  endif()
  if(NOT "${output}${errors}" MATCHES "invalid define name")
    message(FATAL_ERROR "unexpected diagnostic for '${bad_name}':\n${output}\n${errors}")
  endif()
endforeach()

execute_process(
  COMMAND "${MUC}" --dump-config --define ok_name=1
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "valid define name was rejected:\n${output}\n${errors}")
endif()
