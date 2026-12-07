find_package(nlohmann_json CONFIG REQUIRED)

# Generated in the build tree, not under src/, so the digest does not cover
# itself.
configure_file(
  "${PROJECT_SOURCE_DIR}/cmake/nesso_build_identity.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/nesso_build_identity.hpp" @ONLY)

add_library(
  nesso_lib
  build_identity.cpp
  nesso.cpp
  nesso_cache.cpp
  nesso_errors.cpp
  nesso_scan.cpp
  nesso_grep.cpp
  nesso_index.cpp
  nesso_overview.cpp
  nesso_search.cpp
  search_trace.cpp
  search_filter.cpp
  field_filter.cpp
  trace_follow.cpp
  model_paths.cpp
  trace.cpp)
set_target_properties(nesso_lib PROPERTIES OUTPUT_NAME nesso)
# nesso.hpp and error_map.hpp pull parser/core/embed types into the public
# surface, so those libraries stay PUBLIC for dependents that include them.
target_include_directories(
  nesso_lib
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(
  nesso_lib
  PUBLIC nesso_parser nesso_core nesso_embed
  PRIVATE nesso_options nlohmann_json::nlohmann_json)
