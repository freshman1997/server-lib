if(NOT DEFINED MYSQL_SOURCE_DIR)
    message(FATAL_ERROR "MYSQL_SOURCE_DIR is required")
endif()

set(_yuan_mysql_io_bits "${MYSQL_SOURCE_DIR}/include/mysql/components/services/bits/my_io_bits.h")
if(NOT EXISTS "${_yuan_mysql_io_bits}")
    message(FATAL_ERROR "MySQL header not found: ${_yuan_mysql_io_bits}")
endif()

file(READ "${_yuan_mysql_io_bits}" _yuan_mysql_io_bits_content)
set(_yuan_mysql_io_bits_old "typedef int MY_MODE;\ntypedef int mode_t;\ntypedef int socket_len_t;")
set(_yuan_mysql_io_bits_new "typedef int MY_MODE;\n#if !defined(__MINGW32__) && !defined(__MINGW64__)\ntypedef int mode_t;\n#endif\ntypedef int socket_len_t;")

if(_yuan_mysql_io_bits_content MATCHES "typedef int mode_t;")
    string(REPLACE "${_yuan_mysql_io_bits_old}" "${_yuan_mysql_io_bits_new}" _yuan_mysql_io_bits_content "${_yuan_mysql_io_bits_content}")
    file(WRITE "${_yuan_mysql_io_bits}" "${_yuan_mysql_io_bits_content}")
endif()

set(_yuan_mysql_thread_cc "${MYSQL_SOURCE_DIR}/mysys/my_thread.cc")
if(NOT EXISTS "${_yuan_mysql_thread_cc}")
    message(FATAL_ERROR "MySQL source not found: ${_yuan_mysql_thread_cc}")
endif()

file(READ "${_yuan_mysql_thread_cc}" _yuan_mysql_thread_content)
set(_yuan_mysql_thread_old "  /* According to Microsoft documentation there is a \"secret handshake\" between\n  debuggee & debugger using the special values used below. We use it always in\n  case there is a debugger attached, even if the new Win10 API for thread names\n  is available. */\n  constexpr DWORD MS_VC_EXCEPTION = 0x406D1388;\n#pragma pack(push, 8)\n  struct THREADNAME_INFO {\n    DWORD dwType;\n    LPCSTR szName;\n    DWORD dwThreadID;\n    DWORD dwFlags;\n  };\n#pragma pack(pop)\n\n  THREADNAME_INFO info;\n  info.dwType = 0x1000;\n  info.szName = name;\n  info.dwThreadID = GetCurrentThreadId();\n  info.dwFlags = 0;\n\n#pragma warning(push)\n#pragma warning(disable : 6320 6322)\n  __try {\n    RaiseException(MS_VC_EXCEPTION, 0, sizeof(info) / sizeof(ULONG_PTR),\n                   (ULONG_PTR *)&info);\n  } __except (EXCEPTION_EXECUTE_HANDLER) {\n  }\n#pragma warning(pop)")
set(_yuan_mysql_thread_new "#if !defined(__MINGW32__) && !defined(__MINGW64__)\n${_yuan_mysql_thread_old}\n#endif")
if(_yuan_mysql_thread_content MATCHES "__try" AND NOT _yuan_mysql_thread_content MATCHES "!defined\\(__MINGW32__\\) && !defined\\(__MINGW64__\\)")
    string(REPLACE "${_yuan_mysql_thread_old}" "${_yuan_mysql_thread_new}" _yuan_mysql_thread_content "${_yuan_mysql_thread_content}")
    file(WRITE "${_yuan_mysql_thread_cc}" "${_yuan_mysql_thread_content}")
endif()

set(_yuan_mysql_stacktrace_cc "${MYSQL_SOURCE_DIR}/mysys/stacktrace.cc")
if(NOT EXISTS "${_yuan_mysql_stacktrace_cc}")
    message(FATAL_ERROR "MySQL source not found: ${_yuan_mysql_stacktrace_cc}")
endif()

file(READ "${_yuan_mysql_stacktrace_cc}" _yuan_mysql_stacktrace_content)
set(_yuan_mysql_stacktrace_old "void my_safe_puts_stderr(const char *val, size_t len) {\n  __try {\n    my_write_stderr(val, len);\n    my_safe_printf_stderr(\"%s\", \"\\n\");\n  } __except (EXCEPTION_EXECUTE_HANDLER) {\n    my_safe_printf_stderr(\"%s\", \"is an invalid string pointer\\n\");\n  }\n}")
set(_yuan_mysql_stacktrace_new "void my_safe_puts_stderr(const char *val, size_t len) {\n#if defined(__MINGW32__) || defined(__MINGW64__)\n  my_write_stderr(val, len);\n  my_safe_printf_stderr(\"%s\", \"\\n\");\n#else\n  __try {\n    my_write_stderr(val, len);\n    my_safe_printf_stderr(\"%s\", \"\\n\");\n  } __except (EXCEPTION_EXECUTE_HANDLER) {\n    my_safe_printf_stderr(\"%s\", \"is an invalid string pointer\\n\");\n  }\n#endif\n}")
if(_yuan_mysql_stacktrace_content MATCHES "__try" AND NOT _yuan_mysql_stacktrace_content MATCHES "defined\\(__MINGW32__\\) \\|\\| defined\\(__MINGW64__\\)")
    string(REPLACE "${_yuan_mysql_stacktrace_old}" "${_yuan_mysql_stacktrace_new}" _yuan_mysql_stacktrace_content "${_yuan_mysql_stacktrace_content}")
    file(WRITE "${_yuan_mysql_stacktrace_cc}" "${_yuan_mysql_stacktrace_content}")
endif()

set(_yuan_mysql_thr_init_cc "${MYSQL_SOURCE_DIR}/mysys/my_thr_init.cc")
if(NOT EXISTS "${_yuan_mysql_thr_init_cc}")
    message(FATAL_ERROR "MySQL source not found: ${_yuan_mysql_thr_init_cc}")
endif()

file(READ "${_yuan_mysql_thr_init_cc}" _yuan_mysql_thr_init_content)
set(_yuan_mysql_thr_init_old "static void my_sigabrt_handler(int sig [[maybe_unused]]) { __debugbreak(); }\n\nstatic void install_sigabrt_handler() {\n  /*abort() should not override our exception filter*/\n  _set_abort_behavior(0, _CALL_REPORTFAULT);\n  signal(SIGABRT, my_sigabrt_handler);\n}")
set(_yuan_mysql_thr_init_new "static void my_sigabrt_handler(int sig [[maybe_unused]]) {\n#if defined(__MINGW32__) || defined(__MINGW64__)\n  signal(SIGABRT, SIG_DFL);\n  raise(SIGABRT);\n#else\n  __debugbreak();\n#endif\n}\n\nstatic void install_sigabrt_handler() {\n#if !defined(__MINGW32__) && !defined(__MINGW64__)\n  /*abort() should not override our exception filter*/\n  _set_abort_behavior(0, _CALL_REPORTFAULT);\n#endif\n  signal(SIGABRT, my_sigabrt_handler);\n}")
if(_yuan_mysql_thr_init_content MATCHES "_set_abort_behavior")
    string(REPLACE "${_yuan_mysql_thr_init_old}" "${_yuan_mysql_thr_init_new}" _yuan_mysql_thr_init_content "${_yuan_mysql_thr_init_content}")
    file(WRITE "${_yuan_mysql_thr_init_cc}" "${_yuan_mysql_thr_init_content}")
endif()

set(_yuan_mysql_utilities_cmake "${MYSQL_SOURCE_DIR}/utilities/CMakeLists.txt")
if(NOT EXISTS "${_yuan_mysql_utilities_cmake}")
    message(FATAL_ERROR "MySQL CMake file not found: ${_yuan_mysql_utilities_cmake}")
endif()

file(READ "${_yuan_mysql_utilities_cmake}" _yuan_mysql_utilities_content)
set(_yuan_mysql_tool_libs "mysys \${OPENSSL_LIBRARIES} ws2_32 wsock32 crypt32 bcrypt advapi32 user32")
if(NOT _yuan_mysql_utilities_content MATCHES "${_yuan_mysql_tool_libs}")
    string(REPLACE "LINK_LIBRARIES mysys" "LINK_LIBRARIES ${_yuan_mysql_tool_libs}" _yuan_mysql_utilities_content "${_yuan_mysql_utilities_content}")
    file(WRITE "${_yuan_mysql_utilities_cmake}" "${_yuan_mysql_utilities_content}")
endif()

file(READ "${_yuan_mysql_utilities_cmake}" _yuan_mysql_utilities_content)
string(REPLACE "TARGET_LINK_LIBRARIES(comp_err PRIVATE" "TARGET_LINK_LIBRARIES(comp_err" _yuan_mysql_utilities_content "${_yuan_mysql_utilities_content}")
string(REPLACE "TARGET_LINK_LIBRARIES(comp_client_err PRIVATE" "TARGET_LINK_LIBRARIES(comp_client_err" _yuan_mysql_utilities_content "${_yuan_mysql_utilities_content}")
string(REPLACE "TARGET_LINK_LIBRARIES(range_check_err PRIVATE" "TARGET_LINK_LIBRARIES(range_check_err" _yuan_mysql_utilities_content "${_yuan_mysql_utilities_content}")
if(NOT _yuan_mysql_utilities_content MATCHES "MinGW generated tools need OpenSSL dependent system libraries after libcrypto")
    set(_yuan_mysql_utilities_tool_link_block "

IF(MINGW)
  # MinGW generated tools need OpenSSL dependent system libraries after libcrypto on the link line.
  IF(TARGET comp_err)
    TARGET_LINK_LIBRARIES(comp_err \${OPENSSL_LIBRARIES} ws2_32 wsock32 crypt32 bcrypt advapi32 user32)
  ENDIF()
  IF(TARGET comp_client_err)
    TARGET_LINK_LIBRARIES(comp_client_err \${OPENSSL_LIBRARIES} ws2_32 wsock32 crypt32 bcrypt advapi32 user32)
  ENDIF()
  IF(TARGET range_check_err)
    TARGET_LINK_LIBRARIES(range_check_err \${OPENSSL_LIBRARIES} ws2_32 wsock32 crypt32 bcrypt advapi32 user32)
  ENDIF()
ENDIF()
")
    string(REPLACE "
# All targets below belong to COMPONENT Server and depend on InnoDB."
        "${_yuan_mysql_utilities_tool_link_block}
# All targets below belong to COMPONENT Server and depend on InnoDB."
        _yuan_mysql_utilities_content "${_yuan_mysql_utilities_content}")
endif()
file(WRITE "${_yuan_mysql_utilities_cmake}" "${_yuan_mysql_utilities_content}")

# Our MinGW client build links the staged OpenSSL static archives, so there
# are no OpenSSL runtime DLLs to discover or package.
set(_yuan_mysql_ssl_cmake "${MYSQL_SOURCE_DIR}/cmake/ssl.cmake")
file(READ "${_yuan_mysql_ssl_cmake}" _yuan_mysql_ssl_content)
string(REPLACE "    IF(WIN32)\n      GET_FILENAME_COMPONENT(CRYPTO_NAME"
    "    IF(WIN32 AND NOT YUAN_MYSQL_STATIC_OPENSSL)\n      GET_FILENAME_COMPONENT(CRYPTO_NAME"
    _yuan_mysql_ssl_content "${_yuan_mysql_ssl_content}")
string(REPLACE "    ENDIF(WIN32)\n  ENDIF()\nENDMACRO(MYSQL_CHECK_SSL_DLLS)"
    "    ENDIF()\n  ENDIF()\nENDMACRO(MYSQL_CHECK_SSL_DLLS)"
    _yuan_mysql_ssl_content "${_yuan_mysql_ssl_content}")
file(WRITE "${_yuan_mysql_ssl_cmake}" "${_yuan_mysql_ssl_content}")
