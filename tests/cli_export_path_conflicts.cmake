file(MAKE_DIRECTORY "${CASE_DIR}")
set(existing "${CASE_DIR}/shared-output")
file(WRITE "${existing}" "previous export")
execute_process(
    COMMAND "${CLI}" "${SAMPLE}" --geojson "${existing}" --sqlite "${CASE_DIR}/./shared-output"
    RESULT_VARIABLE code ERROR_VARIABLE error)
file(READ "${existing}" content)
if(NOT code EQUAL 2 OR NOT content STREQUAL "previous export")
    message(FATAL_ERROR "Duplicate output must fail before replacing the existing file: ${code} ${error}")
endif()

set(inputCopy "${CASE_DIR}/input.osm")
file(READ "${SAMPLE}" original)
file(WRITE "${inputCopy}" "${original}")
execute_process(COMMAND "${CLI}" "${inputCopy}" --nav "${inputCopy}"
                RESULT_VARIABLE code ERROR_VARIABLE error)
file(READ "${inputCopy}" content)
if(NOT code EQUAL 2 OR NOT content STREQUAL original)
    message(FATAL_ERROR "Using the input as output must fail before writing: ${code} ${error}")
endif()
