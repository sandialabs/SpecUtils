cmake_minimum_required(VERSION 3.15...4.3)

cmake_policy(SET CMP0091 NEW)  # Use CMAKE_MSVC_RUNTIME_LIBRARY

# When built standalone, pick a sensible default C++ standard.  When consumed
# as a subdirectory (e.g. inside InterSpec) the parent project's setting is
# inherited so the whole build uses a single, consistent standard.  The real
# minimum SpecUtils needs is declared per-target via target_compile_features
# below (C++11, raised to C++17 when SpecUtils_USE_FROM_CHARS is enabled).
if( NOT DEFINED CMAKE_CXX_STANDARD )
  set( CMAKE_CXX_STANDARD 11 )
  set( CMAKE_CXX_STANDARD_REQUIRED ON )
endif()

project( SpecUtils VERSION 1.0.0 )

option( SpecUtils_ENABLE_D3_CHART "Enables exporting of the D3 chart format" ON )
option( SpecUtils_D3_SUPPORT_FILE_STATIC "Compiles the JS and CSS files into memory, rather than reading files on disk; disable to allow changing JS/CSS without having to recompile" ON )
option( SpecUtils_ENABLE_URI_SPECTRA "Enables encoding/decoding spectra to URIs (for, ex, QR-codes) - requires linking to zlib" OFF )
option( SpecUtils_USE_WT_THREADPOOL "Whether or not to use the Wt thread pool (only for use within InterSpec)" OFF )
option( SpecUtils_USING_NO_THREADING "Whether to disable multithreading" OFF )
option( SpecUtils_BUILD_UNIT_TESTS "Builds unit tests" OFF )
option( SpecUtils_BUILD_FUZZING_TESTS "Builds fuzzing tests, requires clang" OFF )
option( SpecUtils_BUILD_REGRESSION_TEST "Creates executable to perform interactive regression test" OFF )
option( SpecUtils_BUILD_EXAMPLE "Builds example SpecUtil applications" OFF )
option( SpecUtils_JAVA_SWIG "Creates swig/java bindings to the c++ code" OFF )
option( SpecUtils_C_BINDINGS "Creates C bindings to the c++ code" OFF )
option( SpecUtils_INJA_TEMPLATES "Creates inja template interface" OFF )
option( SpecUtils_USE_SIMD "Use SIMD operations; i386/x64 only right now, and very alpha, and extremely minimally used" OFF )
option( SpecUtils_ENABLE_EQUALITY_CHECKS "Enables the equal_enough(...) functions for comparing two spectrum files." OFF )  #code size is only reason to default to off, I think
option( PERFORM_DEVELOPER_CHECKS "Performs additional computationally expensive tests during execution (requires linking to boost)" OFF )
option( SpecUtils_SHARED_LIB "Whether to compile a shared, or static library" OFF )
option( SpecUtils_BUILD_CONVERT "Builds the SpecUtilsConvert library, to convert/filter/sum files, including with a command line syntax (requires C++17)" OFF )


set( SpecUtils_FLT_PARSE_METHOD "default_value" CACHE STRING [[How to parse lists of numbers.
Choose one of: FastFloat, FromChars, boost, strtod.
Boost is fastest, FromChars requires a C++17 conformant compiler and runtime (note Apple clang does not implement),
FastFloat requires having the header somewhere findable (or Fetching it), and strod is the slowest.
]])
set_property( CACHE SpecUtils_FLT_PARSE_METHOD PROPERTY STRINGS "FastFloat" "FromChars" "boost" "strtod" )


# Determine how we should parse floats/ints - we'll prefer boost, if it has been found,
# or else we'll look for `fast_float` if its around, then if the compiler supports
#   `std::from_chars`, we'll use that.  Otherwise we'll use fast_float if CMake has been
#   allowed to "Fetch" it (SpecUtils_FETCH_FAST_FLOAT), or else we'll default to strtod.
if( (NOT DEFAULT_NUMBER_PARSE_METHOD) AND Boost_FOUND )
  set( DEFAULT_NUMBER_PARSE_METHOD "boost" )
endif( (NOT DEFAULT_NUMBER_PARSE_METHOD) AND Boost_FOUND )

if( NOT DEFAULT_NUMBER_PARSE_METHOD )
  find_file(FAST_FLOAT_FILE_PATH fast_float.h HINTS ${CMAKE_PREFIX_PATH} ${CMAKE_PREFIX_PATH}/include )
  if( FAST_FLOAT_FILE_PATH )
    set( DEFAULT_NUMBER_PARSE_METHOD "FastFloat" )
  else( FAST_FLOAT_FILE_PATH )
    if( (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
          AND (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12.0) )
      set( DEFAULT_NUMBER_PARSE_METHOD "FromChars" )
    elseif( (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
          AND NOT (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "AppleClang")
          AND (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16.0) )
      set( DEFAULT_NUMBER_PARSE_METHOD "FromChars" )
    elseif( MSVC AND (MSVC_VERSION VERSION_GREATER_EQUAL 1920) )
      set( DEFAULT_NUMBER_PARSE_METHOD "FromChars" )
    elseif( (CMAKE_CXX_COMPILER_ID STREQUAL "Intel")
          AND (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER 19.0) )
      set( DEFAULT_NUMBER_PARSE_METHOD "FromChars" )
    endif()
  endif( FAST_FLOAT_FILE_PATH )

  if( NOT DEFAULT_NUMBER_PARSE_METHOD )
    if( SpecUtils_FETCH_FAST_FLOAT )
      set( DEFAULT_NUMBER_PARSE_METHOD "FastFloat" )
    else( SpecUtils_FETCH_FAST_FLOAT )
      set( DEFAULT_NUMBER_PARSE_METHOD "strtod" ) # Slowest, but always available
    endif( SpecUtils_FETCH_FAST_FLOAT )
  endif( NOT DEFAULT_NUMBER_PARSE_METHOD )
endif( NOT DEFAULT_NUMBER_PARSE_METHOD )

if( (NOT DEFINED SpecUtils_FLT_PARSE_METHOD OR SpecUtils_FLT_PARSE_METHOD STREQUAL "default_value") 
    AND DEFAULT_NUMBER_PARSE_METHOD )
    if( DEFAULT_NUMBER_PARSE_METHOD STREQUAL "strtod" )
      message( STATUS "SpecUtils is defaulting to strtod to parse numbers, which is slow - see SpecUtils_FLT_PARSE_METHOD" )
    endif( DEFAULT_NUMBER_PARSE_METHOD STREQUAL "strtod" )
    set(SpecUtils_FLT_PARSE_METHOD ${DEFAULT_NUMBER_PARSE_METHOD} CACHE STRING "Choose an option" FORCE)
endif()



# If we are building this on Windows, not as a sub-project, lets enable selecting C++ runtime
if( MSVC AND SpecUtils_BUILD_UNIT_TESTS )
  get_directory_property(hasParent PARENT_DIRECTORY)
  if(NOT hasParent)
    option(${PROJECT_NAME}_USE_MSVC_MultiThreadDLL "Use dynamically-link runtime library." OFF)

    if( ${PROJECT_NAME}_USE_MSVC_MultiThreadDLL)
      set(Boost_USE_STATIC_RUNTIME OFF)
      set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    else()
      set(Boost_USE_STATIC_RUNTIME ON)
      set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    message(STATUS "Using CMAKE_MSVC_RUNTIME_LIBRARY ${CMAKE_MSVC_RUNTIME_LIBRARY}")
  endif(NOT hasParent)
endif( MSVC AND SpecUtils_BUILD_UNIT_TESTS )


if( SpecUtils_BUILD_EXAMPLE )
  add_subdirectory( examples )
endif( SpecUtils_BUILD_EXAMPLE )


set( THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty" )

set( sources
     src/SpecFile.cpp
     src/SpecFile_pcf.cpp
     src/SpecFile_cnf.cpp
     src/SpecFile_n42.cpp
     src/SpecFile_spc.cpp
     src/SpecFile_aspect.cpp
     src/SpecFile_chn.cpp
     src/SpecFile_spe.cpp
     src/SpecFile_csv.cpp
     src/SpecFile_gr135.cpp
     src/SpecFile_aram.cpp
     src/SpecFile_lis.cpp
     src/SpecFile_lzs.cpp
     src/SpecFile_phd.cpp
     src/SpecFile_tka.cpp
     src/SpecFile_asc.cpp
     src/SpecFile_lsrm.cpp
     src/SpecFile_mca.cpp
     src/SpecFile_spmdf.cpp
     src/SpecFile_mps.cpp
     src/SpecFile_multiact.cpp
     src/SpecFile_mpa.cpp
     src/SpecFile_root.cpp
     src/RootHistograms.cpp
     src/SpecFile_uraider.cpp
     src/SpecFile_radiacode.cpp
     src/SpecFile_xml_other.cpp
     src/SpecFile_json.cpp
     src/SpecUtilsAsync.cpp
     src/SerialToDetectorModel.cpp
     src/EnergyCalibration.cpp
     src/CubicSpline.cpp
     src/StringAlgo.cpp
     src/Filesystem.cpp
     src/DateTime.cpp
     src/ParseUtils.cpp
     src/SpecFile_location.cpp
     src/CAMIO.cpp
     README.md
)

set( headers
     SpecUtils/SpecFile.h
     SpecUtils/SpecUtilsAsync.h
     SpecUtils/SpecUtils_config.h.in
     SpecUtils/SerialToDetectorModel.h
     SpecUtils/EnergyCalibration.h
     SpecUtils/CubicSpline.h
     SpecUtils/StringAlgo.h
     SpecUtils/Filesystem.h
     SpecUtils/DateTime.h
     SpecUtils/ParseUtils.h
     SpecUtils/SpecFile_location.h
     SpecUtils/SpecFile_root.h
     SpecUtils/RootHistograms.h
     SpecUtils/RapidXmlUtils.hpp
     SpecUtils/CAMIO.h
)

if( SpecUtils_INJA_TEMPLATES )
  list( APPEND sources src/SpecFile_template.cpp )
endif ( SpecUtils_INJA_TEMPLATES )

if( SpecUtils_ENABLE_D3_CHART )
  list( APPEND sources src/D3SpectrumExport.cpp )
  list( APPEND headers SpecUtils/D3SpectrumExport.h
                       SpecUtils/D3SpectrumExportResources.h.in )


# IMPORTANT: These 2 lists below must be of same length, corresponding with each index
#   For outputting necessary library in D3 HTML files
  set( D3_SUPPORT_FILES
       d3.v3.min.js
       SpectrumChartD3.js
       SpectrumChartD3.css
  )

  set( D3_SUPPORT_FILE_MACROS
       D3_MIN_JS
       SPECTRUM_CHART_D3_JS
       SPECTRUM_CHART_D3_CSS
  )

# https://stackoverflow.com/questions/7932205/parallel-iteration-over-lists-in-makefile-or-cmake-file
  list(LENGTH D3_SUPPORT_FILES D3_SUPPORT_FILES_LENGTH)
  math(EXPR D3_SUPPORT_FILES_LAST_INDEX "${D3_SUPPORT_FILES_LENGTH} - 1")

# Set the corresponding file content for each library file
  foreach(index RANGE ${D3_SUPPORT_FILES_LAST_INDEX})
    list(GET D3_SUPPORT_FILES ${index} D3_SUPPORT_FILE_NAME)
    list(GET D3_SUPPORT_FILE_MACROS ${index} D3_SUPPORT_FILE_MACRO_NAME)

    if( SpecUtils_D3_SUPPORT_FILE_STATIC )
      #Read file into hex array reads source file contents as hex string
      file(READ "d3_resources/${D3_SUPPORT_FILE_NAME}" hexString HEX)
      string(LENGTH ${hexString} hexStringLength)
      set(hexString "${hexString}00")
      math(EXPR arraySize "${hexStringLength} / 2")

      # adds '0x' prefix and comma suffix before and after every byte respectively
      string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " arrayValues ${hexString})
      # removes trailing comma
      string(REGEX REPLACE ", $" "" arrayValues ${arrayValues})

      # declares byte array and the length variables
      set( ${D3_SUPPORT_FILE_MACRO_NAME}_ARR "const unsigned char ${D3_SUPPORT_FILE_MACRO_NAME}[] = { ${arrayValues} };")
      set( ${D3_SUPPORT_FILE_MACRO_NAME}_LEN "const size_t ${D3_SUPPORT_FILE_MACRO_NAME}_SIZE = ${arraySize};")
    else( SpecUtils_D3_SUPPORT_FILE_STATIC )
       set( SpecUtils_D3_SCRIPTS_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/d3_resources" CACHE STRING "Directory to read D3 JS and CSS files from at runtime" )
       # Normalize to forward slashes so the path embeds cleanly in a C string literal; a Windows
       #  path with backslashes would otherwise create invalid escape sequences (e.g. \U, \b).
       file( TO_CMAKE_PATH "${SpecUtils_D3_SCRIPTS_RUNTIME_DIR}" SpecUtils_D3_SCRIPTS_RUNTIME_DIR_CSTR )
       set( D3_SUPPORT_FILE_RUNTIME_DIR "const char * const D3_SCRIPT_RUNTIME_DIR = \"${SpecUtils_D3_SCRIPTS_RUNTIME_DIR_CSTR}\";" )
       set( ${D3_SUPPORT_FILE_MACRO_NAME}_FILE "const char * const ${D3_SUPPORT_FILE_MACRO_NAME}_FILENAME = \"${D3_SUPPORT_FILE_NAME}\";" )
    endif( SpecUtils_D3_SUPPORT_FILE_STATIC )
  endforeach()

#We will create D3SpectrumExportResources.h that holds all the js/css, but this
#  is only done at CMake generation time, not build time, so can get out of date
#  See https://cmake.org/pipermail/cmake/2012-May/050221.html for a potential fix
  configure_file( "${CMAKE_CURRENT_SOURCE_DIR}/SpecUtils/D3SpectrumExportResources.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/D3SpectrumExportResources.h"
  )

  list( APPEND OTHER_SUPPORT_FILES
        d3_resources/SpectrumChartD3.js
        d3_resources/SpectrumChartD3.css
  )
endif( SpecUtils_ENABLE_D3_CHART )

if( SpecUtils_ENABLE_URI_SPECTRA )
  list( APPEND headers SpecUtils/UriSpectrum.h SpecUtils/UriLossySpectrum.h )
  list( APPEND sources src/UriSpectrum.cpp src/UriLossySpectrum.cpp src/SpecFile_uri.cpp )
  if( ZLIB_USE_STATIC_LIBS )
    set( _orig_suffixes ${CMAKE_FIND_LIBRARY_SUFFIXES} )
    if( WIN32 )
      set( CMAKE_FIND_LIBRARY_SUFFIXES .lib .a )
    else()
      set( CMAKE_FIND_LIBRARY_SUFFIXES .a )
    endif()
  endif()

  find_package( ZLIB REQUIRED )

  if( ZLIB_USE_STATIC_LIBS )
    set( CMAKE_FIND_LIBRARY_SUFFIXES ${_orig_suffixes} )
  endif()
endif( SpecUtils_ENABLE_URI_SPECTRA )



if( SpecUtils_C_BINDINGS )
  list( APPEND headers bindings/c/SpecUtils_c.h )
  list( APPEND sources bindings/c/SpecUtils_c.cpp )
endif( SpecUtils_C_BINDINGS )

if( SpecUtils_SHARED_LIB )
  set( SpecUtils_LIB_TYPE SHARED )
else( SpecUtils_SHARED_LIB )
  set( SpecUtils_LIB_TYPE STATIC )
endif( SpecUtils_SHARED_LIB )


add_library( SpecUtils ${SpecUtils_LIB_TYPE} ${sources} ${headers} ${OTHER_SUPPORT_FILES} )
set_target_properties( SpecUtils PROPERTIES PREFIX "lib" OUTPUT_NAME "SpecUtils" )

set_property( TARGET SpecUtils PROPERTY POSITION_INDEPENDENT_CODE ON )

set( SpecUtils_USE_FAST_FLOAT OFF )   # Uses https://github.com/fastfloat/fast_float .  If fast_float.h isnt found, will be fetched
set( SpecUtils_USE_FROM_CHARS OFF )   # Supported by MSVC >= 2019, and gcc >= 12.  Only supported by Apple if targeting macOS 10.15 or newer. In MSVC, about 50% slower than boost::spirit
set( SpecUtils_USE_BOOST_SPIRIT OFF ) # Uses boost::spirit, and fasted method (maybe a hair faster than fastfloat)
set( SpecUtils_USE_STRTOD OFF )       # Slowest method, but works

if(SpecUtils_FLT_PARSE_METHOD STREQUAL "FastFloat")
  set( SpecUtils_USE_FAST_FLOAT ON )
elseif(SpecUtils_FLT_PARSE_METHOD STREQUAL "FromChars")
  set( SpecUtils_USE_FROM_CHARS ON )
elseif(SpecUtils_FLT_PARSE_METHOD STREQUAL "boost")
  set( SpecUtils_USE_BOOST_SPIRIT ON )
elseif(SpecUtils_FLT_PARSE_METHOD STREQUAL "strtod")
  set( SpecUtils_USE_STRTOD ON )
else()
    message(FATAL_ERROR "Invalid value for SpecUtils_FLT_PARSE_METHOD: ${SpecUtils_FLT_PARSE_METHOD}")
endif()

if( SpecUtils_USE_FAST_FLOAT )
  find_file(FAST_FLOAT_FILE_PATH fast_float.h HINTS ${CMAKE_PREFIX_PATH} ${CMAKE_PREFIX_PATH}/include )
 
  if( FAST_FLOAT_FILE_PATH )
    # `find_file` returns the full path to fast_float.h; the include directory is its parent.
    #  (Previously this referenced the undefined variable FAST_FLOAT_PATH, so the include
    #   directory was never actually added and the FastFloat build path was silently broken.)
    get_filename_component( FAST_FLOAT_INCLUDE_DIR "${FAST_FLOAT_FILE_PATH}" DIRECTORY )

    message( STATUS "fast_float.h found at: ${FAST_FLOAT_FILE_PATH}" )
    message( STATUS "Adding fast_float include directory: ${FAST_FLOAT_INCLUDE_DIR}" )

    target_include_directories( SpecUtils PUBLIC "${FAST_FLOAT_INCLUDE_DIR}" )
  endif( FAST_FLOAT_FILE_PATH )
  
  if( NOT FAST_FLOAT_FILE_PATH )
    if( NOT SpecUtils_FETCH_FAST_FLOAT )
      message( "File fast_float.h not found - set SpecUtils_FETCH_FAST_FLOAT to ON to fetch")
      option( SpecUtils_FETCH_FAST_FLOAT "Fetch fast_float, if cant be found" OFF )
    endif( NOT SpecUtils_FETCH_FAST_FLOAT )
    
    if( SpecUtils_FETCH_FAST_FLOAT )
      # If you need to use a proxy, either configure it in your environment, or
      #  specify a cmake argument like `-Dhttps_proxy=https://proxy.example.com:8080`
      
      include(FetchContent)
      
      FetchContent_Declare(
        fast_float
        URL https://github.com/fastfloat/fast_float/releases/download/v6.1.4/fast_float.h
        URL_HASH SHA256=9567742ed302c6a5ff0000beaba3d84f45b31b5f296c3bf3f26a442c6f01f129
        DOWNLOAD_NO_EXTRACT TRUE
      )

      FetchContent_GetProperties( fast_float )
      FetchContent_MakeAvailable( fast_float )
      
      target_include_directories( SpecUtils PUBLIC ${fast_float_SOURCE_DIR} )
    endif( SpecUtils_FETCH_FAST_FLOAT )
  endif( NOT FAST_FLOAT_FILE_PATH )
endif( SpecUtils_USE_FAST_FLOAT )

# We only need boost libraries if we are using boost to parse floats, if we are performing developer checks
if( SpecUtils_USE_BOOST_SPIRIT OR PERFORM_DEVELOPER_CHECKS )
  
  if( DEFINED boost_SOURCE_DIR )
    # We used CMake Fetch to get boost (e.g., in InterSpec)
    target_link_libraries( SpecUtils PUBLIC Boost::system Boost::spirit Boost::fusion Boost::algorithm Boost::functional Boost::crc )
  
  else( DEFINED boost_SOURCE_DIR )
    # Only Boost headers are needed.  Boost.System has been header-only since 1.69, and Boost 1.89
    #  removed its stub library, so requesting the `system` component would fail there.
    find_package( Boost REQUIRED ${boost_libs_required} )
    if( NOT Boost_FOUND )
      message(FATAL_ERROR "Couldnt Find Boost")
    endif( NOT Boost_FOUND )
    
    target_link_libraries( SpecUtils PUBLIC Boost::headers )
  endif( DEFINED boost_SOURCE_DIR )
endif( SpecUtils_USE_BOOST_SPIRIT OR PERFORM_DEVELOPER_CHECKS )

# Declare the minimum C++ standard SpecUtils requires.  PUBLIC means the
# requirement propagates to anything that links against SpecUtils, and lets a
# parent project compile with a newer standard (e.g. C++20) without us
# overriding it.  The library itself only needs C++11; the from_chars option
# bumps the floor to C++17 because std::from_chars for floats requires it.
if( SpecUtils_USE_FROM_CHARS )
  if( NOT (MSVC AND (MSVC_VERSION GREATER_EQUAL 1920)) )
    # MSVC >=2019 supports floating point from_chars, while for macOS you need to target macOS 10.15 or later
    message("Please double check your compiler does actually support std::from_chars for parsing floats")
  endif()

  target_compile_features( SpecUtils PUBLIC cxx_std_17 )
else( SpecUtils_USE_FROM_CHARS )
  target_compile_features( SpecUtils PUBLIC cxx_std_11 )
endif( SpecUtils_USE_FROM_CHARS )

set_target_properties( SpecUtils PROPERTIES CXX_EXTENSIONS OFF )


if( SpecUtils_USE_WT_THREADPOOL )
  if( DEFINED wt_SOURCE_DIR )
    target_include_directories( SpecUtils PUBLIC "${wt_SOURCE_DIR}/src" "${wt_BINARY_DIR}" )
    
    # We'll need to pick up all the includes Wt/WApplication will require
    target_link_libraries( SpecUtils PUBLIC Boost::any Boost::asio Boost::signals2 )
  else( DEFINED wt_SOURCE_DIR )
    if( TARGET Wt::Wt )
      # Wt 4, found with `find_package( wt CONFIG )`
      target_link_libraries( SpecUtils PUBLIC Wt::Wt )
    elseif( NOT Wt_INCLUDE_DIR OR NOT Wt_FOUND )
      message( FATAL "Wt not found; either find before adding SpecUtils, or set SpecUtils_USE_WT_THREADPOOL OFF" )
    else()
      target_include_directories( SpecUtils PUBLIC ${Wt_INCLUDE_DIR} )
    endif()
  endif( DEFINED wt_SOURCE_DIR )
elseif( NOT SpecUtils_USING_NO_THREADING )
  find_package(Threads REQUIRED)
  target_link_libraries( SpecUtils PUBLIC Threads::Threads )
endif( SpecUtils_USE_WT_THREADPOOL )


if( SpecUtils_ENABLE_URI_SPECTRA )
  target_link_libraries( SpecUtils PUBLIC ZLIB::ZLIB )
endif( SpecUtils_ENABLE_URI_SPECTRA )



if( MINGW )
  target_link_libraries( SpecUtils PUBLIC -static-libgcc -static libshlwapi.a libpthread.a libstdc++.a libwinpthread.a libmsvcrt.a )
elseif( WIN32 )
  #Pathcch.lib is for PathCchCanonicalizeEx, and is available only on Windows 8 and newer, Desktop and UWP
  #Shlwapi.lib is desktop Windows only, XP and newer
  #target_link_libraries( SpecUtils PUBLIC "Pathcch.lib" "Shlwapi.lib" )
  target_link_libraries( SpecUtils PUBLIC "Shlwapi.lib" )
endif( MINGW )

if( ANDROID )
  target_link_libraries( SpecUtils PUBLIC log )
endif( ANDROID )

target_include_directories( SpecUtils PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}"
                            PRIVATE "${THIRD_PARTY_DIR}" )

# A separate library, so programs and language bindings that dont need it, arent affected by it.
if( SpecUtils_BUILD_CONVERT )
  add_library( SpecUtilsConvert STATIC
               SpecUtils/SpecFileConvert.h
               SpecUtils/SpecFileConvertCli.h
               src/SpecFileConvert.cpp
               src/SpecFileConvertCli.cpp )
  set_target_properties( SpecUtilsConvert PROPERTIES PREFIX "lib" CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON )
  target_compile_features( SpecUtilsConvert PUBLIC cxx_std_17 )
  target_link_libraries( SpecUtilsConvert PUBLIC SpecUtils )
endif( SpecUtils_BUILD_CONVERT )

if( SpecUtils_BUILD_REGRESSION_TEST )
  if( NOT SpecUtils_ENABLE_EQUALITY_CHECKS )
    message(FATAL_ERROR "You must enable SpecUtils_ENABLE_EQUALITY_CHECKS to build regression test.")
  endif( NOT SpecUtils_ENABLE_EQUALITY_CHECKS )
  
  add_subdirectory( regression_test )
endif( SpecUtils_BUILD_REGRESSION_TEST )


if( SpecUtils_BUILD_UNIT_TESTS )
  enable_testing()  # Enable here to allow running `ctest` from top-most build dir

  add_subdirectory( unit_tests )
endif( SpecUtils_BUILD_UNIT_TESTS )


if( SpecUtils_BUILD_FUZZING_TESTS )
  add_subdirectory( fuzz_test )
endif( SpecUtils_BUILD_FUZZING_TESTS )

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/SpecUtils/SpecUtils_config.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/SpecUtils_config.h"
)


