if(NOT EXISTS "${MYSQL_INPUT_DIR}/CMakeLists.txt" OR NOT MYSQL_SOURCE_DIR)
    message(FATAL_ERROR "MySQL source staging requires an input source tree and a staging directory")
endif()

message(STATUS "Staging MySQL client sources in ${MYSQL_SOURCE_DIR}")
file(REMOVE_RECURSE "${MYSQL_SOURCE_DIR}")
file(COPY "${MYSQL_INPUT_DIR}/" DESTINATION "${MYSQL_SOURCE_DIR}" PATTERN ".git" EXCLUDE)

if(MYSQL_PATCH_SCRIPT)
    include("${MYSQL_PATCH_SCRIPT}")
endif()
