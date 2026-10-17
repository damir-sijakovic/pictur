# Renders an example to a PNG and compares it with its reference image.
#   cmake -DEXE=... -DARGS="a;b" -DNAME=... -DREF_DIR=... -DOUT_DIR=... -DDIFF=... [-DUPDATE=1] -P image_test.cmake
# With UPDATE=1 the rendered image replaces the reference instead.

set(out "${OUT_DIR}/${NAME}.png")
file(MAKE_DIRECTORY "${OUT_DIR}")
execute_process(COMMAND "${EXE}" ${ARGS} --png "${out}" RESULT_VARIABLE result OUTPUT_QUIET)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "${EXE} failed (${result})")
endif()

if(UPDATE)
    file(COPY_FILE "${out}" "${REF_DIR}/${NAME}.png")
    message(STATUS "updated ${REF_DIR}/${NAME}.png")
    return()
endif()

execute_process(COMMAND "${DIFF}" "${REF_DIR}/${NAME}.png" "${out}" "${OUT_DIR}/${NAME}_diff.png"
                RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "${NAME} differs from its reference")
endif()
