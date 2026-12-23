# Debug info for a program with an enum local at -O1: the build must succeed, the enum
# type DIE belongs to its declaring file, and subprograms are scoped to the compile unit.
# Inputs: MUC, ENTRY, EXE, CC.
execute_process(
  COMMAND "${MUC}" --dump-llvm -O1 "${ENTRY}"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "--dump-llvm -O1 failed (${status}):\n${output}\n${errors}")
endif()
string(REPLACE "\n" " " flat "${output}")
if(NOT flat MATCHES "DW_TAG_enumeration_type, name: \"E\", file: !([0-9]+)")
  message(FATAL_ERROR "missing enum DICompositeType:\n${output}")
endif()
set(enum_file "!${CMAKE_MATCH_1} = !DIFile(filename: \"debug_enum.mu\"")
string(FIND "${flat}" "${enum_file}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "enum DIE does not use its declaring file:\n${output}")
endif()
if(NOT flat MATCHES "!DISubprogram\\(name: \"main\", scope: null")
  message(FATAL_ERROR "subprogram scope is not the compile unit:\n${output}")
endif()
# The invalid-scope crash was heap-layout dependent; compile a few times.
foreach(i RANGE 1 5)
  execute_process(
    COMMAND "${MUC}" build "${ENTRY}" -o "${EXE}" -O1 --cc "${CC}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "debug -O1 build failed:\n${output}\n${errors}")
  endif()
endforeach()
