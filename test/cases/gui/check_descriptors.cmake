# Two runs of the same script, differing in one environment variable.
#
# The claim (docs/consumer-recipes.md section 10): a GUI process may start with descriptors 1 and 2
# closed, and then the next open() in the process takes descriptor 1 - so every printf and every
# console.log is written into that application file. Redirecting 1 and 2 to NUL before the runtime
# starts is the fix.
#
# The two runs are expected to succeed either way; what differs is the file. This driver is the
# assertion, because a ctest case cannot check what a process wrote to its own stdout after closing
# it - the whole point is that the process is no longer writing where ctest can see it.
foreach(_required EXE SCRIPT WORK)
  if(NOT DEFINED ${_required})
    message(FATAL_ERROR "-D${_required}=<path> is required")
  endif()
endforeach()
file(MAKE_DIRECTORY "${WORK}")

set(_trap_file "${WORK}/descriptor-trap.txt")
set(_fixed_file "${WORK}/descriptor-redirected.txt")
file(REMOVE "${_trap_file}" "${_fixed_file}")

# 1. The trap: descriptors closed, then a file opened - which takes descriptor 1.
# REDIRECT is not passed at all in this run: an empty value survives as an empty variable on some
# platforms and is dropped on others, and the trap has to be the same arrangement everywhere.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "GUI_DESCRIPTOR_SENTINEL=${_trap_file}"
          "${EXE}" "${SCRIPT}" 1
  RESULT_VARIABLE _trap_rc
  TIMEOUT 60
  OUTPUT_QUIET ERROR_QUIET)
if(NOT _trap_rc EQUAL 0)
  # A timeout arrives here as the string "Process terminated due to timeout"; saying so is the
  # difference between a 60-second diagnosis and a 180-second mystery.
  message(FATAL_ERROR
    "the trap run exited ${_trap_rc}, expected 0 - the process must survive having no console. "
    "A timeout means a Debug assertion dialog with nowhere to write to, which is what the CRT "
    "report mode in main.cpp is there to prevent.")
endif()
file(SIZE "${_trap_file}" _trap_size)

# 2. The fix: the same arrangement, with 1 and 2 pointed at NUL first.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "GUI_DESCRIPTOR_SENTINEL=${_fixed_file}"
          "GUI_DESCRIPTOR_REDIRECT=1"
          "${EXE}" "${SCRIPT}" 1
  RESULT_VARIABLE _fixed_rc
  TIMEOUT 60
  OUTPUT_QUIET ERROR_QUIET)
if(NOT _fixed_rc EQUAL 0)
  message(FATAL_ERROR "the redirected run exited ${_fixed_rc}, expected 0")
endif()
file(SIZE "${_fixed_file}" _fixed_size)

if(_trap_size EQUAL 0)
  message(FATAL_ERROR
    "the trap run wrote nothing into the file that took descriptor 1 - either the arrangement "
    "changed or the host no longer writes through 1/2, and the recipe in section 10 would be "
    "documenting something that no longer happens")
endif()
if(NOT _fixed_size EQUAL 0)
  message(FATAL_ERROR
    "the redirected run wrote ${_fixed_size} bytes into its own file: descriptors 1/2 were not "
    "redirected, so a GUI process can still corrupt an application file with its diagnostics")
endif()

message(STATUS "gui: descriptors trap=${_trap_size} bytes redirected=${_fixed_size} bytes")
