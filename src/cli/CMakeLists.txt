find_package(CLI11 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# The MCP protocol and the stdio loop know no command and load no model, so the
# unit tests and the fuzzer link them without ONNX Runtime.
add_library(nesso_mcp mcp_protocol.cpp mcp_serve.cpp)
target_include_directories(nesso_mcp
                           PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
  nesso_mcp
  PUBLIC nlohmann_json::nlohmann_json
  PRIVATE nesso_options)

add_library(
  nesso_cli
  cli.cpp
  cli_messages.cpp
  cli_parser.cpp
  grep_session.cpp
  live_view.cpp
  mcp_render.cpp
  mcp_tools.cpp
  render_json.cpp
  render_text.cpp)
target_include_directories(
  nesso_cli
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(
  nesso_cli
  PUBLIC nesso_lib nesso_mcp
  PRIVATE nesso_options CLI11::CLI11 nlohmann_json::nlohmann_json)
