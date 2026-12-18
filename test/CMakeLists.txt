#=============================================================================
# Kynema Testing
#=============================================================================

# Check if mesh submodule is populated
file(GLOB RESULT ${CMAKE_SOURCE_DIR}/test/meshes/*)
list(LENGTH RESULT RES_LEN)
if(RES_LEN EQUAL 0)
  message(WARNING
"Testing is enabled, but the mesh submodule is not initialized.\
 You should 'git submodule init' and 'git submodule update'\
 before running the tests.")
endif()

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/CTestCustom.cmake ${CMAKE_BINARY_DIR}/CTestCustom.cmake)

add_executable(module-picard-test test_picard.cpp)
target_link_libraries(module-picard-test PRIVATE ${KYNEMA_DRIVER_LIB_NAME})
if(KYNEMA_DRIVER_ENABLE_CUDA)
  set_cuda_build_properties(module-picard-test)
endif()
add_test(NAME module-picard
  COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
    $<TARGET_FILE:module-picard-test> ${MPIEXEC_POSTFLAGS})
set_tests_properties(module-picard PROPERTIES LABELS "regression" TIMEOUT 90 RUN_SERIAL TRUE)

add_executable(module-exchange-test test_exchange.cpp)
target_link_libraries(module-exchange-test PRIVATE ${KYNEMA_DRIVER_LIB_NAME})
if(KYNEMA_DRIVER_ENABLE_CUDA)
  set_cuda_build_properties(module-exchange-test)
endif()

if(KYNEMA_DRIVER_TEST_WITH_FCOMPARE)
  set(FCOMPARE_EXE "${FCOMPARE_EXE}" CACHE STRING "Path to fcompare executable for regression tests")
  if("${KYNEMA_DRIVER_REFERENCE_GOLDS_DIRECTORY}" STREQUAL "")
    message(FATAL_ERROR "To reference gold files, KYNEMA_DRIVER_REFERENCE_GOLDS_DIRECTORY must be set and exist")
  else()
    set(GOLD_FILES_DIRECTORY ${KYNEMA_DRIVER_REFERENCE_GOLDS_DIRECTORY}/${CMAKE_SYSTEM_NAME}/${CMAKE_CXX_COMPILER_ID}/${CMAKE_CXX_COMPILER_VERSION})
    message(STATUS "Test golds directory for fcompare: ${GOLD_FILES_DIRECTORY}")
  endif()
endif()

if(KYNEMA_DRIVER_SAVE_GOLDS)
  if("${KYNEMA_DRIVER_SAVED_GOLDS_DIRECTORY}" STREQUAL "")
    message(FATAL_ERROR "To save gold files, KYNEMA_DRIVER_SAVED_GOLDS_DIRECTORY must be set and the directory exist")
  else()
    if(EXISTS ${KYNEMA_DRIVER_SAVED_GOLDS_DIRECTORY})
      set(SAVED_GOLDS_DIRECTORY ${KYNEMA_DRIVER_SAVED_GOLDS_DIRECTORY}/${CMAKE_SYSTEM_NAME}/${CMAKE_CXX_COMPILER_ID}/${CMAKE_CXX_COMPILER_VERSION})
      message(STATUS "Gold files will be saved to: ${SAVED_GOLDS_DIRECTORY}")
    else()
      message(FATAL_ERROR "Specified directory for saving gold files does not exist: ${KYNEMA_DRIVER_SAVED_GOLDS_DIRECTORY}")
    endif()
  endif()
endif()

#=============================================================================
# Functions for adding tests / Categories of tests
#=============================================================================
macro(setup_test)
    # A macro sets variables of its caller: drop those of an earlier test
    unset(PLOT_GOLD)
    unset(PLOT_TEST)
    unset(SAVE_GOLDS_COMMAND)
    unset(FCOMPARE_COMMAND)
    set(CURRENT_TEST_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/test_files/${TEST_NAME})
    set(CURRENT_TEST_BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/test_files/${TEST_NAME})
    if(NOT "${TEST_NAME}" MATCHES "^ugf-ugf")
      set(PLOT_GOLD ${GOLD_FILES_DIRECTORY}/${TEST_NAME}/plt00010)
      set(PLOT_TEST ${CURRENT_TEST_BINARY_DIR}/plt00010)
    endif()
    file(MAKE_DIRECTORY ${CURRENT_TEST_BINARY_DIR})
    file(GLOB TEST_FILES "${CURRENT_TEST_SOURCE_DIR}/*")
    file(COPY ${TEST_FILES} DESTINATION "${CURRENT_TEST_BINARY_DIR}/")
    set(TEST_NP 2)
    set(MPI_COMMANDS "${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} ${TEST_NP} ${MPIEXEC_PREFLAGS}")
    if(AMReX_CUDA OR AMReX_HIP OR AMReX_SYCL)
      set(FCOMPARE_TOLERANCE "-r 1e-10 --abs_tol 1.0e-12")
    endif()
    if(KYNEMA_DRIVER_SAVE_GOLDS AND (NOT "${TEST_NAME}" MATCHES "^ugf-ugf"))
      file(MAKE_DIRECTORY ${SAVED_GOLDS_DIRECTORY}/${TEST_NAME})
      set(SAVE_GOLDS_COMMAND "&& cp -R ${PLOT_TEST} ${SAVED_GOLDS_DIRECTORY}/${TEST_NAME}/")
    endif()
    if(KYNEMA_DRIVER_TEST_WITH_FCOMPARE AND (NOT "${TEST_NAME}" MATCHES "^ugf-ugf"))
      set(FCOMPARE_COMMAND "&& CUDA_LAUNCH_BLOCKING=1 ${FCOMPARE_EXE} ${FCOMPARE_TOLERANCE} ${PLOT_GOLD} ${PLOT_TEST}")
    endif()
    execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink
                    ${CMAKE_CURRENT_SOURCE_DIR}/meshes
                    ${CURRENT_TEST_BINARY_DIR}/meshes)
endmacro(setup_test)

# Standard regression test
# Usage: add_test_r(TEST_NAME [COST])
function(add_test_r TEST_NAME)
    setup_test()
    add_test(${TEST_NAME} bash -c "set -o pipefail && ${MPI_COMMANDS} ${CMAKE_BINARY_DIR}/${KYNEMA_DRIVER_EXE_NAME} ${MPIEXEC_POSTFLAGS} ${CURRENT_TEST_BINARY_DIR}/${TEST_NAME}.yaml 2>&1 | tee ${TEST_NAME}.log ${SAVE_GOLDS_COMMAND} ${FCOMPARE_COMMAND}")
    # Set properties for test
    set_tests_properties(${TEST_NAME} PROPERTIES
                         TIMEOUT 14400
                         PROCESSORS ${TEST_NP}
                         WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}/"
                         LABELS "regression"
                         ATTACHED_FILES "${CURRENT_TEST_BINARY_DIR}/${TEST_NAME}.log")
    if(ARGC GREATER 1)
      set_tests_properties(${TEST_NAME} PROPERTIES COST ${ARGV1})
    endif()
endfunction(add_test_r)

# Regression tests excluded from CI
# Usage: add_test_re(TEST_NAME [COST])
function(add_test_re TEST_NAME)
    add_test_r(${TEST_NAME} ${ARGN})
    set_tests_properties(${TEST_NAME} PROPERTIES LABELS "regression;no-ci")
endfunction(add_test_re)

# Regression test with dependency
# Usage: add_test_rd(TEST_NAME TEST_DEPENDENCY [COST])
function(add_test_rd TEST_NAME TEST_DEPENDENCY)
    add_test_r(${TEST_NAME} ${ARGN})
    set_tests_properties(${TEST_NAME} PROPERTIES FIXTURES_REQUIRED fixture_${TEST_DEPENDENCY})
    set_tests_properties(${TEST_DEPENDENCY} PROPERTIES FIXTURES_SETUP fixture_${TEST_DEPENDENCY})
endfunction(add_test_rd)

# Regression test with reference results in test/reference/TEST_NAME
# Usage: add_test_ref(TEST_NAME [options of check_reference.py])
function(add_test_ref TEST_NAME)
    setup_test()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME ${TEST_NAME}
      COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/check_reference.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/reference/${TEST_NAME}" ${ARGN} --
        ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} ${TEST_NP} ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        ${TEST_NAME}.yaml)
    set_tests_properties(${TEST_NAME} PROPERTIES
                         TIMEOUT 600
                         PROCESSORS ${TEST_NP}
                         WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}/"
                         LABELS "regression")
endfunction(add_test_ref)

#=============================================================================
# Regression tests
#=============================================================================
if(KYNEMA_DRIVER_ENABLE_SGF AND KYNEMA_DRIVER_ENABLE_UGF)
add_test_r(sphere 848.42)
add_test_r(sgf-ugf-cylinder 332.08)
add_test_r(sgf-ugf-cylinder-motion 393.82)
add_test_r(zalesak 163.32)
add_test_r(hybrid-multi-cylinder 635.89)
add_test_r(flat-surface 384.73)
add_test_r(sloshing-tank 365.28)
add_test_r(linear-waves 528.14)
add_test_r(dam-break-block 289.58)
add_test_r(abl-bndry-output 284.95)
add_test_rd(abl-bndry-input abl-bndry-output 122.83)
add_test_re(stokes-waves-cylinder 781.64)
endif()

# Modules that exchange JSON. Without SGF, only the mock modules run.
set(TEST_NAME coupled-line)
setup_test()
add_test(NAME module-exchange
  COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
    $<TARGET_FILE:module-exchange-test> ${MPIEXEC_POSTFLAGS})
set_tests_properties(module-exchange PROPERTIES
  WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS "regression"
  TIMEOUT 300 RUN_SERIAL TRUE)
if(KYNEMA_DRIVER_ENABLE_SGF)
  add_test_ref(coupled-line)
  add_test_ref(coupled-line-series)
  file(COPY "${CURRENT_TEST_SOURCE_DIR}/coupled-line.inp"
       DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/test_files/coupled-line-series/")
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME coupled-line-invalid
    COMMAND ${Python3_EXECUTABLE} "${CURRENT_TEST_SOURCE_DIR}/check_invalid.py"
      ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS})
  set_tests_properties(coupled-line-invalid PROPERTIES
    WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS "regression"
    TIMEOUT 600 RUN_SERIAL TRUE)
endif()

if(KYNEMA_DRIVER_ENABLE_UGF)
add_test_r(ugf-ugf-cylinder 430.98)
add_test_r(ugf-ugf-cylinder-motion 483.16)
set(TEST_NAME ugf-ugf-cylinder)
setup_test()
add_test(NAME ugf-ugf-unequal-picard
  COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
    $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
    unequal-picard.yaml)
set_tests_properties(ugf-ugf-unequal-picard PROPERTIES
  WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression
  TIMEOUT 14400 RUN_SERIAL TRUE)
endif()
if(KYNEMA_DRIVER_ENABLE_SGF OR KYNEMA_DRIVER_ENABLE_UGF)
  set(TEST_NAME flat-surface)
  setup_test()
  if(NOT KYNEMA_DRIVER_ENABLE_FMB AND KYNEMA_DRIVER_ENABLE_SGF)
    add_test(NAME cli-disabled-fmb
      COMMAND $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> driver-sgf-fmb.yaml)
    set_tests_properties(cli-disabled-fmb PROPERTIES
      WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression
      WILL_FAIL TRUE TIMEOUT 90 RUN_SERIAL TRUE)
  endif()
  if(KYNEMA_DRIVER_ENABLE_SGF)
    add_test(NAME sgf-cli-single
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --sgf 2 driver-sgf-only.yaml)
    set_tests_properties(sgf-cli-single PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE
      FAIL_REGULAR_EXPRESSION "Overset update interval")
  endif()
  if(KYNEMA_DRIVER_ENABLE_UGF)
    add_test(NAME ugf-cli-single
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --ugf 2 driver-ugf-only.yaml)
    set_tests_properties(ugf-cli-single PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE
      FAIL_REGULAR_EXPRESSION "Overset update interval")
  endif()
  if(KYNEMA_DRIVER_ENABLE_FMB AND KYNEMA_DRIVER_ENABLE_SGF)
    add_test(NAME sgf-fmb-cli
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --sgf 2 --fmb 1 driver-sgf-fmb.yaml)
    set_tests_properties(sgf-fmb-cli PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE
      FAIL_REGULAR_EXPRESSION "Overset update interval")
  endif()
  if(KYNEMA_DRIVER_ENABLE_FMB AND KYNEMA_DRIVER_ENABLE_UGF)
    add_test(NAME ugf-fmb-cli
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --ugf 2 --fmb 1 driver-ugf-fmb.yaml)
    set_tests_properties(ugf-fmb-cli PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE
      FAIL_REGULAR_EXPRESSION "Overset update interval")
  endif()
  if(KYNEMA_DRIVER_ENABLE_FMB AND KYNEMA_DRIVER_ENABLE_UGF AND KYNEMA_DRIVER_ENABLE_SGF)
    add_test(NAME all-modules-cli
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --sgf 2 --ugf 2 --fmb 1 driver-all.yaml)
    set_tests_properties(all-modules-cli PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE)
    add_test(NAME partitioned-modules-cli
      COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
        $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
        --sgf 1 --ugf 1 --fmb 1 driver-all.yaml)
    set_tests_properties(partitioned-modules-cli PROPERTIES WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS regression TIMEOUT 90 RUN_SERIAL TRUE)
  endif()
endif()

if(KYNEMA_DRIVER_ENABLE_SGF AND KYNEMA_DRIVER_ENABLE_UGF AND KYNEMA_UGF_USES_KYNEMA_FMB)
  add_test_r(floating-block)
endif()
if(KYNEMA_DRIVER_ENABLE_FMB)
  set(TEST_NAME fmb-6dof-modular)
  setup_test()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME fmb-6dof-modular
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/check_reference.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/reference/fmb-6dof-modular"
      --rtol 0 --atol 1e-10 --
      ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
      --fmb 1 driver-regression.yaml)
  add_test(NAME fmb-6dof-modular-picard
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/check_reference.py"
      "${CMAKE_CURRENT_SOURCE_DIR}/reference/fmb-6dof-modular"
      --rtol 0 --atol 1e-10 --
      ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
      --fmb 2 driver-regression-picard.yaml)
  set_tests_properties(fmb-6dof-modular fmb-6dof-modular-picard PROPERTIES
    WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}"
    LABELS "regression" RUN_SERIAL TRUE TIMEOUT 90
    FAIL_REGULAR_EXPRESSION "Overset update interval")
  add_test(NAME fmb-prescribed-invalid
    COMMAND ${Python3_EXECUTABLE} "${CURRENT_TEST_SOURCE_DIR}/check_invalid_prescribed.py"
      ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS} --fmb 1)
  set_tests_properties(fmb-prescribed-invalid PROPERTIES
    WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}"
    LABELS "regression" RUN_SERIAL TRUE TIMEOUT 210)
  add_test(NAME fmb-picard-invalid
    COMMAND ${Python3_EXECUTABLE} "${CURRENT_TEST_SOURCE_DIR}/check_invalid_picard.py"
      ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS} --fmb 1)
  set_tests_properties(fmb-picard-invalid PROPERTIES
    WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}"
    LABELS "regression" RUN_SERIAL TRUE TIMEOUT 210)
  add_test(NAME fmb-cli-single
    COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
      --fmb 1 driver-fmb.yaml)
  add_test(NAME fmb-cli-multiple
    COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 3 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
      --fmb 2 driver-fmb-multiple.yaml)
  add_test(NAME fmb-cli-max-time
    COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
      $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> ${MPIEXEC_POSTFLAGS}
      --fmb 1 driver-fmb-max-time.yaml)
  set_tests_properties(fmb-cli-max-time PROPERTIES
    PASS_REGULAR_EXPRESSION "KynemaFMB final time: 0.25 seconds")
  set_tests_properties(fmb-cli-single fmb-cli-multiple fmb-cli-max-time PROPERTIES
    FAIL_REGULAR_EXPRESSION "Overset update interval")
  add_test(NAME cli-no-modules
    COMMAND $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> driver-no-modules.yaml)
  add_test(NAME cli-invalid-ranks
    COMMAND $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> --fmb 0 driver-fmb.yaml)
  add_test(NAME cli-missing-instances
    COMMAND $<TARGET_FILE:${KYNEMA_DRIVER_EXE_NAME}> driver-fmb-multiple.yaml)
  set_tests_properties(cli-no-modules cli-invalid-ranks cli-missing-instances
    PROPERTIES WILL_FAIL TRUE)
  set_tests_properties(fmb-cli-single fmb-cli-multiple fmb-cli-max-time
    cli-no-modules cli-invalid-ranks cli-missing-instances PROPERTIES
    WORKING_DIRECTORY "${CURRENT_TEST_BINARY_DIR}" LABELS "regression"
    TIMEOUT 90 RUN_SERIAL TRUE)
endif()
