cmake_minimum_required(VERSION 3.20)
project(jhp VERSION 0.10.3 LANGUAGES C)

# ---------------------------------------------------------------------------
# layout / options
# ---------------------------------------------------------------------------
# QuickJS is not vendored: configure downloads a pinned release into a cache
# directory (pass -DJHP_QUICKJS_VERSION=latest to track upstream), so builds are
# reproducible. The archive hash of the pinned release is verified too (see
# tools/fetch_quickjs.py); override with JHP_QUICKJS_SHA256, or "none" to skip.
# Point JHP_QUICKJS_DIR at a tree of your own to skip the download entirely
# (air-gapped machines, or a local QuickJS checkout you are patching).
option(JHP_QUICKJS_FETCH  "Download QuickJS at configure time" ON)
set(JHP_QUICKJS_VERSION   "" CACHE STRING
    "QuickJS release tag to build (empty = pinned verified release)")
set(JHP_QUICKJS_SHA256    "" CACHE STRING
    "Expected sha256 of the QuickJS tarball (empty = the pinned value for that
     release; \"none\" disables the check)")
set(JHP_QUICKJS_CACHE     "" CACHE PATH
    "Where downloaded QuickJS trees are cached (empty = user cache dir)")
set(JHP_QUICKJS_DIR       "" CACHE PATH
    "Use this QuickJS source tree as-is and never download")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# resolve the QuickJS source tree (download unless the caller supplied one)
# A cached JHP_QUICKJS_DIR that no longer exists (pruned ~/.cache, build dir
# copied from another machine) must not be fatal: fetch it again.
set(_jhp_fetch_qjs OFF)
if(NOT JHP_QUICKJS_DIR)
    set(_jhp_fetch_qjs ON)
elseif(NOT EXISTS "${JHP_QUICKJS_DIR}/quickjs.c")
    if(JHP_QUICKJS_FETCH)
        message(STATUS "QuickJS tree gone: ${JHP_QUICKJS_DIR} - fetching it again")
        set(_jhp_fetch_qjs ON)
    endif()
endif()

if(_jhp_fetch_qjs)
    if(NOT JHP_QUICKJS_FETCH)
        message(FATAL_ERROR
            "JHP_QUICKJS_FETCH=OFF needs -DJHP_QUICKJS_DIR=<quickjs source tree>")
    endif()
    set(_qjs_args --print-dir)
    if(JHP_QUICKJS_VERSION)
        list(APPEND _qjs_args --version "${JHP_QUICKJS_VERSION}")
    endif()
    if(JHP_QUICKJS_SHA256)
        list(APPEND _qjs_args --sha256 "${JHP_QUICKJS_SHA256}")
    endif()
    if(JHP_QUICKJS_CACHE)
        list(APPEND _qjs_args --dest "${JHP_QUICKJS_CACHE}")
    endif()
    execute_process(
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/fetch_quickjs.py"
                ${_qjs_args}
        OUTPUT_VARIABLE _qjs_out
        ERROR_VARIABLE  _qjs_err
        RESULT_VARIABLE _qjs_rc
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _qjs_rc EQUAL 0 OR NOT _qjs_out)
        message(FATAL_ERROR
            "fetching QuickJS failed (exit ${_qjs_rc}):\n${_qjs_err}\n"
            "Pass -DJHP_QUICKJS_DIR=<tree> to build against a local copy.")
    endif()
    if(JHP_QUICKJS_VERSION AND NOT JHP_QUICKJS_SHA256)
        message(STATUS "QuickJS: ${JHP_QUICKJS_VERSION} is not the pinned release; "
                       "pass -DJHP_QUICKJS_SHA256=<hex> to make this build reproducible")
    endif()
    set(JHP_QUICKJS_DIR "${_qjs_out}" CACHE PATH "QuickJS (quickjs-ng) source tree" FORCE)
endif()
if(NOT EXISTS "${JHP_QUICKJS_DIR}/quickjs.c" OR NOT EXISTS "${JHP_QUICKJS_DIR}/quickjs.h")
    message(FATAL_ERROR
        "JHP_QUICKJS_DIR=${JHP_QUICKJS_DIR} does not look like a QuickJS tree "
        "(no quickjs.c/quickjs.h)")
endif()
file(STRINGS "${JHP_QUICKJS_DIR}/quickjs.h" _qjs_ver_lines
     REGEX "^#define QJS_VERSION_(MAJOR|MINOR|PATCH) ")
string(REGEX MATCHALL "[0-9]+" _qjs_ver_nums "${_qjs_ver_lines}")
string(REPLACE ";" "." _qjs_ver "${_qjs_ver_nums}")
message(STATUS "QuickJS ${_qjs_ver} sources: ${JHP_QUICKJS_DIR}")

if(WIN32)
    set(_jhp_apache_default ON)
else()
    set(_jhp_apache_default OFF)
endif()

option(JHP_THREAD_SAFE       "Build the thread safe runtime (jhp8ts / jhp8nts)" ON)
option(JHP_BUILD_APACHE     "Build sapi/apache2handler/jhp8apache2_4.dll" ${_jhp_apache_default})
option(JHP_BUILD_CGI        "Build jhp-cgi.exe" ON)
option(JHP_BUILD_FPM        "Build jhp-fpm.exe" ON)
option(JHP_BUILD_DEBUGGER   "Build jhpdbg.exe" ON)
option(JHP_BUILD_EXTENSIONS "Build the bundled extensions in ext/" ON)
option(JHP_BUILD_EMBED      "Build libjhp (embedding ABI for FrankenJHP and other hosts)" ON)
option(JHP_BUILD_TESTS      "Register the ctest smoke tests" ON)
option(JHP_INSTALL          "Generate install rules" ON)

if(JHP_THREAD_SAFE)
    set(JHP_LIB_NAME "jhp8ts")
    set(JHP_ZTS_DEFINE JHP_THREAD_SAFE)
else()
    set(JHP_LIB_NAME "jhp8")
    set(JHP_ZTS_DEFINE JHP_NTS)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

message(STATUS "JHP ${PROJECT_VERSION} - runtime ${JHP_LIB_NAME}, thread safe=${JHP_THREAD_SAFE}")

# ---------------------------------------------------------------------------
# QuickJS
# ---------------------------------------------------------------------------
if(NOT EXISTS "${JHP_QUICKJS_DIR}/quickjs.c")
    message(FATAL_ERROR
        "QuickJS sources not found in ${JHP_QUICKJS_DIR}.\n"
        "Run: python tools/fetch_deps.py")
endif()

add_library(jhp_quickjs STATIC
    ${JHP_QUICKJS_DIR}/quickjs.c
    ${JHP_QUICKJS_DIR}/libregexp.c
    ${JHP_QUICKJS_DIR}/libunicode.c
    ${JHP_QUICKJS_DIR}/dtoa.c)
target_include_directories(jhp_quickjs PUBLIC ${JHP_QUICKJS_DIR})
if(WIN32)
    # BUILDING_QJS_SHARED makes QuickJS mark its API __declspec(dllexport) in
    # quickjs.h, so the whole JS_* surface is exported by jhp8ts.dll.  Without
    # it ext\jhp_*.dll could not resolve JS_NewString & co. at link time.
    target_compile_definitions(jhp_quickjs PUBLIC
        BUILDING_QJS_SHARED WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601 _CRT_SECURE_NO_WARNINGS)
    # C4098 ("void function returning a value") is upstream QuickJS casting
    # JS_FreeRuntime's result; nothing we can fix without patching vendored code.
    target_compile_options(jhp_quickjs PRIVATE /wd4098)
else()
    target_compile_definitions(jhp_quickjs PRIVATE _GNU_SOURCE)
    target_link_libraries(jhp_quickjs PUBLIC m ${CMAKE_DL_LIBS})
    find_package(Threads REQUIRED)
    target_link_libraries(jhp_quickjs PUBLIC Threads::Threads)
endif()
set_target_properties(jhp_quickjs PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# embedded JS prelude
# ---------------------------------------------------------------------------
set(JHP_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
set(JHP_PRELUDE_H "${JHP_GEN_DIR}/jhp_prelude.h")
add_custom_command(
    OUTPUT ${JHP_PRELUDE_H}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${JHP_GEN_DIR}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.py
            ${CMAKE_CURRENT_SOURCE_DIR}/src/js/jhp_prelude.js ${JHP_PRELUDE_H} jhp_prelude_js
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/js/jhp_prelude.js
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.py
    COMMENT "Embedding src/js/jhp_prelude.js")
add_custom_target(jhp_prelude DEPENDS ${JHP_PRELUDE_H})

# ---------------------------------------------------------------------------
# the runtime: jhp8ts.dll / libjhp8ts.so
# ---------------------------------------------------------------------------
set(JHP_CORE_SOURCES
    src/core/jhp_buf.c
    src/core/jhp_table.c
    src/core/jhp_util.c
    src/core/jhp_ini.c
    src/core/jhp_engine.c
    src/core/jhp_compile.c
    src/core/jhp_request.c
    src/core/jhp_builtins.c
    src/core/jhp_std_fs.c
    src/core/jhp_std_sys.c
    src/core/jhp_std_os.c
    src/core/jhp_std_hash.c
    src/core/jhp_std_zlib.c
    src/core/jhp_std_net.c
    src/core/jhp_std_proc.c
    src/core/jhp_std_http.c
    src/core/jhp_ext_api.c)

add_library(jhp_runtime SHARED ${JHP_CORE_SOURCES} ${JHP_PRELUDE_H})
add_dependencies(jhp_runtime jhp_prelude)
set_target_properties(jhp_runtime PROPERTIES
    OUTPUT_NAME "${JHP_LIB_NAME}"
    DEFINE_SYMBOL "JHP_BUILD_SHARED"
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)
target_compile_definitions(jhp_runtime PRIVATE
    JHP_BUILD_SHARED ${JHP_ZTS_DEFINE} _CRT_SECURE_NO_WARNINGS)
target_include_directories(jhp_runtime
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/core ${JHP_GEN_DIR})
target_link_libraries(jhp_runtime PRIVATE jhp_quickjs)
if(WIN32)
    target_link_libraries(jhp_runtime PRIVATE bcrypt ws2_32)
    # php.exe + php7.dll style split: the runtime dll must be jhp8ts.dll, not
    # MinGW's default libjhp8ts.dll, so extensions and hosts always find it
    set_target_properties(jhp_runtime PROPERTIES
        OUTPUT_NAME "${JHP_LIB_NAME}"
        PREFIX "")
endif()

# consumers of the shared runtime
add_library(jhp_shared INTERFACE)
target_link_libraries(jhp_shared INTERFACE jhp_runtime)
target_compile_definitions(jhp_shared INTERFACE JHP_USE_SHARED)
if(WIN32)
    # extensions import the JS API from jhp8ts.dll
    target_compile_definitions(jhp_shared INTERFACE USING_QJS_SHARED)
endif()
target_include_directories(jhp_shared INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${JHP_QUICKJS_DIR})

# ---------------------------------------------------------------------------
# SAPI front-ends
# ---------------------------------------------------------------------------
set(JHP_TARGETS "")

add_executable(jhp src/sapi/cli/jhp_cli.c)
target_link_libraries(jhp PRIVATE jhp_shared)
set_target_properties(jhp PROPERTIES OUTPUT_NAME "jhp")
list(APPEND JHP_TARGETS jhp)

if(WIN32)
    add_executable(jhp-win src/sapi/cli/jhp_cli.c)
    target_link_libraries(jhp-win PRIVATE jhp_shared)
    target_compile_definitions(jhp-win PRIVATE JHP_CLI_GUI=1)
    set_target_properties(jhp-win PROPERTIES OUTPUT_NAME "jhp-win" WIN32_EXECUTABLE TRUE)
    list(APPEND JHP_TARGETS jhp-win)
endif()

if(JHP_BUILD_DEBUGGER)
    add_executable(jhpdbg src/sapi/cli/jhp_cli.c)
    target_link_libraries(jhpdbg PRIVATE jhp_shared)
    target_compile_definitions(jhpdbg PRIVATE JHP_CLI_DEBUGGER=1)
    set_target_properties(jhpdbg PROPERTIES OUTPUT_NAME "jhpdbg")
    list(APPEND JHP_TARGETS jhpdbg)
endif()

if(JHP_BUILD_CGI)
    add_executable(jhp-cgi src/sapi/cgi/jhp_cgi.c)
    target_link_libraries(jhp-cgi PRIVATE jhp_shared)
    set_target_properties(jhp-cgi PROPERTIES OUTPUT_NAME "jhp-cgi")
    list(APPEND JHP_TARGETS jhp-cgi)
endif()

if(JHP_BUILD_FPM)
    add_executable(jhp-fpm src/sapi/fpm/jhp_fpm.c)
    target_link_libraries(jhp-fpm PRIVATE jhp_shared)
    if(WIN32)
        target_link_libraries(jhp-fpm PRIVATE ws2_32)
    endif()
    set_target_properties(jhp-fpm PROPERTIES OUTPUT_NAME "jhp-fpm")
    list(APPEND JHP_TARGETS jhp-fpm)
endif()

if(JHP_BUILD_APACHE)
    # third_party/apache only ever holds the Apache Lounge header set that
    # tools/fetch_deps.py unpacks for the Windows build; on every other platform
    # the installed httpd dev headers are used so the module links against the
    # real httpd.  A stale, half-populated third_party tree must never shadow
    # the system package: it would fail deep inside apr headers instead of
    # giving a clear "not found" warning.
    if(WIN32)
        set(JHP_APACHE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/apache/include"
            CACHE PATH "Apache httpd include directory")
    else()
        set(_jhp_apache_hdr "")
        foreach(cand /usr/include/apache2 /usr/local/include/apache2
                     /usr/include/httpd /opt/homebrew/include/httpd
                     /opt/local/include/apache2)
            if(EXISTS "${cand}/httpd.h")
                set(_jhp_apache_hdr "${cand}")
                break()
            endif()
        endforeach()
        set(JHP_APACHE_INCLUDE_DIR "${_jhp_apache_hdr}"
            CACHE PATH "Apache httpd include directory")
        foreach(cand /usr/include/apr-1.0 /usr/include/apr-1
                     /usr/local/include/apr-1.0 /opt/homebrew/include/apr-1)
            if(EXISTS "${cand}/apr.h")
                set(JHP_APR_INCLUDE_DIR "${cand}" CACHE PATH "Apache APR include directory")
                break()
            endif()
        endforeach()
    endif()
    if(EXISTS "${JHP_APACHE_INCLUDE_DIR}/httpd.h")
        add_library(jhp8apache2_4 MODULE src/sapi/apache2handler/jhp_apache.c)
        target_link_libraries(jhp8apache2_4 PRIVATE jhp_shared)
        target_include_directories(jhp8apache2_4 PRIVATE ${JHP_APACHE_INCLUDE_DIR})
        if(JHP_APR_INCLUDE_DIR)
            target_include_directories(jhp8apache2_4 PRIVATE ${JHP_APR_INCLUDE_DIR})
        endif()
        # Apache Lounge ships the APR headers in include/apr-1 (or apr-1.0)
        foreach(sub apr-1 apr-1.0 aprutil-1)
            if(IS_DIRECTORY "${JHP_APACHE_INCLUDE_DIR}/${sub}")
                target_include_directories(jhp8apache2_4 PRIVATE
                    "${JHP_APACHE_INCLUDE_DIR}/${sub}")
            endif()
        endforeach()
        if(WIN32)
            set(JHP_APACHE_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/apache/lib"
                CACHE PATH "Apache httpd lib directory")
            target_link_directories(jhp8apache2_4 PRIVATE ${JHP_APACHE_LIB_DIR})
            target_link_libraries(jhp8apache2_4 PRIVATE libhttpd)
            foreach(ap libapr-1 libaprutil-1)
                if(EXISTS "${JHP_APACHE_LIB_DIR}/${ap}.lib")
                    target_link_libraries(jhp8apache2_4 PRIVATE ${ap})
                endif()
            endforeach()
        endif()
        # A MODULE dll counts as a LIBRARY artifact for MSVC, so with a
        # multi-config generator the generic *_OUTPUT_DIRECTORY alone would
        # land it in bin/Release.  Set the per-config variants too.
        set_target_properties(jhp8apache2_4 PROPERTIES
            PREFIX "" OUTPUT_NAME "jhp8apache2_4"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin")
        list(APPEND JHP_TARGETS jhp8apache2_4)
    else()
        message(WARNING "Apache headers not found in ${JHP_APACHE_INCLUDE_DIR}; "
                        "jhp8apache2_4 will not be built (run tools/fetch_deps.py --apache)")
    endif()
endif()

if(JHP_BUILD_EMBED)
    # libjhp.dll / libjhp.so - the embedding ABI used by FrankenJHP.  This is
    # the shared runtime plus a thin SAPI that captures headers/body, so the
    # host gets a stable C ABI and only has to dlopen one file.
    add_library(libjhp SHARED src/sapi/embed/jhp_embed.c)
    target_link_libraries(libjhp PRIVATE jhp_shared)
    target_compile_definitions(libjhp PRIVATE JHP_EMBED_BUILD)
    target_include_directories(libjhp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    set_target_properties(libjhp PROPERTIES
        OUTPUT_NAME "libjhp"
        PREFIX ""
        DEFINE_SYMBOL "JHP_EMBED_BUILD"
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON)
    list(APPEND JHP_TARGETS libjhp)
endif()

# Everything lands in bin/ next to the runtime, like a PHP zip build: the
# loader then finds jhp8ts.dll / libjhp8ts.so and ext/ without a PATH entry.
foreach(t ${JHP_TARGETS})
    set_target_properties(${t} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin")
endforeach()
if(TARGET libjhp)
    set_target_properties(libjhp PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
        ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/lib"
        ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/lib")
endif()

set_target_properties(jhp_runtime PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/lib")
if(NOT WIN32)
    set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
    foreach(t ${JHP_TARGETS})
        set_target_properties(${t} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    endforeach()
    set_target_properties(jhp_runtime PROPERTIES BUILD_RPATH "$ORIGIN")
    if(TARGET libjhp)
        set_target_properties(libjhp PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    endif()
    set_target_properties(jhp_runtime PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()

# ---------------------------------------------------------------------------
# bundled extensions
# ---------------------------------------------------------------------------
if(JHP_BUILD_EXTENSIONS)
    add_subdirectory(ext)
endif()

# ---------------------------------------------------------------------------
# install / tests
# ---------------------------------------------------------------------------
if(JHP_INSTALL)
    install(TARGETS jhp RUNTIME DESTINATION .)
    install(TARGETS jhp_runtime
            RUNTIME DESTINATION . LIBRARY DESTINATION . ARCHIVE DESTINATION lib)
    foreach(t jhp-cgi jhp-fpm jhpdbg jhp-win jhp8apache2_4)
        if(TARGET ${t})
            install(TARGETS ${t} RUNTIME DESTINATION . LIBRARY DESTINATION .)
        endif()
    endforeach()
    if(TARGET libjhp)
        install(TARGETS libjhp RUNTIME DESTINATION . LIBRARY DESTINATION . ARCHIVE DESTINATION lib)
        install(FILES include/libjhp.h include/jhp.h include/jhp_ext.h include/jhp_export.h
                DESTINATION include)
    endif()
    if(JHP_BUILD_EXTENSIONS)
        install(DIRECTORY "${CMAKE_BINARY_DIR}/bin/ext/" DESTINATION ext
                FILES_MATCHING PATTERN "*.dll" PATTERN "*.so" PATTERN "*.dylib")
    endif()
    install(DIRECTORY sapi/ DESTINATION sapi)
    install(FILES jhp.ini-production jhp.ini-development DESTINATION .)
endif()

if(JHP_BUILD_TESTS)
    enable_testing()
    # tests run from build/bin with this ini so the bundled extensions are
    # actually loaded (on Windows that also proves the DLLs link to jhp8ts.dll)
    file(WRITE "${CMAKE_BINARY_DIR}/bin/jhp.ini"
        "extension_dir = \"${CMAKE_BINARY_DIR}/bin/ext\"\n"
        "error_reporting = E_ALL\n"
        "display_errors = 1\n"
        "log_errors = 0\n"
        "date.timezone = UTC\n"
        "extension = jhp_mbstring\n"
        "extension = jhp_apcu\n"
        "extension = jhp_demo\n"
        "extension = jhp_mysqli\n"
        "extension = jhp_mail\n")
    add_test(NAME cli_hello COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/hello.jhp)
    set_tests_properties(cli_hello PROPERTIES PASS_REGULAR_EXPRESSION "Hello, JHP")
    add_test(NAME cli_stdlib COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/stdlib.jhp)
    set_tests_properties(cli_stdlib PROPERTIES PASS_REGULAR_EXPRESSION "stdlib OK")
    # the mysqli case only proves the module loads unless JHP_MYSQL_TEST=1 is
    # exported, which is what tools/mysqli_smoke.py sets for a real server
    add_test(NAME cli_mysqli COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/mysqli.jhp)
    set_tests_properties(cli_mysqli PROPERTIES PASS_REGULAR_EXPRESSION "mysqli OK")
    # mail is tested for real through the file transport: no server, no network,
    # but the assembled message is written and read back byte for byte
    add_test(NAME cli_mail COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/mail.jhp)
    set_tests_properties(cli_mail PROPERTIES PASS_REGULAR_EXPRESSION "mail OK"
        ENVIRONMENT "JHP_MAIL_TEST=file;JHP_MAIL_DIR=${CMAKE_BINARY_DIR}/mail-out")
    add_test(NAME cli_include COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/include/main.jhp)
    set_tests_properties(cli_include PROPERTIES PASS_REGULAR_EXPRESSION "include OK")
    add_test(NAME cli_exit COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/exit.jhp)
    set_tests_properties(cli_exit PROPERTIES PASS_REGULAR_EXPRESSION "exiting")
    add_test(NAME cli_lint COMMAND jhp -l ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/hello.jhp)
    set_tests_properties(cli_lint PROPERTIES PASS_REGULAR_EXPRESSION "No syntax errors")
    add_test(NAME cli_eval COMMAND jhp -r "echo(6*7);")
    set_tests_properties(cli_eval PROPERTIES PASS_REGULAR_EXPRESSION "42")
    add_test(NAME cli_magic COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/magic.jhp)
    set_tests_properties(cli_magic PROPERTIES PASS_REGULAR_EXPRESSION "magic OK")
    add_test(NAME cli_eof COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/eof.jhp)
    set_tests_properties(cli_eof PROPERTIES PASS_REGULAR_EXPRESSION "eof 42")
    # a block may be closed by "?>" as well as "js?>" (and "<?js= ... ?>")
    add_test(NAME cli_close_short COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/close_short.jhp)
    set_tests_properties(cli_close_short PROPERTIES PASS_REGULAR_EXPRESSION "close OK")
    add_test(NAME cli_compat COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/compat.jhp)
    set_tests_properties(cli_compat PROPERTIES PASS_REGULAR_EXPRESSION "compat OK")
    # the template body is plain JavaScript: literals, for..of, template strings, classes
    add_test(NAME cli_js_syntax COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/js-syntax.jhp)
    set_tests_properties(cli_js_syntax PROPERTIES PASS_REGULAR_EXPRESSION "JS-SYNTAX OK")
    # ... and PHP-only syntax must NOT compile: "->" is gone for good
    add_test(NAME cli_php_only COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/php-only.jhp)
    set_tests_properties(cli_php_only PROPERTIES WILL_FAIL TRUE)
    # echo in same-line if/else/for bodies (no braces): "echo" must stay a call
    add_test(NAME cli_echo_if COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/echo_if.jhp)
    set_tests_properties(cli_echo_if PROPERTIES PASS_REGULAR_EXPRESSION "echo_if OK")
    add_test(NAME cli_str COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/str.jhp)
    set_tests_properties(cli_str PROPERTIES PASS_REGULAR_EXPRESSION "str OK")
    # source-review regressions: %i in sprintf, prototype pollution through
    # query-string keys, sha512/checkdnsrr leaks; apcu only holds scalars
    add_test(NAME cli_apcu COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/apcu.jhp)
    set_tests_properties(cli_apcu PROPERTIES PASS_REGULAR_EXPRESSION "apcu OK")
    add_test(NAME cli_objops COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/objops.jhp)
    set_tests_properties(cli_objops PROPERTIES PASS_REGULAR_EXPRESSION "objops OK")
    add_test(NAME cli_strfns COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/strfns.jhp)
    set_tests_properties(cli_strfns PROPERTIES PASS_REGULAR_EXPRESSION "strfns OK")
    add_test(NAME cli_regress COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/regress.jhp)
    set_tests_properties(cli_regress PROPERTIES PASS_REGULAR_EXPRESSION "regress OK")
    # CSPRNG, PBKDF2 password hashing, hex2bin and session_id validation
    add_test(NAME cli_security COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/security.jhp)
    set_tests_properties(cli_security PROPERTIES PASS_REGULAR_EXPRESSION "SECURITY OK")
    # 0.10.2: algorithm whitelist, rejection-sampled random_bytes, unbounded randomHex
    add_test(NAME cli_sec_password COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/sec_password.jhp)
    set_tests_properties(cli_sec_password PROPERTIES PASS_REGULAR_EXPRESSION "sec_password OK")
    # request headers are validated (token names, line-by-line block) before a socket opens
    add_test(NAME cli_sec_http COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/sec_http.jhp)
    set_tests_properties(cli_sec_http PROPERTIES PASS_REGULAR_EXPRESSION "sec_http OK")
    # session files are 0600 from creation, written through a random temp name
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/sess-test)
    add_test(NAME cli_sec_session COMMAND jhp
             -d session.save_path=${CMAKE_BINARY_DIR}/sess-test
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/sec_session.jhp)
    set_tests_properties(cli_sec_session PROPERTIES PASS_REGULAR_EXPRESSION "sec_session OK")
    # the error page is built from user data: with html_errors=1 the message has
    # to come back escaped
    add_test(NAME cli_error_escape COMMAND jhp -d html_errors=1
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/error_escape.jhp)
    set_tests_properties(cli_error_escape PROPERTIES
        PASS_REGULAR_EXPRESSION "&lt;script&gt;alert")
    add_test(NAME cli_deep_include COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/deep/main.jhp)
    set_tests_properties(cli_deep_include PROPERTIES PASS_REGULAR_EXPRESSION "dyn include OK")

    # 0.9.25: the line map lives on the request, so a disabled template cache
    # still reports the template's own file and line, not the generated one
    add_test(NAME cli_nocache_lines COMMAND jhp -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/ini/nocache.ini
                                             ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/nocache/main.jhp)
    set_tests_properties(cli_nocache_lines PROPERTIES
        PASS_REGULAR_EXPRESSION "thrower\\.jhp:3")

    # a computed include resolves like a literal one: relative to the file that
    # contains it, then jhp.include_path
    add_test(NAME cli_include_dirs COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/incdirs/main.jhp)
    set_tests_properties(cli_include_dirs PROPERTIES PASS_REGULAR_EXPRESSION "incdirs OK")

    # include_file() is a call, so it can be used inside an expression and
    # returns the resolved path (false when the file does not exist)
    # one global scope per request: a top level var crosses include_file()
    add_test(NAME cli_include_scope COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/scope/main.jhp)
    set_tests_properties(cli_include_scope PROPERTIES PASS_REGULAR_EXPRESSION "SCOPE OK")

    # a relative include resolves against the including file, at any depth
    add_test(NAME cli_include_nested COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/nested/main.jhp)
    set_tests_properties(cli_include_nested PROPERTIES PASS_REGULAR_EXPRESSION "NESTED OK")

    add_test(NAME cli_include_expr COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/inc_expr/main.jhp)
    set_tests_properties(cli_include_expr PROPERTIES PASS_REGULAR_EXPRESSION "INC-CALL OK")

    # the error page quotes source text, so markup in a broken template must
    # come back escaped
    add_test(NAME cli_error_page_escape COMMAND jhp -d html_errors=1
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/bad_syntax.jhp)
    set_tests_properties(cli_error_page_escape PROPERTIES
        PASS_REGULAR_EXPRESSION "&lt;")

    # $_ENV / filter_input(INPUT_ENV) / getenv() see the same environment
    add_test(NAME cli_env COMMAND jhp -r "echo(filter_input(INPUT_ENV,'JHP_ENV_PROBE')==='env42'&&$_ENV['JHP_ENV_PROBE']==='env42'?'ENV OK':'');")
    set_tests_properties(cli_env PROPERTIES PASS_REGULAR_EXPRESSION "ENV OK"
        ENVIRONMENT "JHP_ENV_PROBE=env42")

    # inflate output cap (compressed input is bounded, the output is not)
    add_test(NAME cli_zlib_limit COMMAND jhp -d zlib.max_output_size=64K
                                           ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/limits.jhp)
    set_tests_properties(cli_zlib_limit PROPERTIES PASS_REGULAR_EXPRESSION "limit OK")

    # date.timezone drives strtotime(), not the host's TZ
    add_test(NAME cli_timezone COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/tz.jhp)
    set_tests_properties(cli_timezone PROPERTIES PASS_REGULAR_EXPRESSION "TZ OK")
    if(TARGET libjhp)
        find_package(Threads)
        add_executable(embed_threads tests/embed/embed_threads.c)
        target_link_libraries(embed_threads PRIVATE libjhp)
        if(Threads_FOUND)
            target_link_libraries(embed_threads PRIVATE Threads::Threads)
        endif()
        add_test(NAME embed_threads COMMAND embed_threads
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/embed/thread.jhp
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/embed)
        set_tests_properties(embed_threads PROPERTIES
            PASS_REGULAR_EXPRESSION "threads OK")

        add_executable(embed_host tests/embed/embed_host.c)
        target_link_libraries(embed_host PRIVATE libjhp)
        target_include_directories(embed_host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        add_test(NAME embed_hello COMMAND embed_host
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/embed/hello.jhp
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/embed)
        set_tests_properties(embed_hello PROPERTIES
            PASS_REGULAR_EXPRESSION "error path OK")
    endif()
    # default timezone + DST rules, identical on Linux and Windows
    add_test(NAME cli_time COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/time.jhp)
    set_tests_properties(cli_time PROPERTIES PASS_REGULAR_EXPRESSION "TIME OK")
    add_test(NAME cli_parity COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/parity.jhp)
    set_tests_properties(cli_parity PROPERTIES PASS_REGULAR_EXPRESSION "parity OK")
    add_test(NAME cli_functions COMMAND jhp ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/functions.jhp)
    set_tests_properties(cli_functions PROPERTIES PASS_REGULAR_EXPRESSION "functions OK")
    add_test(NAME cli_lint_error COMMAND jhp -l ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/bad.jhp)
    set_tests_properties(cli_lint_error PROPERTIES WILL_FAIL TRUE)
    # PHP conformance: replay tests/conformance/cases.txt and diff every answer
    # against the values a real PHP recorded in expected.txt.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME conformance
                 COMMAND ${Python3_EXECUTABLE}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tools/run_conformance.py
                         --jhp $<TARGET_FILE:jhp>
                         --expected ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/expected.txt
                         --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/cases.txt)
        set_tests_properties(conformance PROPERTIES PASS_REGULAR_EXPRESSION "CONFORMANCE OK")
    else()
        message(STATUS "python3 not found - PHP conformance test disabled")
    endif()
    if(JHP_BUILD_CGI)
        add_test(NAME cgi_hello COMMAND jhp-cgi -f ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.jhp)
        set_tests_properties(cgi_hello PROPERTIES
            PASS_REGULAR_EXPRESSION "Hello, JHP")
        # CRLF in a header value must be rejected even on the replace path
        add_test(NAME cgi_header_injection
                 COMMAND jhp-cgi -f ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/header_inject.jhp)
        set_tests_properties(cgi_header_injection PROPERTIES
            PASS_REGULAR_EXPRESSION "HEADER OK"
            FAIL_REGULAR_EXPRESSION "Set-Cookie: evil")
        # jhp.doc_root must confine Web SAPIs to the configured document root
        file(WRITE "${CMAKE_BINARY_DIR}/bin/jhp-doc-root.ini"
            "doc_root = \"${CMAKE_CURRENT_SOURCE_DIR}/tests/cases\"\n")
        add_test(NAME cgi_doc_root
                 COMMAND ${CMAKE_COMMAND} -E env "JHP_INI=${CMAKE_BINARY_DIR}/bin/jhp-doc-root.ini"
                         $<TARGET_FILE:jhp-cgi> -f ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello.jhp)
        set_tests_properties(cgi_doc_root PROPERTIES
            PASS_REGULAR_EXPRESSION "403 Forbidden"
            FAIL_REGULAR_EXPRESSION "Hello, JHP")
        add_test(NAME cgi_doc_root_allow
                 COMMAND ${CMAKE_COMMAND} -E env "JHP_INI=${CMAKE_BINARY_DIR}/bin/jhp-doc-root.ini"
                         $<TARGET_FILE:jhp-cgi> -f ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/hello.jhp)
        set_tests_properties(cgi_doc_root_allow PROPERTIES
            PASS_REGULAR_EXPRESSION "Hello, JHP")
        if(Python3_Interpreter_FOUND)
            # a body above jhp.post_max_size is refused with 413 instead of
            # being truncated and executed
            add_test(NAME cgi_post_limit
                     COMMAND ${Python3_EXECUTABLE}
                             ${CMAKE_CURRENT_SOURCE_DIR}/tools/post_limit_smoke.py
                             $<TARGET_FILE:jhp-cgi>
                             ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/body.jhp)
            set_tests_properties(cgi_post_limit PROPERTIES
                PASS_REGULAR_EXPRESSION "OK: oversized POST rejected")
        endif()
    endif()
    get_property(_jhp_tests DIRECTORY PROPERTY TESTS)
    foreach(_t ${_jhp_tests})
        set_tests_properties(${_t} PROPERTIES WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    endforeach()
endif()
