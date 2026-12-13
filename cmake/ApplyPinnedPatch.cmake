get_filename_component(source_parent "${SOURCE_DIR}" DIRECTORY)
# The extracted archive can be inside the application's Git worktree. Apply
# paths relative to the archive, never relative to that parent repository.
set(ENV{GIT_CEILING_DIRECTORIES} "${source_parent}")
execute_process(
  COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${PATCH_FILE}"
  WORKING_DIRECTORY "${SOURCE_DIR}"
  RESULT_VARIABLE already_applied
  OUTPUT_QUIET ERROR_QUIET
)
if(NOT already_applied EQUAL 0)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply "${PATCH_FILE}"
    WORKING_DIRECTORY "${SOURCE_DIR}"
    COMMAND_ERROR_IS_FATAL ANY
  )
endif()
