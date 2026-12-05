add_executable(nesso_fuzz_parser fuzz_parser.cpp)
target_link_libraries(nesso_fuzz_parser PRIVATE nesso_options nesso_parser
                                                nesso_core)

add_executable(nesso_fuzz_tokenizer fuzz_tokenizer.cpp)
target_link_libraries(nesso_fuzz_tokenizer PRIVATE nesso_options
                                                   nesso_tokenizer)

add_executable(nesso_fuzz_archive_source fuzz_archive_source.cpp)
target_link_libraries(nesso_fuzz_archive_source PRIVATE nesso_options
                                                        nesso_parser)

add_executable(nesso_fuzz_corpus fuzz_corpus.cpp)
target_link_libraries(nesso_fuzz_corpus PRIVATE nesso_options nesso_core)

# Embedding cache segment parser: header, size, binary search, entry checks.
add_executable(nesso_fuzz_cache_segment fuzz_cache_segment.cpp)
target_link_libraries(nesso_fuzz_cache_segment PRIVATE nesso_options nesso_core)

# The protocol layer and the stdio loop with a stub host: no model, no ONNX
# Runtime.
add_executable(nesso_fuzz_mcp fuzz_mcp.cpp)
target_link_libraries(nesso_fuzz_mcp PRIVATE nesso_options nesso_mcp)

add_executable(nesso_generate_corpus_seeds generate_corpus_seeds.cpp)
target_link_libraries(nesso_generate_corpus_seeds
                      PRIVATE nesso_options nesso_core nesso_parser)
