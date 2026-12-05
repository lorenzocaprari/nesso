# SHA-256 of every file under src/ (ADR 0020). Each file adds one manifest line,
# "<path length in bytes>:<path>:<sha256 of the file>\n", where the path is
# relative to the repository root with forward slashes. Lines follow the byte
# order of the path. The digest is the SHA-256 of the whole manifest. It does
# not call git, so a checkout and a tarball of the same bytes agree. It is empty
# when src/ holds no file or a file cannot be read, and the embedding cache then
# stays off.
#
# Configure: include() this file and call nesso_source_digest(<root> <var>). The
# files become configure dependencies, so an edit computes the digest again.
#
# Script mode, used by test/scripts/source_digest_test.py: cmake
# -DNESSO_DIGEST_ROOT=<root> -DNESSO_DIGEST_OUTPUT=<file> -P
# cmake/nesso_source_digest.cmake

function(nesso_source_digest root out_var)
  set(digest "")
  set(files "")
  if(IS_DIRECTORY "${root}/src")
    if(CMAKE_SCRIPT_MODE_FILE)
      file(
        GLOB_RECURSE files
        LIST_DIRECTORIES false
        RELATIVE "${root}"
        "${root}/src/*")
    else()
      file(
        GLOB_RECURSE files
        LIST_DIRECTORIES false
        RELATIVE "${root}"
        CONFIGURE_DEPENDS "${root}/src/*")
    endif()
  endif()
  list(
    SORT files
    COMPARE STRING
    CASE SENSITIVE)
  set(manifest "")
  set(readable TRUE)
  foreach(file IN LISTS files)
    if(NOT IS_READABLE "${root}/${file}")
      set(readable FALSE)
      break()
    endif()
    file(SHA256 "${root}/${file}" file_digest)
    string(LENGTH "${file}" path_length)
    string(APPEND manifest "${path_length}:${file}:${file_digest}\n")
  endforeach()
  if(files AND readable)
    string(SHA256 digest "${manifest}")
    if(NOT CMAKE_SCRIPT_MODE_FILE)
      list(TRANSFORM files PREPEND "${root}/")
      set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS ${files})
    endif()
  endif()
  set(${out_var}
      "${digest}"
      PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE AND DEFINED NESSO_DIGEST_ROOT)
  nesso_source_digest("${NESSO_DIGEST_ROOT}" nesso_script_digest)
  file(WRITE "${NESSO_DIGEST_OUTPUT}" "${nesso_script_digest}")
endif()
