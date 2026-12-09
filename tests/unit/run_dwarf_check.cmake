# End-to-end DWARF check: build the fixture with -g and inspect the linked exe.
execute_process(
  COMMAND "${MUC}" build "${ENTRY}" -o "${EXE}" --release -O0 -g --cc "${CC}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "debug build failed (${status}):\n${output}\n${errors}")
endif()

# Mach-O keeps DWARF in the object files; muc build -g produces a .dSYM bundle.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  get_filename_component(DWARF_EXE_NAME "${EXE}" NAME)
  set(DWARF_INPUT "${EXE}.dSYM/Contents/Resources/DWARF/${DWARF_EXE_NAME}")
else()
  set(DWARF_INPUT "${EXE}")
endif()

execute_process(
  COMMAND "${DWARFDUMP}" --debug-info --name=muc_dbg_pick --show-children "${DWARF_INPUT}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "llvm-dwarfdump failed (${status}):\n${output}\n${errors}")
endif()
set(REQUIRED
  "DW_TAG_subprogram"
  "DW_AT_name\t(\"muc_dbg_pick\")"
  "DW_TAG_formal_parameter"
  "DW_AT_name\t(\"muc_dbg_p\")"
  "DW_AT_name\t(\"muc_dbg_q\")"
  "DW_TAG_variable"
  "DW_AT_name\t(\"muc_dbg_total\")")
foreach(pattern IN LISTS REQUIRED)
  string(FIND "${output}" "${pattern}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "missing '${pattern}' in dwarfdump:\n${output}")
  endif()
endforeach()

execute_process(
  COMMAND "${DWARFDUMP}" --debug-info "${DWARF_INPUT}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "full dwarfdump failed (${status}):\n${output}\n${errors}")
endif()
set(REQUIRED
  "DW_TAG_structure_type"
  "DW_AT_name\t(\"Point\")"
  "DW_TAG_member"
  "DW_AT_name\t(\"x\")"
  "DW_TAG_base_type"
  "DW_ATE_signed"
  "DW_AT_name\t(\"Pick\")"
  "DW_AT_name\t(\"Pick.Some\")"
  "DW_TAG_union_type"
  "DW_TAG_subroutine_type")
foreach(pattern IN LISTS REQUIRED)
  string(FIND "${output}" "${pattern}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "missing '${pattern}' in full dwarfdump:\n${output}")
  endif()
endforeach()