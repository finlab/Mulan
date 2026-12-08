# Verify -g emits variable/type DI metadata and non-g does not.
execute_process(
  COMMAND "${MUC}" --dump-llvm --release -O0 -g "${ENTRY}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "-g dump failed (${status}):\n${output}\n${errors}")
endif()
set(REQUIRED
  "define i32 @muc_dbg_pick("
  "!DILocalVariable(name: \"muc_dbg_p\", arg: 1"
  "!DILocalVariable(name: \"muc_dbg_q\", arg: 2"
  "!DILocalVariable(name: \"muc_dbg_total\""
  "!DIBasicType(name: \"int\", size: 32, encoding: DW_ATE_signed)"
  "!DIDerivedType(tag: DW_TAG_pointer_type"
  "!DICompositeType(tag: DW_TAG_structure_type, name: \"Point\""
  "!DIDerivedType(tag: DW_TAG_member, name: \"x\""
  "!DIDerivedType(tag: DW_TAG_member, name: \"y\""
  )
foreach(pattern IN LISTS REQUIRED)
  string(FIND "${output}" "${pattern}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "missing required -g metadata '${pattern}':\n${output}")
  endif()
endforeach()
string(FIND "${output}" "#dbg_declare(" has_record)
string(FIND "${output}" "llvm.dbg.declare" has_call)
if(has_record EQUAL -1 AND has_call EQUAL -1)
  message(FATAL_ERROR "missing dbg.declare in -g IR:\n${output}")
endif()

execute_process(
  COMMAND "${MUC}" --dump-llvm --release -O0 "${ENTRY}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "non-g dump failed (${status}):\n${output}\n${errors}")
endif()
set(FORBIDDEN "!DICompileUnit" "!DILocalVariable" "!DIBasicType" "dbg.declare")
foreach(pattern IN LISTS FORBIDDEN)
  string(FIND "${output}" "${pattern}" found)
  if(NOT found EQUAL -1)
    message(FATAL_ERROR "non-g IR contains '${pattern}':\n${output}")
  endif()
endforeach()