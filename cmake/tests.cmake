# cluau's tests, as CTest runs them: the translator's tests, and with the
# runtime, the runtime's tests, the script tests and the rest. Both the
# CMake build (CMakeLists.txt) and the test project for a cluau Kiln built
# (tests/CMakeLists.txt) include this file, so the two run the same tests.
#
#   CLUAU_SOURCE_DIR                cluau's checkout
#   CLUAU_TEST_TRANSLATOR_TESTS     the cluau_tests binary
#   CLUAU_TEST_RUNTIME              ON when the tool has the runtime, and then:
#   CLUAU_TEST_TOOL                 the cluau binary
#   CLUAU_TEST_RUNTIME_TESTS        the cluau_runtime_tests binary
#   CLUAU_HTTP, CLUAU_CRYPTO, CLUAU_SQLITE, CLUAU_COMPRESS, CLUAU_UPGRADE, CLUAU_REGEX
#                                   the optional modules the tool has
#   CLUAU_TEST_PROMPT               ON when the tool has the prompt's line editor
#   CLUAU_TEST_LUAU_DIR, CLUAU_TEST_CURL_DIR, CLUAU_TEST_MBEDTLS_DIR,
#   CLUAU_TEST_PCRE2_DIR, CLUAU_TEST_MINIZ_DIR
#                                   the pinned releases' sources, for the
#                                   third-party notices' check (optional)

add_test(NAME cluau_tests COMMAND ${CLUAU_TEST_TRANSLATOR_TESTS})
if(NOT CLUAU_TEST_RUNTIME)
    return()
endif()

# The runtime's API as a host uses it (host modules, the sandbox).
add_test(NAME cluau_runtime_tests COMMAND ${CLUAU_TEST_RUNTIME_TESTS})

# Each tests/scripts/<name>.cluau runs and its output is compared
# with <name>.expected, and `cluau check` passes on it (or reports
# what <name>.checked says); each tests/check/<name>.cluau is checked
# only (tests/run_script.cmake).
# A test of a module a build leaves out is left out with it: the
# options each needs (all of them).
set(cluau_test_needs_crypto CLUAU_CRYPTO)
set(cluau_test_needs_web CLUAU_HTTP CLUAU_CRYPTO)
set(cluau_test_needs_sqlite CLUAU_SQLITE)
set(cluau_test_needs_sqlite_edges CLUAU_SQLITE)
set(cluau_test_needs_regex CLUAU_REGEX)
set(cluau_test_needs_regex_edges CLUAU_REGEX)
set(cluau_test_needs_compress CLUAU_COMPRESS)
set(cluau_test_needs_zip_edges CLUAU_COMPRESS)
set(cluau_test_needs_term_url_tar CLUAU_COMPRESS)
set(cluau_test_needs_edges CLUAU_REGEX CLUAU_COMPRESS CLUAU_CRYPTO)
set(cluau_test_needs_web_edges CLUAU_CRYPTO)
set(cluau_test_needs_web_answers CLUAU_CRYPTO)
if(CLUAU_HTTP OR CLUAU_CRYPTO)
    set(cluau_has_tls ON)
endif()
set(cluau_test_needs_tls cluau_has_tls)
file(GLOB CLUAU_SCRIPT_TESTS ${CLUAU_SOURCE_DIR}/tests/scripts/*.cluau)
foreach(script ${CLUAU_SCRIPT_TESTS})
    get_filename_component(name ${script} NAME_WE)
    set(cluau_test_missing "")
    foreach(need IN LISTS cluau_test_needs_${name})
        if(NOT ${need})
            set(cluau_test_missing ${need})
        endif()
    endforeach()
    if(cluau_test_missing)
        continue()
    endif()
    add_test(NAME script:${name}
        COMMAND ${CMAKE_COMMAND} -DCLUAU=${CLUAU_TEST_TOOL} -DSCRIPT=${script}
            -P ${CLUAU_SOURCE_DIR}/tests/run_script.cmake)
    if(NOT name MATCHES "^repl_")
        add_test(NAME check:scripts/${name}
            COMMAND ${CMAKE_COMMAND} -DCLUAU=${CLUAU_TEST_TOOL} -DSCRIPT=${script} -DMODE=check
                -P ${CLUAU_SOURCE_DIR}/tests/run_script.cmake)
    endif()
endforeach()
# The prompt in a pseudo-terminal (Ctrl-C, pasting, completion):
# Linux and macOS.
if(UNIX AND CLUAU_TEST_PROMPT)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME repl:terminal
            COMMAND ${Python3_EXECUTABLE} ${CLUAU_SOURCE_DIR}/tests/repl_terminal.py ${CLUAU_TEST_TOOL})
        set_tests_properties(repl:terminal PROPERTIES TIMEOUT 120)
    endif()
endif()
# @std/http against a local HTTP and HTTPS server (tests/http/run.py).
if(CLUAU_HTTP)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME http:local
            COMMAND ${Python3_EXECUTABLE} ${CLUAU_SOURCE_DIR}/tests/http/run.py ${CLUAU_TEST_TOOL})
        set_tests_properties(http:local PROPERTIES TIMEOUT 180)
        # `cluau upgrade` against releases signed here (tests/upgrade/run.py).
        if(CLUAU_UPGRADE)
            add_test(NAME upgrade:local
                COMMAND ${Python3_EXECUTABLE} ${CLUAU_SOURCE_DIR}/tests/upgrade/run.py ${CLUAU_TEST_TOOL})
            set_tests_properties(upgrade:local PROPERTIES TIMEOUT 300)
        endif()
    endif()
endif()
# installer/install.sh against releases made here, with each POSIX
# shell there is (tests/upgrade/installer.py): Linux and macOS.
if(UNIX)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME installer:local
            COMMAND ${Python3_EXECUTABLE} ${CLUAU_SOURCE_DIR}/tests/upgrade/installer.py ${CLUAU_TEST_TOOL})
        set_tests_properties(installer:local PROPERTIES TIMEOUT 300)
    endif()
endif()
# The installers trust the release keys `cluau upgrade` does.
add_test(NAME release-keys
    COMMAND ${CMAKE_COMMAND} -DDIR=${CLUAU_SOURCE_DIR} -P ${CLUAU_SOURCE_DIR}/cmake/check_release_keys.cmake)
# THIRD_PARTY_NOTICES.md holds the licences of exactly the pinned
# releases: a build that fetched all of them checks it.
if(CLUAU_HTTP AND CLUAU_REGEX AND CLUAU_COMPRESS AND CLUAU_TEST_LUAU_DIR)
    add_test(NAME notices
        COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/THIRD_PARTY_NOTICES.md
            -DCHECK=${CLUAU_SOURCE_DIR}/THIRD_PARTY_NOTICES.md -DLUAU=${CLUAU_TEST_LUAU_DIR}
            -DCURL=${CLUAU_TEST_CURL_DIR} -DMBEDTLS=${CLUAU_TEST_MBEDTLS_DIR} -DPCRE2=${CLUAU_TEST_PCRE2_DIR}
            -DMINIZ=${CLUAU_TEST_MINIZ_DIR} -P ${CLUAU_SOURCE_DIR}/cmake/third_party_notices.cmake)
endif()
file(GLOB CLUAU_CHECK_TESTS ${CLUAU_SOURCE_DIR}/tests/check/*.cluau)
foreach(script ${CLUAU_CHECK_TESTS})
    get_filename_component(name ${script} NAME_WE)
    add_test(NAME check:${name}
        COMMAND ${CMAKE_COMMAND} -DCLUAU=${CLUAU_TEST_TOOL} -DSCRIPT=${script} -DMODE=check
            -P ${CLUAU_SOURCE_DIR}/tests/run_script.cmake)
endforeach()
# The standard modules written in cluau pass `cluau check` themselves.
# One that names a module this build leaves out (in a type, or loaded
# only when needed) is left out with it.
file(GLOB CLUAU_STD_SOURCES ${CLUAU_SOURCE_DIR}/src/runtime/std/*.cluau)
set(cluau_std_needs_tar CLUAU_COMPRESS)
set(cluau_std_needs_websocket CLUAU_CRYPTO)
set(cluau_std_needs__upgrade CLUAU_UPGRADE)
foreach(module ${CLUAU_STD_SOURCES})
    get_filename_component(name ${module} NAME_WE)
    set(cluau_test_missing "")
    foreach(need IN LISTS cluau_std_needs_${name})
        if(NOT ${need})
            set(cluau_test_missing ${need})
        endif()
    endforeach()
    if(cluau_test_missing)
        continue()
    endif()
    add_test(NAME check:std/${name}
        COMMAND ${CMAKE_COMMAND} -DCLUAU=${CLUAU_TEST_TOOL} -DSCRIPT=${module} -DMODE=check
            -P ${CLUAU_SOURCE_DIR}/tests/run_script.cmake)
endforeach()
