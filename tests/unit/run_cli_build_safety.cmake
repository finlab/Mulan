# Verify that `muc build` never overwrites sources, never deletes a user object
# file, and reports a missing output directory as a user error.
if(NOT DEFINED MUC OR NOT DEFINED CC OR NOT DEFINED WORK)
  message(FATAL_ERROR "MUC, CC and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/src")

set(dep_content "unit dep2lib;\npublic int f() { return 1; }\n")
file(WRITE "${WORK}/src/dep2lib.mu" "${dep_content}")
file(WRITE "${WORK}/src/dep2main.mu"
     "unit dep2main;\nuse dep2lib;\nint main() { return f() - 1; }\n")

foreach(target dep2lib.mu dep2main.mu)
  execute_process(
    COMMAND "${MUC}" build dep2main.mu -o "${target}" --cc "${CC}"
    WORKING_DIRECTORY "${WORK}/src"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(status EQUAL 0)
    message(FATAL_ERROR "muc build overwrote source '${target}':\n${output}\n${errors}")
  endif()
  if(NOT "${output}${errors}" MATCHES "is the same as source file")
    message(FATAL_ERROR "unexpected diagnostic for -o '${target}':\n${output}\n${errors}")
  endif()
endforeach()
file(READ "${WORK}/src/dep2lib.mu" dep_after)
if(NOT dep_after STREQUAL dep_content)
  message(FATAL_ERROR "dependency source was modified by a rejected build")
endif()

file(WRITE "${WORK}/src/main.mu" "unit main;\nint main() { return 0; }\n")
file(WRITE "${WORK}/src/main.o" "IMPORTANT USER OBJECT FILE\n")
execute_process(
  COMMAND "${MUC}" build main.mu -o main --cc "${CC}"
  WORKING_DIRECTORY "${WORK}/src"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
  message(FATAL_ERROR "normal build failed:\n${output}\n${errors}")
endif()
file(READ "${WORK}/src/main.o" object_after)
if(NOT object_after STREQUAL "IMPORTANT USER OBJECT FILE\n")
  message(FATAL_ERROR "existing user object file was modified or deleted")
endif()

execute_process(
  COMMAND "${MUC}" build main.mu -o no_such_dir/out.exe --cc "${CC}"
  WORKING_DIRECTORY "${WORK}/src"
  RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(status EQUAL 0)
  message(FATAL_ERROR "build into a missing directory succeeded")
endif()
if(NOT "${output}${errors}" MATCHES "cannot write output file")
  message(FATAL_ERROR "missing-directory error was not a user diagnostic:\n${output}\n${errors}")
endif()
if("${output}${errors}" MATCHES "internal error")
  message(FATAL_ERROR "missing-directory error was reported as an internal error:\n${output}\n${errors}")
endif()

file(WRITE "${WORK}/src/no_main.mu" "unit no_main;\npublic int f() { return 1; }\n")
file(WRITE "${WORK}/src/empty.mu" "")
foreach(source no_main.mu empty.mu)
  execute_process(
    COMMAND "${MUC}" build "${source}" -o no_main_out.exe --cc "${CC}"
    WORKING_DIRECTORY "${WORK}/src"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  if(status EQUAL 0)
    message(FATAL_ERROR "build of '${source}' without main succeeded")
  endif()
  if(NOT "${output}${errors}" MATCHES "no entry point 'main' found")
    message(FATAL_ERROR "missing entry point was not diagnosed for '${source}':\n${output}\n${errors}")
  endif()
  if("${output}${errors}" MATCHES "WinMain|[Ww]inmain")
    message(FATAL_ERROR "missing entry point leaked a platform linker error:\n${output}\n${errors}")
  endif()
endforeach()
file(REMOVE_RECURSE "${WORK}")
