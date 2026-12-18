add_executable(distance_test distance_test.cpp)
add_test(NAME distance_test COMMAND distance_test)
target_link_libraries(distance_test PRIVATE nesso_options nesso_core
                                            Catch2::Catch2WithMain)

add_executable(corpus_index_test corpus_index_test.cpp)
add_test(NAME corpus_index_test COMMAND corpus_index_test)
target_include_directories(corpus_index_test
                           PRIVATE "${CMAKE_SOURCE_DIR}/src/core")
target_link_libraries(corpus_index_test PRIVATE nesso_options nesso_core
                                                Catch2::Catch2WithMain)

add_executable(top_k_test top_k_test.cpp)
add_test(NAME top_k_test COMMAND top_k_test)
target_link_libraries(top_k_test PRIVATE nesso_options nesso_core
                                         Catch2::Catch2WithMain)

add_executable(search_oracle_test search_oracle_test.cpp)
add_test(NAME search_oracle_test COMMAND search_oracle_test)
target_link_libraries(search_oracle_test PRIVATE nesso_options nesso_core
                                                 Catch2::Catch2WithMain)

add_executable(dedup_test dedup_test.cpp)
add_test(NAME dedup_test COMMAND dedup_test)
target_include_directories(dedup_test
                           PRIVATE "${CMAKE_SOURCE_DIR}/src/embed/include")
target_link_libraries(dedup_test PRIVATE nesso_core nesso_parser
                                         Catch2::Catch2WithMain)

add_executable(event_types_test event_types_test.cpp)
add_test(NAME event_types_test COMMAND event_types_test)
target_link_libraries(event_types_test PRIVATE nesso_options nesso_core
                                               Catch2::Catch2WithMain)

add_executable(sha256_test sha256_test.cpp)
add_test(NAME sha256_test COMMAND sha256_test)
target_link_libraries(sha256_test PRIVATE nesso_options nesso_core
                                          Catch2::Catch2WithMain)

add_executable(lexical_terms_test lexical_terms_test.cpp)
add_test(NAME lexical_terms_test COMMAND lexical_terms_test)
target_link_libraries(lexical_terms_test PRIVATE nesso_options nesso_core
                                                 Catch2::Catch2WithMain)

add_executable(corpus_lexical_spill_test corpus_lexical_spill_test.cpp)
add_test(NAME corpus_lexical_spill_test COMMAND corpus_lexical_spill_test)
target_include_directories(corpus_lexical_spill_test
                           PRIVATE "${CMAKE_SOURCE_DIR}/src/core")
target_link_libraries(corpus_lexical_spill_test
                      PRIVATE nesso_options nesso_core Catch2::Catch2WithMain)

add_executable(bm25_test bm25_test.cpp)
add_test(NAME bm25_test COMMAND bm25_test)
target_link_libraries(bm25_test PRIVATE nesso_options nesso_core
                                        Catch2::Catch2WithMain)

add_executable(query_class_test query_class_test.cpp)
add_test(NAME query_class_test COMMAND query_class_test)
target_link_libraries(query_class_test PRIVATE nesso_options nesso_core
                                               Catch2::Catch2WithMain)

add_executable(score_fusion_test score_fusion_test.cpp)
add_test(NAME score_fusion_test COMMAND score_fusion_test)
target_link_libraries(score_fusion_test PRIVATE nesso_options nesso_core
                                                Catch2::Catch2WithMain)
# Catch2 checks add uncoverable branches. The library this calls stays in the
# floor.
set_property(
  TARGET dedup_test event_types_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_SOURCE_DIR}/test/unit/nesso/strip-coverage-flags")

add_executable(cache_namespace_test cache_namespace_test.cpp)
add_test(NAME cache_namespace_test COMMAND cache_namespace_test)
target_link_libraries(cache_namespace_test PRIVATE nesso_options nesso_core
                                                   Catch2::Catch2WithMain)
# Catch2 checks add uncoverable branches. cache_namespace.cpp stays in the
# floor.
add_executable(embedding_cache_test embedding_cache_test.cpp)
add_test(NAME embedding_cache_test COMMAND embedding_cache_test)
target_link_libraries(embedding_cache_test PRIVATE nesso_options nesso_core
                                                   Catch2::Catch2WithMain)
set_property(
  TARGET cache_namespace_test embedding_cache_test
  PROPERTY CXX_COMPILER_LAUNCHER
           "${CMAKE_SOURCE_DIR}/test/unit/nesso/strip-coverage-flags")

add_executable(embed_order_test embed_order_test.cpp)
add_test(NAME embed_order_test COMMAND embed_order_test)
target_link_libraries(embed_order_test PRIVATE nesso_options nesso_core
                                               Catch2::Catch2WithMain)

set_tests_properties(
  distance_test
  corpus_index_test
  top_k_test
  search_oracle_test
  dedup_test
  embed_order_test
  event_types_test
  sha256_test
  lexical_terms_test
  corpus_lexical_spill_test
  bm25_test
  query_class_test
  score_fusion_test
  cache_namespace_test
  embedding_cache_test
  PROPERTIES LABELS unit)
# ctest -L tsan. Ranking threads only; no ONNX Runtime session.
set_property(
  TEST top_k_test
  APPEND
  PROPERTY LABELS tsan)
