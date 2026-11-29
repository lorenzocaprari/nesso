add_executable(batch_plan_test batch_plan_test.cpp)
target_link_libraries(batch_plan_test PRIVATE nesso_options nesso_embed
                                              Catch2::Catch2WithMain)
# Catch2 branches in this harness sit under the tree-wide branch floor.
# batch_plan.cpp stays instrumented.
target_compile_options(batch_plan_test
                       PRIVATE ${NESSO_TEST_NO_COVERAGE_OPTIONS})
add_test(NAME batch_plan_test COMMAND batch_plan_test)

add_executable(hidden_states_shape_test hidden_states_shape_test.cpp)
target_link_libraries(hidden_states_shape_test
                      PRIVATE nesso_options nesso_embed Catch2::Catch2WithMain)
target_compile_options(hidden_states_shape_test
                       PRIVATE ${NESSO_TEST_NO_COVERAGE_OPTIONS})
add_test(NAME hidden_states_shape_test COMMAND hidden_states_shape_test)

add_executable(onnx_embedder_test onnx_embedder_test.cpp)
target_link_libraries(onnx_embedder_test PRIVATE nesso_options nesso_embed
                                                 Catch2::Catch2WithMain)
target_compile_definitions(onnx_embedder_test PRIVATE ${NESSO_MODEL_TEST_DEFS})
# Skips when models/ is absent. An instrumented skip would record no hits and
# fail the floor.
target_compile_options(onnx_embedder_test
                       PRIVATE ${NESSO_TEST_NO_COVERAGE_OPTIONS})
add_test(NAME onnx_embedder_test COMMAND $<TARGET_FILE:onnx_embedder_test>
                                         ${NESSO_MODEL_TEST_ARGS})

add_executable(session_pool_test session_pool_test.cpp)
target_link_libraries(session_pool_test PRIVATE nesso_options nesso_embed
                                                Catch2::Catch2WithMain)
target_compile_definitions(session_pool_test PRIVATE ${NESSO_MODEL_TEST_DEFS})
target_compile_options(session_pool_test
                       PRIVATE ${NESSO_TEST_NO_COVERAGE_OPTIONS})
add_test(NAME session_pool_test COMMAND $<TARGET_FILE:session_pool_test>
                                        ${NESSO_MODEL_TEST_ARGS})
add_executable(amx_guard_test amx_guard_test.cpp)
target_link_libraries(amx_guard_test PRIVATE nesso_options nesso_embed
                                             Catch2::Catch2WithMain)
add_test(NAME amx_guard_test COMMAND amx_guard_test)
add_executable(inference_wave_test inference_wave_test.cpp)
target_link_libraries(inference_wave_test PRIVATE nesso_options nesso_embed
                                                  Catch2::Catch2WithMain)
add_test(NAME inference_wave_test COMMAND inference_wave_test)
set_tests_properties(
  batch_plan_test hidden_states_shape_test onnx_embedder_test session_pool_test
  amx_guard_test inference_wave_test PROPERTIES LABELS unit)
# Fake /proc /sys /cgroup trees — POSIX only.
if(NOT WIN32)
  add_executable(session_policy_test session_policy_test.cpp)
  target_link_libraries(session_policy_test PRIVATE nesso_options nesso_embed
                                                    Catch2::Catch2WithMain)
  add_test(NAME session_policy_test COMMAND session_policy_test)
  set_tests_properties(session_policy_test PROPERTIES LABELS unit)
else()
  add_executable(session_policy_win32_test session_policy_win32_test.cpp)
  target_link_libraries(
    session_policy_win32_test PRIVATE nesso_options nesso_embed
                                      Catch2::Catch2WithMain)
  add_test(NAME session_policy_win32_test COMMAND session_policy_win32_test)
  set_tests_properties(session_policy_win32_test PROPERTIES LABELS unit)
endif()
# ctest -L tsan. The wave uses stand-in results, not an ONNX Runtime session.
set_property(
  TEST inference_wave_test
  APPEND
  PROPERTY LABELS tsan)
