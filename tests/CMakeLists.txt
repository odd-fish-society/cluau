# cluau's tests for a cluau built with Kiln: builds nothing, and runs with
# CTest the tests the CMake build runs (cmake/tests.cmake) on the binaries
# in BIN, Kiln's output folder.
#
#   kiln build cluau cluau_tests cluau_runtime_tests
#   cmake -S tests -B .kiln/tests -DBIN=$PWD/.kiln/out/linux-release/bin
#   ctest --test-dir .kiln/tests --output-on-failure
#
# Built without a module (`--feature regex=0`), pass the same here
# (-DCLUAU_REGEX=OFF) so that its tests are left out. With DEPS (Kiln's
# .kiln/deps), the third-party notices are checked against the sources the
# build used.
cmake_minimum_required(VERSION 3.21)
project(cluau_tests NONE)

set(BIN "" CACHE PATH "The folder holding cluau, cluau_tests and cluau_runtime_tests")
set(DEPS "" CACHE PATH "Kiln's .kiln/deps, for the third-party notices' check")
if(NOT BIN)
    message(FATAL_ERROR "BIN is the folder holding the binaries Kiln built (.kiln/out/linux-release/bin)")
endif()
foreach(binary cluau cluau_tests cluau_runtime_tests)
    if(NOT EXISTS ${BIN}/${binary})
        message(FATAL_ERROR "There is no ${binary} in ${BIN}: build it first (kiln build cluau cluau_tests cluau_runtime_tests)")
    endif()
endforeach()

foreach(module HTTP CRYPTO SQLITE COMPRESS UPGRADE REGEX)
    option(CLUAU_${module} "The tool has the module" ON)
endforeach()
option(CLUAU_TEST_PROMPT "The tool has the prompt's line editor" ON)

enable_testing()
get_filename_component(CLUAU_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
set(CLUAU_TEST_TRANSLATOR_TESTS ${BIN}/cluau_tests)
set(CLUAU_TEST_RUNTIME ON)
set(CLUAU_TEST_TOOL ${BIN}/cluau)
set(CLUAU_TEST_RUNTIME_TESTS ${BIN}/cluau_runtime_tests)
if(DEPS)
    set(CLUAU_TEST_LUAU_DIR ${DEPS}/luau)
    set(CLUAU_TEST_CURL_DIR ${DEPS}/curl)
    set(CLUAU_TEST_MBEDTLS_DIR ${DEPS}/mbedtls)
    set(CLUAU_TEST_PCRE2_DIR ${DEPS}/pcre2)
    set(CLUAU_TEST_MINIZ_DIR ${DEPS}/miniz)
endif()
include(${CLUAU_SOURCE_DIR}/cmake/tests.cmake)
