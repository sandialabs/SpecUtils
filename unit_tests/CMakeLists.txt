cmake_minimum_required(VERSION 3.15...4.3)
cmake_policy(SET CMP0048 NEW)
project(SpecUtilsTests VERSION 1)

enable_testing()

# A directory path, not a boolean - `option()` only accepts ON/OFF and treated the "" as a false
#  default, so use a cache PATH variable instead.  Leave empty to skip the per-directory open tests.
set( ADD_TEST_SPEC_DIR "" CACHE PATH "Base directory containing sub-directories of valid spectrum files for test opening (optional)" )
set( testdir "${CMAKE_CURRENT_SOURCE_DIR}" )
set( test_data_dir ${CMAKE_CURRENT_SOURCE_DIR}/test_data )


# Set the CWD to the build folder, for Xcode at least
if( BUILD_AS_LOCAL_SERVER AND (CMAKE_GENERATOR STREQUAL "Xcode") )
    # Setting Xcode working directory requires cmake 3.17
    if( ${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.17.0" )
        set_target_properties(InterSpecExe PROPERTIES
            XCODE_GENERATE_SCHEME TRUE
            XCODE_SCHEME_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        )
    endif( ${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.17.0" )
endif( BUILD_AS_LOCAL_SERVER AND (CMAKE_GENERATOR STREQUAL "Xcode") )

if( PERFORM_DEVELOPER_CHECKS )
  # Only Boost headers are needed; Boost 1.89 removed the Boost.System stub library, so
  #  requesting the `system` component fails there.
  find_package( Boost REQUIRED )

  if( NOT Boost_FOUND )
    message(FATAL_ERROR "Couldnt Find Boost")
  endif( NOT Boost_FOUND )
endif( PERFORM_DEVELOPER_CHECKS )


# We'll look for an installed version of doctest first
find_package( doctest QUIET )

# If we didnt find the docktest package, see if the header is somewhere in the
#   standard search path, and if so, use that
if( NOT doctest_FOUND )
  # TODO: test this little part
  find_file( has_doctest "docktest.h" )
  if( has_doctest )
    set( doctest_FOUND YES )
    get_filename_component( DOCTEST_INCLUDE_DIR ${has_doctest} DIRECTORY )
  endif( has_doctest )
endif( NOT doctest_FOUND )


# But if we havent fount docktest, we'll Fetch it
if( NOT doctest_FOUND )
  include(FetchContent)
      
  FetchContent_Declare(
    doctest
    URL https://github.com/doctest/doctest/releases/download/v2.4.11/doctest.h
    URL_HASH SHA256=44FAA038E9C3F9728EFBDA143748D01124EA0A27F4BF78F35A15D8FAB2E039FB
    DOWNLOAD_NO_EXTRACT TRUE
  )

  FetchContent_GetProperties( doctest )
  FetchContent_MakeAvailable( doctest )

  set( DOCTEST_INCLUDE_DIR ${doctest_SOURCE_DIR} CACHE INTERNAL "Path to include folder for doctest")
endif( NOT doctest_FOUND )


# Make include for Doctest
include_directories( ${DOCTEST_INCLUDE_DIR} )

# Set some command line arguments that all/most of the tests will use
set( COMMON_TEST_ARGS --log_level=test_suite --report_level=detailed --catch_system_errors=yes )
set( DATA_DIR_ARGS --indir=\\"${CMAKE_CURRENT_SOURCE_DIR}/test_data\\" )


if( CMAKE_GENERATOR STREQUAL "Xcode" )
  list( APPEND COMMON_TEST_ARGS --no-colors=1 )
endif( CMAKE_GENERATOR STREQUAL "Xcode" )

add_executable( test_energy_calibration test_energy_calibration.cpp )
target_link_libraries( test_energy_calibration PRIVATE SpecUtils )
add_test( NAME TestEnergyCalibration
          COMMAND $<TARGET_FILE:test_energy_calibration> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
)


add_executable( test_spec_file_open test_spec_file_open.cpp )
target_link_libraries( test_spec_file_open PRIVATE SpecUtils )

# Optionally register one "open every file" test per sub-directory of ADD_TEST_SPEC_DIR.  Only do
#  this when the user actually points ADD_TEST_SPEC_DIR at a directory: globbing an empty base path
#  is malformed, and previously the loop used the never-set `${curdir}` and passed the fixed
#  ${DATA_DIR_ARGS} instead of the discovered directory, so it registered no working tests.
if( ADD_TEST_SPEC_DIR )
  file( GLOB children RELATIVE "${ADD_TEST_SPEC_DIR}" "${ADD_TEST_SPEC_DIR}/*" )
  foreach( child ${children} )
    set( filetestdir "${ADD_TEST_SPEC_DIR}/${child}" )
    if( IS_DIRECTORY "${filetestdir}" )
      # Spaces in the path would be split into separate command-line arguments, so encode them as
      #  %20; test_spec_file_open decodes %20 back to spaces and strips the surrounding quotes.
      string( REPLACE " " "%20" filetestdir_arg "${filetestdir}" )
      add_test( NAME "Test open ${child}"
                COMMAND $<TARGET_FILE:test_spec_file_open> ${COMMON_TEST_ARGS} -- --indir=\\"${filetestdir_arg}\\" )
    endif()
  endforeach()
endif()


add_executable( test_iso_time_string test_iso_time_string.cpp )
target_link_libraries( test_iso_time_string PRIVATE SpecUtils )
add_test(
  NAME TestIsoTimeString
  COMMAND $<TARGET_FILE:test_iso_time_string> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)

add_executable( test_safe_get_line test_safe_get_line.cpp )
target_link_libraries( test_safe_get_line PRIVATE SpecUtils )
add_test(
  NAME TestSafeGetLine
  COMMAND $<TARGET_FILE:test_safe_get_line> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_time_from_string test_time_from_string.cpp )
target_link_libraries( test_time_from_string PRIVATE SpecUtils )
add_test(
  NAME TestTimeFromString
  COMMAND $<TARGET_FILE:test_time_from_string> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_string_functions test_string_functions.cpp )
target_link_libraries( test_string_functions PRIVATE SpecUtils )
add_test(
  NAME TestUtilityStringFunctions
  COMMAND $<TARGET_FILE:test_string_functions> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_split_to_floats_and_ints test_split_to_floats_and_ints.cpp )
target_link_libraries( test_split_to_floats_and_ints PRIVATE SpecUtils )
add_test(
  NAME TestSplitToFloats
  COMMAND $<TARGET_FILE:test_split_to_floats_and_ints> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_utf8_limit_str_size test_utf8_limit_str_size.cpp )
target_link_libraries( test_utf8_limit_str_size PRIVATE SpecUtils )
add_test(
  NAME TestUtf8LimitStrSize
  COMMAND $<TARGET_FILE:test_utf8_limit_str_size> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_utf8_str_len test_utf8_str_len.cpp )
target_link_libraries( test_utf8_str_len PRIVATE SpecUtils )
add_test(
  NAME TestUtf8StrLen
  COMMAND $<TARGET_FILE:test_utf8_str_len> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)

add_executable( test_cubic_spline test_cubic_spline.cpp )
target_link_libraries( test_cubic_spline PRIVATE SpecUtils )
add_test(
  NAME TestCubicSpline
  COMMAND $<TARGET_FILE:test_cubic_spline> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)


add_executable( test_filesystem_functions test_filesystem_functions.cpp )
target_link_libraries( test_filesystem_functions PRIVATE SpecUtils )
# test_filesystem_functions uses std::filesystem in the tests, so it needs at least C++17
target_compile_features( test_filesystem_functions PRIVATE cxx_std_17 )
add_test(
  NAME testUtilityFilesystemFunctions
  COMMAND $<TARGET_FILE:test_filesystem_functions> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
)

add_executable( test_rebin_by_lower_energy test_rebin_by_lower_energy.cpp )
target_link_libraries( test_rebin_by_lower_energy PRIVATE SpecUtils )
add_test(
  NAME TestRebinByLowerEnergy
  COMMAND $<TARGET_FILE:test_rebin_by_lower_energy> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
)

add_executable( test_spec_file_roundtrip test_spec_file_roundtrip.cpp )
target_link_libraries( test_spec_file_roundtrip PRIVATE SpecUtils )
add_test(
  NAME TestSpecFileRoundtrip
  COMMAND $<TARGET_FILE:test_spec_file_roundtrip> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  WORKING_DIRECTORY ${test_data_dir}
)

add_executable( test_root_histograms test_root_histograms.cpp )
target_link_libraries( test_root_histograms PRIVATE SpecUtils )
add_test(
  NAME TestRootHistograms
  COMMAND $<TARGET_FILE:test_root_histograms> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
)

if( SpecUtils_ENABLE_URI_SPECTRA )
  add_executable( test_uri_spectrum test_uri_spectrum.cpp )
  target_link_libraries( test_uri_spectrum PRIVATE SpecUtils )
  add_test(
    NAME test_uri_spectrum
    COMMAND $<TARGET_FILE:test_uri_spectrum> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  )
endif()

if( SpecUtils_BUILD_CONVERT )
  add_executable( test_spec_file_convert test_spec_file_convert.cpp )
  target_link_libraries( test_spec_file_convert PRIVATE SpecUtilsConvert )
  add_test(
    NAME TestSpecFileConvert
    COMMAND $<TARGET_FILE:test_spec_file_convert> ${COMMON_TEST_ARGS}
  )
endif( SpecUtils_BUILD_CONVERT )

if( SpecUtils_C_BINDINGS )
  add_executable( test_c_interface test_c_interface.cpp )
  target_link_libraries( test_c_interface PRIVATE SpecUtils )
  add_test(
    NAME test_c_interface
    COMMAND $<TARGET_FILE:test_c_interface> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  )
endif( SpecUtils_C_BINDINGS )

if( PERFORM_DEVELOPER_CHECKS AND (Boost_VERSION VERSION_GREATER_EQUAL "1.81.0") )
  add_executable( test_hash test_hash.cpp )
  target_link_libraries( test_hash PRIVATE SpecUtils Boost::headers )
  target_include_directories( test_hash PUBLIC ../3rdparty )
  add_test(
    NAME test_hash
    COMMAND $<TARGET_FILE:test_hash> ${COMMON_TEST_ARGS} -- ${DATA_DIR_ARGS}
  )
endif()
