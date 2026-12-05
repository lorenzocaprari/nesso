# NESSO_REQUIRE_BDD=1 turns a missing Go toolchain into a configure error
# instead of silently dropping the black-box specs.
if(NOT DEFINED NESSO_REQUIRE_BDD)
  if("$ENV{NESSO_REQUIRE_BDD}" MATCHES "^(1|ON|on|TRUE|true)$")
    set(NESSO_REQUIRE_BDD ON)
  else()
    set(NESSO_REQUIRE_BDD OFF)
  endif()
endif()

find_program(NESSO_GO_EXECUTABLE go)
if(NOT NESSO_GO_EXECUTABLE)
  if(NESSO_REQUIRE_BDD)
    message(
      FATAL_ERROR "NESSO_REQUIRE_BDD is set but no go toolchain was found")
  endif()
  message(STATUS "go not found: bdd test disabled")
  return()
endif()

# Scenarios run one per logical CPU. NESSO_THREADS=1 keeps each nesso process to
# one session so concurrent scenarios do not oversubscribe the CPUs. Results are
# identical at any thread count. A scenario that sets NESSO_THREADS or passes
# --threads still overrides it. XDG_CACHE_HOME points into the build tree and
# NESSO_CACHE and NESSO_CACHE_MAX_BYTES are cleared, so no scenario touches the
# real user cache whatever the caller's environment. cache.feature points
# XDG_CACHE_HOME into each scenario's own directory.
add_test(
  NAME bdd
  COMMAND "${NESSO_GO_EXECUTABLE}" test -count=1 -timeout 20m ./...
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(
  bdd
  PROPERTIES
    LABELS
    functional
    ENVIRONMENT
    "NESSO_THREADS=1;NESSO_CACHE=;NESSO_CACHE_MAX_BYTES=;XDG_CACHE_HOME=${CMAKE_CURRENT_BINARY_DIR}/xdg-cache;NESSO_BINARY=$<TARGET_FILE:nesso>;NESSO_MODEL_DIR=${CMAKE_SOURCE_DIR}/models;NESSO_FIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/features/testdata"
)
