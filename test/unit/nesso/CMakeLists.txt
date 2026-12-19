add_executable(model_paths_test model_paths_test.cpp)
add_test(NAME model_paths_test COMMAND model_paths_test)
target_link_libraries(model_paths_test PRIVATE nesso_options nesso_lib
                                               Catch2::Catch2WithMain)

add_executable(nesso_facade_test nesso_facade_test.cpp)
add_test(NAME nesso_facade_test COMMAND nesso_facade_test)
target_link_libraries(
  nesso_facade_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                            Catch2::Catch2WithMain)
target_compile_definitions(
  nesso_facade_test PRIVATE NESSO_TEST_FIXTURES="${NESSO_TEST_FIXTURES}"
                            ${NESSO_MODEL_TEST_DEFS})

add_executable(error_test error_test.cpp)
add_test(NAME error_test COMMAND error_test)
target_link_libraries(
  error_test PRIVATE nesso_options nesso_lib nesso_parser nesso_embed
                     nesso_core Catch2::Catch2WithMain)

add_executable(trace_test trace_test.cpp)
add_test(NAME trace_test COMMAND trace_test)
target_link_libraries(trace_test PRIVATE nesso_options nesso_lib
                                         Catch2::Catch2WithMain)
# The harness only redirects stderr. trace.cpp stays in the coverage floor.
target_compile_options(trace_test PRIVATE -fno-profile-arcs -fno-test-coverage)

add_executable(nesso_flush_test nesso_flush_test.cpp)
add_test(NAME nesso_flush_test COMMAND nesso_flush_test)
target_link_libraries(
  nesso_flush_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                           Catch2::Catch2WithMain)
# The harness throws and returns embed errors so nesso.cpp's flush edges run.
# gcc expands --coverage after -fno-profile-arcs, and _GLIBCXX_ASSERTIONS then
# adds uncoverable branches that drop the branch floor. Strip those flags for
# this harness only. nesso.cpp stays in the floor.
set_property(
  TARGET nesso_flush_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(render_json_test render_json_test.cpp)
add_test(NAME render_json_test COMMAND render_json_test)
target_link_libraries(render_json_test PRIVATE nesso_cli Catch2::Catch2WithMain)
# Catch2 checks add uncoverable branches. render_json.cpp stays in the floor.
set_property(
  TARGET render_json_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(render_text_test render_text_test.cpp)
add_test(NAME render_text_test COMMAND render_text_test)
target_link_libraries(render_text_test PRIVATE nesso_cli Catch2::Catch2WithMain)

add_executable(trace_follow_test trace_follow_test.cpp)
add_test(NAME trace_follow_test COMMAND trace_follow_test)
target_link_libraries(trace_follow_test PRIVATE nesso_options nesso_lib
                                                Catch2::Catch2WithMain)

add_executable(check_stdout_test check_stdout_test.cpp)
add_test(NAME check_stdout_test COMMAND check_stdout_test)
target_link_libraries(check_stdout_test PRIVATE nesso_cli
                                                Catch2::Catch2WithMain)

add_executable(live_view_test live_view_test.cpp)
add_test(NAME live_view_test COMMAND live_view_test)
target_link_libraries(live_view_test PRIVATE nesso_cli Catch2::Catch2WithMain)

add_executable(grep_observer_test grep_observer_test.cpp)
add_test(NAME grep_observer_test COMMAND grep_observer_test)
target_link_libraries(
  grep_observer_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                             Catch2::Catch2WithMain)

add_executable(grep_trace_test grep_trace_test.cpp)
add_test(NAME grep_trace_test COMMAND grep_trace_test)
target_link_libraries(
  grep_trace_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                          Catch2::Catch2WithMain)

add_executable(nesso_group_test nesso_group_test.cpp)
add_test(NAME nesso_group_test COMMAND nesso_group_test)
target_link_libraries(
  nesso_group_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                           Catch2::Catch2WithMain)

add_executable(field_filter_test field_filter_test.cpp)
add_test(NAME field_filter_test COMMAND field_filter_test)
target_link_libraries(
  field_filter_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                            Catch2::Catch2WithMain)

add_executable(identifier_grep_test identifier_grep_test.cpp)
add_test(NAME identifier_grep_test COMMAND identifier_grep_test)
target_link_libraries(
  identifier_grep_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                               Catch2::Catch2WithMain)

add_executable(prepared_grep_test prepared_grep_test.cpp)
add_test(NAME prepared_grep_test COMMAND prepared_grep_test)
target_link_libraries(
  prepared_grep_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                             Catch2::Catch2WithMain)

add_executable(grep_session_test grep_session_test.cpp)
add_test(NAME grep_session_test COMMAND grep_session_test)
target_link_libraries(
  grep_session_test PRIVATE nesso_options nesso_cli nesso_lib nesso_embed
                            nesso_core Catch2::Catch2WithMain)

add_executable(lexical_search_test lexical_search_test.cpp)
add_test(NAME lexical_search_test COMMAND lexical_search_test)
target_link_libraries(
  lexical_search_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                              Catch2::Catch2WithMain)

add_executable(nesso_overview_test nesso_overview_test.cpp)
add_test(NAME nesso_overview_test COMMAND nesso_overview_test)
target_link_libraries(nesso_overview_test PRIVATE nesso_options nesso_lib
                                                  Catch2::Catch2WithMain)

add_executable(overview_render_test overview_render_test.cpp)
add_test(NAME overview_render_test COMMAND overview_render_test)
target_link_libraries(overview_render_test PRIVATE nesso_cli
                                                   Catch2::Catch2WithMain)
# Catch2 checks add uncoverable branches. The library code these call stays in
# the floor.
set_property(
  TARGET nesso_overview_test overview_render_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(scan_threads_test scan_threads_test.cpp)
add_test(NAME scan_threads_test COMMAND scan_threads_test)
target_link_libraries(
  scan_threads_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                            Catch2::Catch2WithMain)

add_executable(thread_count_test thread_count_test.cpp)
add_test(NAME thread_count_test COMMAND thread_count_test)
target_link_libraries(thread_count_test PRIVATE nesso_options nesso_cli
                                                Catch2::Catch2WithMain)

add_executable(mcp_protocol_test mcp_protocol_test.cpp)
add_test(NAME mcp_protocol_test COMMAND mcp_protocol_test)
target_link_libraries(mcp_protocol_test PRIVATE nesso_mcp
                                                Catch2::Catch2WithMain)

add_executable(mcp_serve_test mcp_serve_test.cpp)
add_test(NAME mcp_serve_test COMMAND mcp_serve_test)
target_link_libraries(mcp_serve_test PRIVATE nesso_mcp Catch2::Catch2WithMain)

add_executable(mcp_render_test mcp_render_test.cpp)
add_test(NAME mcp_render_test COMMAND mcp_render_test)
target_link_libraries(mcp_render_test PRIVATE nesso_cli Catch2::Catch2WithMain)

add_executable(mcp_tools_test mcp_tools_test.cpp)
add_test(NAME mcp_tools_test COMMAND mcp_tools_test)
target_link_libraries(
  mcp_tools_test PRIVATE nesso_options nesso_cli nesso_embed nesso_core
                         Catch2::Catch2WithMain)
# Catch2 checks add uncoverable branches. The library code these call stays in
# the floor.
set_property(
  TARGET mcp_protocol_test mcp_render_test mcp_serve_test mcp_tools_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(cache_keys_test cache_keys_test.cpp)
add_test(NAME cache_keys_test COMMAND cache_keys_test)
target_link_libraries(
  cache_keys_test PRIVATE nesso_options nesso_cli nesso_lib nesso_embed
                          nesso_core Catch2::Catch2WithMain)
set_property(
  TARGET cache_keys_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(build_identity_test build_identity_test.cpp)
add_test(NAME build_identity_test COMMAND build_identity_test)
target_link_libraries(build_identity_test PRIVATE nesso_options nesso_lib
                                                  Catch2::Catch2WithMain)
set_property(
  TARGET build_identity_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(cli_parser_test cli_parser_test.cpp)
add_test(NAME cli_parser_test COMMAND cli_parser_test)
target_link_libraries(cli_parser_test PRIVATE nesso_options nesso_cli
                                              Catch2::Catch2WithMain)
set_property(
  TARGET cli_parser_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

add_executable(cli_messages_test cli_messages_test.cpp)
add_test(NAME cli_messages_test COMMAND cli_messages_test)
target_link_libraries(cli_messages_test PRIVATE nesso_options nesso_cli
                                                Catch2::Catch2WithMain)

add_executable(nesso_cache_test nesso_cache_test.cpp)
add_test(NAME nesso_cache_test COMMAND nesso_cache_test)
target_include_directories(nesso_cache_test
                           PRIVATE "${CMAKE_SOURCE_DIR}/src/nesso")
target_link_libraries(
  nesso_cache_test PRIVATE nesso_options nesso_lib nesso_embed nesso_core
                           nesso_parser Catch2::Catch2WithMain)
set_property(
  TARGET nesso_cache_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_CURRENT_SOURCE_DIR}/strip-coverage-flags")

set_tests_properties(
  nesso_cache_test
  build_identity_test
  cli_messages_test
  cli_parser_test
  cache_keys_test
  model_paths_test
  nesso_facade_test
  error_test
  trace_test
  nesso_flush_test
  nesso_group_test
  field_filter_test
  identifier_grep_test
  prepared_grep_test
  grep_session_test
  lexical_search_test
  nesso_overview_test
  overview_render_test
  render_json_test
  render_text_test
  check_stdout_test
  live_view_test
  grep_observer_test
  grep_trace_test
  scan_threads_test
  thread_count_test
  mcp_protocol_test
  mcp_render_test
  mcp_serve_test
  mcp_tools_test
  PROPERTIES LABELS unit)
# ctest -L tsan. The scan uses a stand-in embedder, not an ONNX Runtime session.
set_property(
  TEST scan_threads_test
  APPEND
  PROPERTY LABELS tsan)
