// JNI glue between gov.sandia.specutils.internal.Native and the C binding
// layer in bindings/c/SpecUtils_c.h. Each function here is a thin
// Java<->C type translator — no business logic, so the attack surface for
// version-specific JVM quirks is as small as possible.
//
// Every entry point follows these rules:
//  - No C++ exception may unwind out of a JNI function (the JVM would abort), so each body runs
//    inside `guard(...)`, which turns a C++ exception into a pending Java exception.
//  - Once a Java exception is pending, no further JNI calls (other than releasing resources) are made.
//  - The C API uses standard UTF-8 strings; JNI's "UTF" functions use Java's *modified* UTF-8, so we
//    convert to and from UTF-16 ourselves.
//  - Enum values cross the boundary as the C enum's value (see `enumNativeValue`), never as Java ordinals.

#include <new>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <utility>
#include <algorithm>
#include <exception>

#include <jni.h>

// SpecUtils_config.h must come before SpecUtils_c.h: which enumerators exist may depend on its macros.
#include "SpecUtils_config.h"
#include "SpecUtils_c.h"

// Generated header (produced at build time by `javac -h`):
#include "gov_sandia_specutils_internal_Native.h"

// =============================================================================
//  Helpers
// =============================================================================

namespace
{
static_assert( sizeof(jfloat) == sizeof(float), "jfloat must be a float" );

// Cast the Java long-sized handle back to the appropriate C type.
template<typename T>
T *handle_as( const jlong h )
{
  return reinterpret_cast<T *>( static_cast<intptr_t>( h ) );
}


jlong to_handle( const void *p )
{
  return static_cast<jlong>( reinterpret_cast<intptr_t>( p ) );
}


// Clamps an unsigned count to the range of a Java int.
template<typename T>
jint to_jint( const T value )
{
  return (value > static_cast<T>( INT32_MAX )) ? INT32_MAX : static_cast<jint>( value );
}


// Appends the UTF-8 encoding of the code point `cp` to `out`.
void append_utf8( std::string &out, const uint32_t cp )
{
  if( cp < 0x80 )
  {
    out += static_cast<char>( cp );
  }else if( cp < 0x800 )
  {
    out += static_cast<char>( 0xC0 | (cp >> 6) );
    out += static_cast<char>( 0x80 | (cp & 0x3F) );
  }else if( cp < 0x10000 )
  {
    out += static_cast<char>( 0xE0 | (cp >> 12) );
    out += static_cast<char>( 0x80 | ((cp >> 6) & 0x3F) );
    out += static_cast<char>( 0x80 | (cp & 0x3F) );
  }else
  {
    out += static_cast<char>( 0xF0 | (cp >> 18) );
    out += static_cast<char>( 0x80 | ((cp >> 12) & 0x3F) );
    out += static_cast<char>( 0x80 | ((cp >> 6) & 0x3F) );
    out += static_cast<char>( 0x80 | (cp & 0x3F) );
  }
}//append_utf8(...)


// Java UTF-16 to standard UTF-8; an unpaired surrogate becomes U+FFFD.
std::string utf16_to_utf8( const jchar *s, const size_t n )
{
  std::string out;
  out.reserve( n + n / 2 );

  for( size_t i = 0; i < n; ++i )
  {
    uint32_t cp = s[i];
    if( (cp >= 0xD800) && (cp <= 0xDBFF) && ((i + 1) < n)
        && (s[i + 1] >= 0xDC00) && (s[i + 1] <= 0xDFFF) )
    {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      ++i;
    }else if( (cp >= 0xD800) && (cp <= 0xDFFF) )
    {
      cp = 0xFFFD;
    }

    append_utf8( out, cp );
  }//for( size_t i = 0; i < n; ++i )

  return out;
}//utf16_to_utf8(...)


// UTF-8 to UTF-16.  Strings from spectrum files are frequently not valid UTF-8 (e.g., Latin-1 or
//  CP-1252 bytes like 0xB0 for a degree sign), so any byte that does not start a valid UTF-8
//  sequence is taken as a Latin-1 character, rather than dropped or replaced.
std::vector<jchar> utf8_to_utf16( const char *str )
{
  const unsigned char * const s = reinterpret_cast<const unsigned char *>( str );
  const size_t n = strlen( str );

  std::vector<jchar> out;
  out.reserve( n );

  size_t i = 0;
  while( i < n )
  {
    const unsigned char c = s[i];
    uint32_t cp = c;
    size_t len = 1;

    if( c >= 0x80 )
    {
      size_t nextra = 0;
      uint32_t min_cp = 0;
      if( (c & 0xE0) == 0xC0 )
      {
        nextra = 1;
        cp = c & 0x1F;
        min_cp = 0x80;
      }else if( (c & 0xF0) == 0xE0 )
      {
        nextra = 2;
        cp = c & 0x0F;
        min_cp = 0x800;
      }else if( (c & 0xF8) == 0xF0 )
      {
        nextra = 3;
        cp = c & 0x07;
        min_cp = 0x10000;
      }

      bool valid = (nextra > 0);
      for( size_t j = 1; valid && (j <= nextra); ++j )
      {
        if( ((i + j) >= n) || ((s[i + j] & 0xC0) != 0x80) )
          valid = false;
        else
          cp = (cp << 6) | (s[i + j] & 0x3F);
      }

      // Reject overlong encodings, surrogates, and values past U+10FFFF
      valid = valid && (cp >= min_cp) && (cp <= 0x10FFFF) && ((cp < 0xD800) || (cp > 0xDFFF));

      if( valid )
      {
        len = 1 + nextra;
      }else
      {
        cp = c;
        len = 1;
      }
    }//if( c >= 0x80 )

    if( cp >= 0x10000 )
    {
      cp -= 0x10000;
      out.push_back( static_cast<jchar>( 0xD800 + (cp >> 10) ) );
      out.push_back( static_cast<jchar>( 0xDC00 + (cp & 0x3FF) ) );
    }else
    {
      out.push_back( static_cast<jchar>( cp ) );
    }

    i += len;
  }//while( i < n )

  return out;
}//utf8_to_utf16(...)


// Converts a C string (UTF-8, possibly with Latin-1 bytes) to a jstring; NULL input returns NULL.
jstring to_jstring( JNIEnv *env, const char *s )
{
  if( !s )
    return nullptr;

  // Pure ASCII is also valid modified UTF-8, so can be handed to the JVM directly.
  bool ascii = true;
  for( const char *p = s; ascii && *p; ++p )
    ascii = (static_cast<unsigned char>( *p ) < 0x80);
  if( ascii )
    return env->NewStringUTF( s );

  const std::vector<jchar> utf16 = utf8_to_utf16( s );
  return env->NewString( utf16.data(), static_cast<jsize>( std::min( utf16.size(), size_t( INT32_MAX ) ) ) );
}//to_jstring(...)


// Throws a Java exception of the class `cls_name`, unless an exception is already pending.
//  The message may hold arbitrary (e.g., file derived) bytes, so is converted with `to_jstring`.
void throw_java( JNIEnv *env, const char *cls_name, const char *msg ) noexcept
{
  if( env->ExceptionCheck() )
    return;

  const jclass cls = env->FindClass( cls_name );
  if( !cls )
    return;  // FindClass has already raised NoClassDefFoundError

  try
  {
    const jmethodID ctor = env->GetMethodID( cls, "<init>", "(Ljava/lang/String;)V" );
    const jstring jmsg = ctor ? to_jstring( env, msg ) : nullptr;
    const jobject ex = jmsg ? env->NewObject( cls, ctor, jmsg ) : nullptr;
    if( ex )
    {
      env->Throw( static_cast<jthrowable>( ex ) );
      env->DeleteLocalRef( ex );
    }
    if( jmsg )
      env->DeleteLocalRef( jmsg );
  }catch( ... )
  {
    // Out of memory converting the message; fall through to a plain ASCII message.
  }

  if( !env->ExceptionCheck() )
    env->ThrowNew( cls, "SpecUtils native error" );
  env->DeleteLocalRef( cls );
}//throw_java(...)


void throw_specutils( JNIEnv *env, const char *msg ) noexcept
{
  throw_java( env, "gov/sandia/specutils/SpecUtilsException", msg );
}


void throw_illegal_argument( JNIEnv *env, const char *msg ) noexcept
{
  throw_java( env, "java/lang/IllegalArgumentException", msg );
}


// Returns true if `h` is 0 (and raises IllegalStateException, as a 0 handle means the wrapper was
//  closed).
bool check_handle( JNIEnv *env, const jlong h, const char *what ) noexcept
{
  if( h != 0 )
    return false;

  char msg[256];
  snprintf( msg, sizeof(msg), "%s: object has been closed (null handle)", what );
  throw_java( env, "java/lang/IllegalStateException", msg );
  return true;
}//check_handle(...)


// Converts the in-flight C++ exception to a pending Java exception; call only from a catch block.
void translate_exception( JNIEnv *env, const char *what ) noexcept
{
  try
  {
    throw;
  }catch( const std::bad_alloc & )
  {
    throw_java( env, "java/lang/OutOfMemoryError", what );
  }catch( const std::exception &e )
  {
    char msg[1024];
    snprintf( msg, sizeof(msg), "%s: %s", what, e.what() );
    throw_specutils( env, msg );
  }catch( ... )
  {
    char msg[256];
    snprintf( msg, sizeof(msg), "%s: unknown C++ exception", what );
    throw_specutils( env, msg );
  }
}//translate_exception(...)


// Runs `fn`, turning any C++ exception it throws into a pending Java exception (and returning
//  `fallback`); no C++ exception may unwind through a JNI frame.
template<typename R, typename F>
R guard( JNIEnv *env, const char *what, const R fallback, F &&fn ) noexcept
{
  try
  {
    return fn();
  }catch( ... )
  {
    translate_exception( env, what );
  }
  return fallback;
}//guard(...)


template<typename F>
void guard_void( JNIEnv *env, const char *what, F &&fn ) noexcept
{
  try
  {
    fn();
  }catch( ... )
  {
    translate_exception( env, what );
  }
}//guard_void(...)


// A jstring as standard UTF-8 (see `utf16_to_utf8`).  A null jstring gives `c_str() == nullptr`.
class JStringUtf8
{
public:
  JStringUtf8( JNIEnv *env, const jstring js )
    : m_is_null( !js ),
      m_has_nul( false )
  {
    if( !js )
      return;

    const jsize len = env->GetStringLength( js );
    std::vector<jchar> buf( static_cast<size_t>( std::max( len, jsize( 0 ) ) ) );
    if( len > 0 )
      env->GetStringRegion( js, 0, len, buf.data() );
    if( env->ExceptionCheck() )
    {
      m_is_null = true;
      return;
    }

    m_has_nul = (std::find( begin( buf ), end( buf ), jchar( 0 ) ) != end( buf ));
    m_utf8 = utf16_to_utf8( buf.data(), buf.size() );
  }//JStringUtf8 constructor

  // nullptr if the jstring was null.
  const char *c_str() const { return m_is_null ? nullptr : m_utf8.c_str(); }

  // Empty string if the jstring was null.
  const char *c_str_or_empty() const { return m_utf8.c_str(); }

  const std::string &str() const { return m_utf8; }

  bool is_null() const { return m_is_null; }

  // An embedded U+0000 would silently truncate the string on the C side.
  bool has_nul() const { return m_has_nul; }

  JStringUtf8( const JStringUtf8 & ) = delete;
  JStringUtf8 &operator=( const JStringUtf8 & ) = delete;

private:
  bool m_is_null;
  bool m_has_nul;
  std::string m_utf8;
};//class JStringUtf8


// A Java String[] as an array of UTF-8 C strings; null elements become "".  `data()` is never
//  NULL (even for a null or empty array), as some C functions treat a NULL array as "do nothing".
class JStringArrayUtf8
{
public:
  JStringArrayUtf8( JNIEnv *env, const jobjectArray arr )
    : m_ok( true )
  {
    const jsize n = arr ? env->GetArrayLength( arr ) : jsize( 0 );
    m_strings.reserve( static_cast<size_t>( std::max( n, jsize( 0 ) ) ) );
    for( jsize i = 0; m_ok && (i < n); ++i )
    {
      const jstring js = static_cast<jstring>( env->GetObjectArrayElement( arr, i ) );
      if( env->ExceptionCheck() )
      {
        m_ok = false;
        break;
      }

      {
        const JStringUtf8 s( env, js );
        m_strings.push_back( s.str() );
      }

      if( js )
        env->DeleteLocalRef( js );
      m_ok = !env->ExceptionCheck();
    }//for( loop over array elements )

    m_ptrs.reserve( m_strings.size() + 1 );
    for( const std::string &s : m_strings )
      m_ptrs.push_back( s.c_str() );
    m_ptrs.push_back( nullptr );
  }//JStringArrayUtf8 constructor

  const char **data() { return m_ptrs.data(); }
  uint32_t size() const { return static_cast<uint32_t>( m_strings.size() ); }

  // False if a Java exception was raised while reading the array.
  bool ok() const { return m_ok; }

  JStringArrayUtf8( const JStringArrayUtf8 & ) = delete;
  JStringArrayUtf8 &operator=( const JStringArrayUtf8 & ) = delete;

private:
  bool m_ok;
  std::vector<std::string> m_strings;
  std::vector<const char *> m_ptrs;
};//class JStringArrayUtf8


// Copies a Java float[] (null gives an empty vector); returns false if a Java exception is pending.
bool copy_jfloats( JNIEnv *env, const jfloatArray arr, std::vector<float> &out )
{
  const jsize n = arr ? env->GetArrayLength( arr ) : jsize( 0 );
  out.resize( static_cast<size_t>( std::max( n, jsize( 0 ) ) ) );
  if( n > 0 )
    env->GetFloatArrayRegion( arr, 0, n, out.data() );
  return !env->ExceptionCheck();
}


// Builds a Java float[] from a C float* + length. count==0 or data==null returns an empty float[].
jfloatArray make_jfloat_array( JNIEnv *env, const float *data, const uint32_t count )
{
  const jsize n = (data ? to_jint( count ) : jsize( 0 ));
  const jfloatArray arr = env->NewFloatArray( n );
  if( arr && (n > 0) )
    env->SetFloatArrayRegion( arr, 0, n, data );
  return arr;
}


// Returns the index of measurement `meas` in `file`, or -1 if the file does not hold it.  Compares
//  addresses only, so `meas` is never dereferenced (it may have been freed).
int64_t index_of_measurement( const SpecUtils_SpecFile *file, const SpecUtils_Measurement *meas )
{
  if( !file || !meas )
    return -1;

  const uint32_t n = SpecUtils_SpecFile_number_measurements( file );
  for( uint32_t i = n; i > 0; --i )  // Most recently added measurements are usually at the back
  {
    if( SpecUtils_SpecFile_get_measurement_by_index( file, i - 1 ) == meas )
      return static_cast<int64_t>( i - 1 );
  }

  return -1;
}//index_of_measurement(...)


// Returns a new counted reference to `meas` if `file` holds it, else nullptr.  Compares addresses
//  only: after being added to a file, a measurement may already have been freed (e.g., the cleanup
//  step merges a neutron-only measurement into a gamma measurement, and drops it).
const SpecUtils_CountedRef_Measurement *file_measurement_ref( const SpecUtils_SpecFile *file,
                                                              const SpecUtils_Measurement *meas )
{
  const int64_t index = index_of_measurement( file, meas );
  if( index < 0 )
    return nullptr;

  return SpecUtils_SpecFile_get_measurement_ref_by_index( file, static_cast<uint32_t>( index ) );
}//file_measurement_ref(...)


// Name -> C enum value tables, so Java enum constants map to the C enumerators by name, whatever
//  options the library was built with.  The compiler checks every listed name exists.
struct EnumEntry
{
  const char *name;
  int value;
};

#define ENUM_ENTRY( prefix, name ) { #name, static_cast<int>( prefix##name ) }

const EnumEntry sm_parser_types[] = {
  ENUM_ENTRY( SpecUtils_Parser_, N42_2006 ), ENUM_ENTRY( SpecUtils_Parser_, N42_2012 ),
  ENUM_ENTRY( SpecUtils_Parser_, Spc ), ENUM_ENTRY( SpecUtils_Parser_, Exploranium ),
  ENUM_ENTRY( SpecUtils_Parser_, Pcf ), ENUM_ENTRY( SpecUtils_Parser_, Chn ),
  ENUM_ENTRY( SpecUtils_Parser_, SpeIaea ), ENUM_ENTRY( SpecUtils_Parser_, TxtOrCsv ),
  ENUM_ENTRY( SpecUtils_Parser_, Cnf ), ENUM_ENTRY( SpecUtils_Parser_, TracsMps ),
  ENUM_ENTRY( SpecUtils_Parser_, Aram ), ENUM_ENTRY( SpecUtils_Parser_, SPMDailyFile ),
  ENUM_ENTRY( SpecUtils_Parser_, AmptekMca ), ENUM_ENTRY( SpecUtils_Parser_, MicroRaider ),
  ENUM_ENTRY( SpecUtils_Parser_, RadiaCode ), ENUM_ENTRY( SpecUtils_Parser_, SpectraLine ),
  ENUM_ENTRY( SpecUtils_Parser_, OrtecListMode ), ENUM_ENTRY( SpecUtils_Parser_, Tka ),
  ENUM_ENTRY( SpecUtils_Parser_, MultiAct ), ENUM_ENTRY( SpecUtils_Parser_, Phd ),
  ENUM_ENTRY( SpecUtils_Parser_, Lzs ), ENUM_ENTRY( SpecUtils_Parser_, ScanDataXml ),
  ENUM_ENTRY( SpecUtils_Parser_, Json ), ENUM_ENTRY( SpecUtils_Parser_, CaenHexagonGXml ),
  ENUM_ENTRY( SpecUtils_Parser_, AspectSpc ), ENUM_ENTRY( SpecUtils_Parser_, Asc ),
#if( SpecUtils_ENABLE_URI_SPECTRA )
  ENUM_ENTRY( SpecUtils_Parser_, Uri ),
#endif
  ENUM_ENTRY( SpecUtils_Parser_, Mpa ), ENUM_ENTRY( SpecUtils_Parser_, Root ),
  ENUM_ENTRY( SpecUtils_Parser_, Auto )
};

const EnumEntry sm_save_types[] = {
  ENUM_ENTRY( SpecUtils_SaveAs, Txt ), ENUM_ENTRY( SpecUtils_SaveAs, Csv ),
  ENUM_ENTRY( SpecUtils_SaveAs, Pcf ), ENUM_ENTRY( SpecUtils_SaveAs, N42_2006 ),
  ENUM_ENTRY( SpecUtils_SaveAs, N42_2012 ), ENUM_ENTRY( SpecUtils_SaveAs, Chn ),
  ENUM_ENTRY( SpecUtils_SaveAs, SpcBinaryInt ), ENUM_ENTRY( SpecUtils_SaveAs, SpcBinaryFloat ),
  ENUM_ENTRY( SpecUtils_SaveAs, SpcAscii ), ENUM_ENTRY( SpecUtils_SaveAs, ExploraniumGr130v0 ),
  ENUM_ENTRY( SpecUtils_SaveAs, ExploraniumGr135v2 ), ENUM_ENTRY( SpecUtils_SaveAs, SpeIaea ),
  ENUM_ENTRY( SpecUtils_SaveAs, Cnf ), ENUM_ENTRY( SpecUtils_SaveAs, Tka ),
  ENUM_ENTRY( SpecUtils_SaveAs, Asc ),
#if( SpecUtils_ENABLE_D3_CHART )
  ENUM_ENTRY( SpecUtils_SaveAs, HtmlD3 ),
#endif
#if( SpecUtils_INJA_TEMPLATES )
  ENUM_ENTRY( SpecUtils_SaveAs, Template ),
#endif
#if( SpecUtils_ENABLE_URI_SPECTRA )
  ENUM_ENTRY( SpecUtils_SaveAs, Uri ),
#endif
  ENUM_ENTRY( SpecUtils_SaveAs, NumTypes )
};

const EnumEntry sm_detector_types[] = {
  ENUM_ENTRY( SpecUtils_Det_, Exploranium ), ENUM_ENTRY( SpecUtils_Det_, IdentiFinder ),
  ENUM_ENTRY( SpecUtils_Det_, IdentiFinderNG ), ENUM_ENTRY( SpecUtils_Det_, IdentiFinderLaBr3 ),
  ENUM_ENTRY( SpecUtils_Det_, IdentiFinderTungsten ), ENUM_ENTRY( SpecUtils_Det_, IdentiFinderR425NaI ),
  ENUM_ENTRY( SpecUtils_Det_, IdentiFinderR425LaBr ), ENUM_ENTRY( SpecUtils_Det_, IdentiFinderR500NaI ),
  ENUM_ENTRY( SpecUtils_Det_, IdentiFinderR500LaBr ), ENUM_ENTRY( SpecUtils_Det_, IdentiFinderUnknown ),
  ENUM_ENTRY( SpecUtils_Det_, DetectiveUnknown ), ENUM_ENTRY( SpecUtils_Det_, DetectiveEx ),
  ENUM_ENTRY( SpecUtils_Det_, DetectiveEx100 ), ENUM_ENTRY( SpecUtils_Det_, DetectiveEx200 ),
  ENUM_ENTRY( SpecUtils_Det_, DetectiveX ), ENUM_ENTRY( SpecUtils_Det_, SAIC8 ),
  ENUM_ENTRY( SpecUtils_Det_, Falcon5000 ), ENUM_ENTRY( SpecUtils_Det_, MicroDetective ),
  ENUM_ENTRY( SpecUtils_Det_, MicroRaider ), ENUM_ENTRY( SpecUtils_Det_, RadiaCodeCsI10 ),
  ENUM_ENTRY( SpecUtils_Det_, RadiaCodeCsI14 ), ENUM_ENTRY( SpecUtils_Det_, RadiaCodeGAGG10 ),
  ENUM_ENTRY( SpecUtils_Det_, Raysid ), ENUM_ENTRY( SpecUtils_Det_, Interceptor ),
  ENUM_ENTRY( SpecUtils_Det_, RadHunterNaI ), ENUM_ENTRY( SpecUtils_Det_, RadHunterLaBr3 ),
  ENUM_ENTRY( SpecUtils_Det_, Rsi701 ), ENUM_ENTRY( SpecUtils_Det_, Rsi705 ),
  ENUM_ENTRY( SpecUtils_Det_, AvidRsi ), ENUM_ENTRY( SpecUtils_Det_, OrtecRadEagleNai ),
  ENUM_ENTRY( SpecUtils_Det_, OrtecRadEagleCeBr2Inch ), ENUM_ENTRY( SpecUtils_Det_, OrtecRadEagleCeBr3Inch ),
  ENUM_ENTRY( SpecUtils_Det_, OrtecRadEagleLaBr ), ENUM_ENTRY( SpecUtils_Det_, Sam940LaBr3 ),
  ENUM_ENTRY( SpecUtils_Det_, Sam940 ), ENUM_ENTRY( SpecUtils_Det_, Sam945 ),
  ENUM_ENTRY( SpecUtils_Det_, Srpm210 ), ENUM_ENTRY( SpecUtils_Det_, RIIDEyeNaI ),
  ENUM_ENTRY( SpecUtils_Det_, RIIDEyeLaBr ), ENUM_ENTRY( SpecUtils_Det_, RadSeekerNaI ),
  ENUM_ENTRY( SpecUtils_Det_, RadSeekerLaBr ), ENUM_ENTRY( SpecUtils_Det_, VerifinderNaI ),
  ENUM_ENTRY( SpecUtils_Det_, VerifinderLaBr ), ENUM_ENTRY( SpecUtils_Det_, H3D400 ),
  ENUM_ENTRY( SpecUtils_Det_, KromekD3S ), ENUM_ENTRY( SpecUtils_Det_, KromekD5 ),
  ENUM_ENTRY( SpecUtils_Det_, KromekGR1 ), ENUM_ENTRY( SpecUtils_Det_, Fulcrum ),
  ENUM_ENTRY( SpecUtils_Det_, Fulcrum40h ), ENUM_ENTRY( SpecUtils_Det_, Sam950 ),
  ENUM_ENTRY( SpecUtils_Det_, Unknown )
};
static_assert( (sizeof(sm_detector_types) / sizeof(sm_detector_types[0])) == (SpecUtils_Det_Unknown + 1),
               "Java DetectorType is missing a SpecUtils_DetectorType value" );

const EnumEntry sm_source_types[] = {
  ENUM_ENTRY( SpecUtils_SourceType_, IntrinsicActivity ), ENUM_ENTRY( SpecUtils_SourceType_, Calibration ),
  ENUM_ENTRY( SpecUtils_SourceType_, Background ), ENUM_ENTRY( SpecUtils_SourceType_, Foreground ),
  ENUM_ENTRY( SpecUtils_SourceType_, Unknown )
};
static_assert( (sizeof(sm_source_types) / sizeof(sm_source_types[0])) == (SpecUtils_SourceType_Unknown + 1),
               "Java SourceType is missing a SpecUtils_SourceType value" );

const EnumEntry sm_occupancy_statuses[] = {
  ENUM_ENTRY( SpecUtils_OccupancyStatus_, NotOccupied ), ENUM_ENTRY( SpecUtils_OccupancyStatus_, Occupied ),
  ENUM_ENTRY( SpecUtils_OccupancyStatus_, Unknown )
};
static_assert( (sizeof(sm_occupancy_statuses) / sizeof(sm_occupancy_statuses[0]))
                 == (SpecUtils_OccupancyStatus_Unknown + 1),
               "Java OccupancyStatus is missing a SpecUtils_OccupancyStatus value" );

const EnumEntry sm_quality_statuses[] = {
  ENUM_ENTRY( SpecUtils_QualityStatus_, Good ), ENUM_ENTRY( SpecUtils_QualityStatus_, Suspect ),
  ENUM_ENTRY( SpecUtils_QualityStatus_, Bad ), ENUM_ENTRY( SpecUtils_QualityStatus_, Missing )
};
static_assert( (sizeof(sm_quality_statuses) / sizeof(sm_quality_statuses[0]))
                 == (SpecUtils_QualityStatus_Missing + 1),
               "Java QualityStatus is missing a SpecUtils_QualityStatus value" );

const EnumEntry sm_energy_cal_types[] = {
  ENUM_ENTRY( SpecUtils_EnergyCal_, Polynomial ), ENUM_ENTRY( SpecUtils_EnergyCal_, FullRangeFraction ),
  ENUM_ENTRY( SpecUtils_EnergyCal_, LowerChannelEdge ),
  ENUM_ENTRY( SpecUtils_EnergyCal_, UnspecifiedUsingDefaultPolynomial ),
  ENUM_ENTRY( SpecUtils_EnergyCal_, InvalidEquationType )
};
static_assert( (sizeof(sm_energy_cal_types) / sizeof(sm_energy_cal_types[0]))
                 == (SpecUtils_EnergyCal_InvalidEquationType + 1),
               "Java EnergyCalType is missing a SpecUtils_EnergyCalType value" );

#undef ENUM_ENTRY


// Returns the C value of `enum_type`.`name` (Java simple class name and constant name), or -1 if
//  there is no such enumerator in this build of the library.
int enum_native_value( const std::string &enum_type, const std::string &name )
{
  const EnumEntry *begin_entry = nullptr, *end_entry = nullptr;

#define ENUM_TABLE( java_name, table )                    \
  if( enum_type == java_name )                            \
  {                                                       \
    begin_entry = table;                                  \
    end_entry = table + (sizeof(table) / sizeof(table[0])); \
  }

  ENUM_TABLE( "ParserType", sm_parser_types )
  ENUM_TABLE( "SaveSpectrumAsType", sm_save_types )
  ENUM_TABLE( "DetectorType", sm_detector_types )
  ENUM_TABLE( "SourceType", sm_source_types )
  ENUM_TABLE( "OccupancyStatus", sm_occupancy_statuses )
  ENUM_TABLE( "QualityStatus", sm_quality_statuses )
  ENUM_TABLE( "EnergyCalType", sm_energy_cal_types )
#undef ENUM_TABLE

  for( const EnumEntry *entry = begin_entry; entry != end_entry; ++entry )
  {
    if( name == entry->name )
      return entry->value;
  }

  return -1;
}//enum_native_value(...)


// Raises SpecUtilsException if `cal` has no calibration set; SpecUtils throws for these queries
//  in that case.  Returns true if an exception was raised.
bool check_cal_set( JNIEnv *env, const SpecUtils_EnergyCal *cal, const char *what )
{
  if( SpecUtils_EnergyCal_type( cal ) != SpecUtils_EnergyCal_InvalidEquationType )
    return false;

  char msg[256];
  snprintf( msg, sizeof(msg), "%s: energy calibration is not set (InvalidEquationType)", what );
  throw_specutils( env, msg );
  return true;
}//check_cal_set(...)

}//namespace

// =============================================================================
//  Enums
// =============================================================================

extern "C" JNIEXPORT jint JNICALL
Java_gov_sandia_specutils_internal_Native_enumNativeValue
  ( JNIEnv *env, jclass, jstring jenum, jstring jname )
{
  return guard( env, "enumNativeValue", jint( -1 ), [&]() -> jint {
    const JStringUtf8 enum_type( env, jenum ), name( env, jname );
    if( enum_type.is_null() || name.is_null() )
      return -1;
    return enum_native_value( enum_type.str(), name.str() );
  } );
}

// =============================================================================
//  SpecFile lifecycle
// =============================================================================

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileCreate
  ( JNIEnv *env, jclass )
{
  return guard( env, "specFileCreate", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_SpecFile_create() );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileClone
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "specFileClone" ) )
    return 0;
  return guard( env, "specFileClone", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_SpecFile_clone( handle_as<SpecUtils_SpecFile>( h ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileDestroy
  ( JNIEnv *env, jclass, jlong h )
{
  if( h == 0 )
    return;
  guard_void( env, "specFileDestroy", [&]() {
    SpecUtils_SpecFile_destroy( handle_as<SpecUtils_SpecFile>( h ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetEqual
  ( JNIEnv *env, jclass, jlong lhs, jlong rhs )
{
  if( check_handle( env, lhs, "specFileSetEqual lhs" ) || check_handle( env, rhs, "specFileSetEqual rhs" ) )
    return;
  if( lhs == rhs )
    return;
  guard_void( env, "specFileSetEqual", [&]() {
    SpecUtils_SpecFile_set_equal( handle_as<SpecUtils_SpecFile>( lhs ), handle_as<SpecUtils_SpecFile>( rhs ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileReset
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "specFileReset" ) )
    return;
  guard_void( env, "specFileReset", [&]() {
    SpecUtils_SpecFile_reset( handle_as<SpecUtils_SpecFile>( h ) );
  } );
}

// =============================================================================
//  SpecFile parsing & writing
// =============================================================================

namespace
{
// Returns true (and raises IllegalArgumentException) if `path` can not be passed to the C API.
bool bad_path( JNIEnv *env, const JStringUtf8 &path )
{
  if( path.is_null() )
  {
    throw_illegal_argument( env, "filename is null" );
    return true;
  }
  if( path.has_nul() )
  {
    throw_illegal_argument( env, "filename contains a NUL character" );
    return true;
  }
  return false;
}//bad_path(...)
}//namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileLoadFile
  ( JNIEnv *env, jclass, jlong h, jstring jfilename )
{
  if( check_handle( env, h, "specFileLoadFile" ) )
    return JNI_FALSE;
  return guard( env, "specFileLoadFile", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 fn( env, jfilename );
    if( bad_path( env, fn ) )
      return JNI_FALSE;
    return SpecFile_load_file( handle_as<SpecUtils_SpecFile>( h ), fn.c_str() ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileLoadFileFromFormat
  ( JNIEnv *env, jclass, jlong h, jstring jfilename, jint parserType )
{
  if( check_handle( env, h, "specFileLoadFileFromFormat" ) )
    return JNI_FALSE;
  return guard( env, "specFileLoadFileFromFormat", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 fn( env, jfilename );
    if( bad_path( env, fn ) )
      return JNI_FALSE;
    return SpecFile_load_file_from_format( handle_as<SpecUtils_SpecFile>( h ), fn.c_str(),
                                           static_cast<SpecUtils_ParserType>( parserType ) )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileWriteToFile
  ( JNIEnv *env, jclass, jlong h, jstring jfilename, jint saveType )
{
  if( check_handle( env, h, "specFileWriteToFile" ) )
    return JNI_FALSE;
  return guard( env, "specFileWriteToFile", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 fn( env, jfilename );
    if( bad_path( env, fn ) )
      return JNI_FALSE;
    return SpecUtils_write_to_file( handle_as<SpecUtils_SpecFile>( h ), fn.c_str(),
                                    static_cast<SpecUtils_SaveSpectrumAsType>( saveType ) )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

// =============================================================================
//  SpecFile queries
// =============================================================================

#define SPECFILE_BOOL_GETTER( jname, cname )                                        \
extern "C" JNIEXPORT jboolean JNICALL                                               \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return JNI_FALSE;                                                               \
  return guard( env, #jname, jboolean( JNI_FALSE ), [&]() -> jboolean {             \
    return cname( handle_as<SpecUtils_SpecFile>( h ) ) ? JNI_TRUE : JNI_FALSE;      \
  } );                                                                              \
}

#define SPECFILE_INT_GETTER( jname, cname )                                         \
extern "C" JNIEXPORT jint JNICALL                                                   \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return 0;                                                                       \
  return guard( env, #jname, jint( 0 ), [&]() -> jint {                             \
    return to_jint( cname( handle_as<SpecUtils_SpecFile>( h ) ) );                  \
  } );                                                                              \
}

#define SPECFILE_FLT_GETTER( jname, cname )                                         \
extern "C" JNIEXPORT jfloat JNICALL                                                 \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return 0.0f;                                                                    \
  return guard( env, #jname, jfloat( 0.0f ), [&]() -> jfloat {                      \
    return cname( handle_as<SpecUtils_SpecFile>( h ) );                             \
  } );                                                                              \
}

#define SPECFILE_DBL_GETTER( jname, cname )                                         \
extern "C" JNIEXPORT jdouble JNICALL                                                \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return 0.0;                                                                     \
  return guard( env, #jname, jdouble( 0.0 ), [&]() -> jdouble {                     \
    return cname( handle_as<SpecUtils_SpecFile>( h ) );                             \
  } );                                                                              \
}

#define SPECFILE_STR_GETTER( jname, cname )                                         \
extern "C" JNIEXPORT jstring JNICALL                                                \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return nullptr;                                                                 \
  return guard( env, #jname, jstring( nullptr ), [&]() -> jstring {                 \
    return to_jstring( env, cname( handle_as<SpecUtils_SpecFile>( h ) ) );          \
  } );                                                                              \
}

SPECFILE_BOOL_GETTER( specFilePassthrough,             SpecUtils_SpecFile_passthrough )
SPECFILE_INT_GETTER ( specFileNumberMeasurements,      SpecUtils_SpecFile_number_measurements )
SPECFILE_INT_GETTER ( specFileNumberGammaChannels,     SpecUtils_SpecFile_number_gamma_channels )
SPECFILE_BOOL_GETTER( specFileModified,                SpecUtils_SpecFile_modified )
SPECFILE_INT_GETTER ( specFileMemorySize,              SpecUtils_SpecFile_memmorysize )
SPECFILE_INT_GETTER ( specFileNumberDetectors,         SpecUtils_SpecFile_number_detectors )
SPECFILE_INT_GETTER ( specFileNumberGammaDetectors,    SpecUtils_SpecFile_number_gamma_detectors )
SPECFILE_INT_GETTER ( specFileNumberNeutronDetectors,  SpecUtils_SpecFile_number_neutron_detectors )
SPECFILE_INT_GETTER ( specFileNumberSamples,           SpecUtils_SpecFile_number_samples )
SPECFILE_INT_GETTER ( specFileNumberRemarks,           SpecUtils_SpecFile_number_remarks )
SPECFILE_INT_GETTER ( specFileNumberParseWarnings,     SpecUtils_SpecFile_number_parse_warnings )
SPECFILE_FLT_GETTER ( specFileSumGammaLiveTime,        SpecUtils_SpecFile_sum_gamma_live_time )
SPECFILE_FLT_GETTER ( specFileSumGammaRealTime,        SpecUtils_SpecFile_sum_gamma_real_time )
SPECFILE_DBL_GETTER ( specFileGammaCountSum,           SpecUtils_SpecFile_gamma_count_sum )
SPECFILE_DBL_GETTER ( specFileNeutronCountsSum,        SpecUtils_SpecFile_neutron_counts_sum )
SPECFILE_STR_GETTER ( specFileFilename,                SpecUtils_SpecFile_filename )
SPECFILE_STR_GETTER ( specFileUuid,                    SpecUtils_SpecFile_uuid )
SPECFILE_STR_GETTER ( specFileMeasurementLocationName, SpecUtils_SpecFile_measurement_location_name )
SPECFILE_STR_GETTER ( specFileMeasurementOperator,     SpecUtils_SpecFile_measurement_operator )
SPECFILE_STR_GETTER ( specFileInstrumentType,          SpecUtils_SpecFile_instrument_type )
SPECFILE_STR_GETTER ( specFileManufacturer,            SpecUtils_SpecFile_manufacturer )
SPECFILE_STR_GETTER ( specFileInstrumentModel,         SpecUtils_SpecFile_instrument_model )
SPECFILE_STR_GETTER ( specFileInstrumentId,            SpecUtils_SpecFile_instrument_id )
SPECFILE_BOOL_GETTER( specFileHasGpsInfo,              SpecUtils_SpecFile_has_gps_info )
SPECFILE_DBL_GETTER ( specFileMeanLatitude,            SpecUtils_SpecFile_mean_latitude )
SPECFILE_DBL_GETTER ( specFileMeanLongitude,           SpecUtils_SpecFile_mean_longitude )
SPECFILE_BOOL_GETTER( specFileContainsDerivedData,     SpecUtils_SpecFile_contains_derived_data )
SPECFILE_BOOL_GETTER( specFileContainsNonDerivedData,  SpecUtils_SpecFile_contains_non_derived_data )

extern "C" JNIEXPORT jint JNICALL
Java_gov_sandia_specutils_internal_Native_specFileDetectorType
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "specFileDetectorType" ) )
    return 0;
  return guard( env, "specFileDetectorType", jint( 0 ), [&]() -> jint {
    return static_cast<jint>( SpecUtils_SpecFile_detector_type( handle_as<SpecUtils_SpecFile>( h ) ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileGetMeasurementByIndex
  ( JNIEnv *env, jclass, jlong h, jint index )
{
  if( check_handle( env, h, "specFileGetMeasurementByIndex" ) || (index < 0) )
    return 0;
  return guard( env, "specFileGetMeasurementByIndex", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_SpecFile_get_measurement_by_index( handle_as<SpecUtils_SpecFile>( h ),
                                                                   static_cast<uint32_t>( index ) ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileGetMeasurementBySampleDet
  ( JNIEnv *env, jclass, jlong h, jint sampleNumber, jstring jdet )
{
  if( check_handle( env, h, "specFileGetMeasurementBySampleDet" ) || !jdet )
    return 0;
  return guard( env, "specFileGetMeasurementBySampleDet", jlong( 0 ), [&]() -> jlong {
    const JStringUtf8 det( env, jdet );
    if( det.is_null() )
      return 0;
    return to_handle( SpecUtils_SpecFile_get_measurement_by_sample_det( handle_as<SpecUtils_SpecFile>( h ),
                                                                        sampleNumber, det.c_str() ) );
  } );
}

// Reference-counted measurement handles: these keep the underlying measurement alive independent of
// the SpecFile, so the wrapper cannot dangle if the file is later modified or destroyed.
extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileGetMeasurementRefByIndex
  ( JNIEnv *env, jclass, jlong h, jint index )
{
  if( check_handle( env, h, "specFileGetMeasurementRefByIndex" ) || (index < 0) )
    return 0;
  return guard( env, "specFileGetMeasurementRefByIndex", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_SpecFile_get_measurement_ref_by_index( handle_as<SpecUtils_SpecFile>( h ),
                                                                       static_cast<uint32_t>( index ) ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileGetMeasurementRefBySampleDet
  ( JNIEnv *env, jclass, jlong h, jint sampleNumber, jstring jdet )
{
  if( check_handle( env, h, "specFileGetMeasurementRefBySampleDet" ) || !jdet )
    return 0;
  return guard( env, "specFileGetMeasurementRefBySampleDet", jlong( 0 ), [&]() -> jlong {
    const JStringUtf8 det( env, jdet );
    if( det.is_null() )
      return 0;
    return to_handle( SpecUtils_SpecFile_get_measurement_ref_by_sample_det( handle_as<SpecUtils_SpecFile>( h ),
                                                                            sampleNumber, det.c_str() ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_measurementPtrFromRef
  ( JNIEnv *env, jclass, jlong refHandle )
{
  if( check_handle( env, refHandle, "measurementPtrFromRef" ) )
    return 0;
  return guard( env, "measurementPtrFromRef", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_Measurement_ptr_from_ref(
                                   handle_as<const SpecUtils_CountedRef_Measurement>( refHandle ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_countedRefMeasurementDestroy
  ( JNIEnv *env, jclass, jlong refHandle )
{
  if( refHandle == 0 )
    return;
  guard_void( env, "countedRefMeasurementDestroy", [&]() {
    SpecUtils_CountedRef_Measurement_destroy( handle_as<const SpecUtils_CountedRef_Measurement>( refHandle ) );
  } );
}

#define SPECFILE_INDEXED_STR_GETTER( jname, cname )                                 \
extern "C" JNIEXPORT jstring JNICALL                                                \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h, jint index )                                      \
{                                                                                   \
  if( check_handle( env, h, #jname ) || (index < 0) )                               \
    return nullptr;                                                                 \
  return guard( env, #jname, jstring( nullptr ), [&]() -> jstring {                 \
    return to_jstring( env, cname( handle_as<SpecUtils_SpecFile>( h ),              \
                                   static_cast<uint32_t>( index ) ) );              \
  } );                                                                              \
}

SPECFILE_INDEXED_STR_GETTER( specFileDetectorName,        SpecUtils_SpecFile_detector_name )
SPECFILE_INDEXED_STR_GETTER( specFileGammaDetectorName,   SpecUtils_SpecFile_gamma_detector_name )
SPECFILE_INDEXED_STR_GETTER( specFileNeutronDetectorName, SpecUtils_SpecFile_neutron_detector_name )
SPECFILE_INDEXED_STR_GETTER( specFileRemark,              SpecUtils_SpecFile_remark )
SPECFILE_INDEXED_STR_GETTER( specFileParseWarning,        SpecUtils_SpecFile_parse_warning )

extern "C" JNIEXPORT jint JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSampleNumber
  ( JNIEnv *env, jclass, jlong h, jint index )
{
  if( check_handle( env, h, "specFileSampleNumber" ) )
    return 0;
  if( index < 0 )
    return INT32_MIN;  // What the C API returns for an out-of-range index
  return guard( env, "specFileSampleNumber", jint( 0 ), [&]() -> jint {
    return SpecUtils_SpecFile_sample_number( handle_as<SpecUtils_SpecFile>( h ), static_cast<uint32_t>( index ) );
  } );
}

// =============================================================================
//  SpecFile mutators
// =============================================================================

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSumMeasurements
  ( JNIEnv *env, jclass, jlong h, jintArray jsamples, jobjectArray jdets )
{
  if( check_handle( env, h, "specFileSumMeasurements" ) )
    return 0;
  return guard( env, "specFileSumMeasurements", jlong( 0 ), [&]() -> jlong {
    const jsize ns = jsamples ? env->GetArrayLength( jsamples ) : jsize( 0 );
    std::vector<jint> samples( static_cast<size_t>( std::max( ns, jsize( 0 ) ) ) );
    if( ns > 0 )
      env->GetIntArrayRegion( jsamples, 0, ns, samples.data() );
    if( env->ExceptionCheck() )
      return 0;
    const std::vector<int> samples_i( begin( samples ), end( samples ) );

    JStringArrayUtf8 dets( env, jdets );
    if( !dets.ok() )
      return 0;

    // Nothing to sum (the C API documents NULL for this case).
    if( samples_i.empty() || (dets.size() == 0) )
      return 0;

    return to_handle( SpecUtils_SpecFile_sum_measurements( handle_as<SpecUtils_SpecFile>( h ),
                                                           samples_i.data(),
                                                           static_cast<uint32_t>( samples_i.size() ),
                                                           dets.data(), dets.size() ) );
  } );
}

// Hands an owned measurement to the file.  Returns a new counted reference to the measurement if the
//  file holds it afterwards: the caller no longer owns the raw measurement, and should use the
//  reference instead.  Returns 0 with a pending exception if the file did not take it: the caller
//  still owns it.  Returns -1 if the file took the measurement, but no longer holds it (e.g., the
//  cleanup step merged it into another measurement), or no reference to it could be made; the
//  caller must then forget the measurement, without freeing it.
//  A Java exception is only ever raised in the "caller still owns it" case, since Java code can not
//  see the return value once an exception is pending.
extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_specFileAddMeasurement
  ( JNIEnv *env, jclass, jlong h, jlong mh, jboolean cleanup )
{
  if( check_handle( env, h, "specFileAddMeasurement" )
      || check_handle( env, mh, "specFileAddMeasurement measurement" ) )
    return 0;

  SpecUtils_SpecFile * const file = handle_as<SpecUtils_SpecFile>( h );
  SpecUtils_Measurement * const meas = handle_as<SpecUtils_Measurement>( mh );

  char error[1024] = { '\0' };
  bool added = false;
  try
  {
    added = SpecUtils_SpecFile_add_measurement( file, meas, (cleanup == JNI_TRUE) );
  }catch( const std::exception &e )
  {
    snprintf( error, sizeof(error), "addMeasurement: %s", e.what() );
  }catch( ... )
  {
    snprintf( error, sizeof(error), "addMeasurement: unknown C++ exception" );
  }

  // Whether the call reported success or not, the file holding the measurement is what decides
  //  ownership (e.g., an exception from the cleanup step leaves the measurement in the file).
  //  `meas` must not be dereferenced from here on, as it may already have been freed.
  const SpecUtils_CountedRef_Measurement *ref = nullptr;
  try
  {
    ref = file_measurement_ref( file, meas );
  }catch( ... )
  {
    ref = nullptr;
  }

  if( ref )
    return to_handle( ref );

  if( added )
    return -1;

  throw_specutils( env, error[0] ? error : "addMeasurement: the measurement was not added" );
  return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileRemoveMeasurement
  ( JNIEnv *env, jclass, jlong h, jlong mh, jboolean cleanup )
{
  if( check_handle( env, h, "specFileRemoveMeasurement" )
      || check_handle( env, mh, "specFileRemoveMeasurement measurement" ) )
    return JNI_FALSE;
  return guard( env, "specFileRemoveMeasurement", jboolean( JNI_FALSE ), [&]() -> jboolean {
    SpecUtils_SpecFile * const file = handle_as<SpecUtils_SpecFile>( h );
    const SpecUtils_Measurement * const meas = handle_as<const SpecUtils_Measurement>( mh );
    if( index_of_measurement( file, meas ) < 0 )
      return JNI_FALSE;  // Not in this file; checked here so the C layer never sees a foreign pointer
    return SpecUtils_SpecFile_remove_measurement( file, meas, (cleanup == JNI_TRUE) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileRemoveMeasurements
  ( JNIEnv *env, jclass, jlong h, jlongArray jhandles )
{
  if( check_handle( env, h, "specFileRemoveMeasurements" ) )
    return JNI_FALSE;
  return guard( env, "specFileRemoveMeasurements", jboolean( JNI_FALSE ), [&]() -> jboolean {
    SpecUtils_SpecFile * const file = handle_as<SpecUtils_SpecFile>( h );

    const jsize n = jhandles ? env->GetArrayLength( jhandles ) : jsize( 0 );
    std::vector<jlong> handles( static_cast<size_t>( std::max( n, jsize( 0 ) ) ) );
    if( n > 0 )
      env->GetLongArrayRegion( jhandles, 0, n, handles.data() );
    if( env->ExceptionCheck() )
      return JNI_FALSE;
    if( handles.empty() )
      return JNI_TRUE;

    // Every measurement must be in the file (else nothing is removed), and each is removed once.
    std::sort( begin( handles ), end( handles ) );
    handles.erase( std::unique( begin( handles ), end( handles ) ), end( handles ) );

    std::vector<const SpecUtils_Measurement *> in_file;
    const uint32_t nmeas = SpecUtils_SpecFile_number_measurements( file );
    in_file.reserve( nmeas );
    for( uint32_t i = 0; i < nmeas; ++i )
      in_file.push_back( SpecUtils_SpecFile_get_measurement_by_index( file, i ) );
    std::sort( begin( in_file ), end( in_file ) );

    std::vector<const SpecUtils_Measurement *> to_remove;
    to_remove.reserve( handles.size() );
    for( const jlong mh : handles )
    {
      const SpecUtils_Measurement * const meas = handle_as<const SpecUtils_Measurement>( mh );
      if( !meas || !std::binary_search( begin( in_file ), end( in_file ), meas ) )
        return JNI_FALSE;
      to_remove.push_back( meas );
    }

    return SpecUtils_SpecFile_remove_measurements( file, to_remove.data(),
                                                   static_cast<uint32_t>( to_remove.size() ) )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileCleanup
  ( JNIEnv *env, jclass, jlong h, jboolean dontChange, jboolean reorder )
{
  if( check_handle( env, h, "specFileCleanup" ) )
    return;
  guard_void( env, "specFileCleanup", [&]() {
    SpecUtils_SpecFile_cleanup( handle_as<SpecUtils_SpecFile>( h ), (dontChange == JNI_TRUE),
                                (reorder == JNI_TRUE) );
  } );
}

// A null Java string sets the value to empty.
#define SPECFILE_STR_SETTER( jname, cname )                                         \
extern "C" JNIEXPORT void JNICALL                                                   \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h, jstring js )                                      \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return;                                                                         \
  guard_void( env, #jname, [&]() {                                                  \
    const JStringUtf8 s( env, js );                                                 \
    if( !env->ExceptionCheck() )                                                    \
      cname( handle_as<SpecUtils_SpecFile>( h ), s.c_str_or_empty() );              \
  } );                                                                              \
}

SPECFILE_STR_SETTER( specFileSetFilename,                SpecUtils_SpecFile_set_filename )
SPECFILE_STR_SETTER( specFileAddRemark,                  SpecUtils_SpecFile_add_remark )
SPECFILE_STR_SETTER( specFileSetUuid,                    SpecUtils_SpecFile_set_uuid )
SPECFILE_STR_SETTER( specFileSetMeasurementLocationName, SpecUtils_SpecFile_set_measurement_location_name )
SPECFILE_STR_SETTER( specFileSetInspection,              SpecUtils_SpecFile_set_inspection )
SPECFILE_STR_SETTER( specFileSetInstrumentType,          SpecUtils_SpecFile_set_instrument_type )
SPECFILE_STR_SETTER( specFileSetManufacturer,            SpecUtils_SpecFile_set_manufacturer )
SPECFILE_STR_SETTER( specFileSetInstrumentModel,         SpecUtils_SpecFile_set_instrument_model )
SPECFILE_STR_SETTER( specFileSetInstrumentId,            SpecUtils_SpecFile_set_instrument_id )

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetRemarks
  ( JNIEnv *env, jclass, jlong h, jobjectArray jarr )
{
  if( check_handle( env, h, "specFileSetRemarks" ) || !jarr )
    return;
  guard_void( env, "specFileSetRemarks", [&]() {
    JStringArrayUtf8 arr( env, jarr );
    if( arr.ok() )
      SpecUtils_SpecFile_set_remarks( handle_as<SpecUtils_SpecFile>( h ), arr.data(), arr.size() );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetParseWarnings
  ( JNIEnv *env, jclass, jlong h, jobjectArray jarr )
{
  if( check_handle( env, h, "specFileSetParseWarnings" ) || !jarr )
    return;
  guard_void( env, "specFileSetParseWarnings", [&]() {
    JStringArrayUtf8 arr( env, jarr );
    if( arr.ok() )
      SpecUtils_SpecFile_set_parse_warnings( handle_as<SpecUtils_SpecFile>( h ), arr.data(), arr.size() );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetLaneNumber
  ( JNIEnv *env, jclass, jlong h, jint n )
{
  if( check_handle( env, h, "specFileSetLaneNumber" ) )
    return;
  guard_void( env, "specFileSetLaneNumber", [&]() {
    SpecUtils_SpecFile_set_lane_number( handle_as<SpecUtils_SpecFile>( h ), n );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetDetectorType
  ( JNIEnv *env, jclass, jlong h, jint type )
{
  if( check_handle( env, h, "specFileSetDetectorType" ) )
    return;
  guard_void( env, "specFileSetDetectorType", [&]() {
    SpecUtils_SpecFile_set_detector_type( handle_as<SpecUtils_SpecFile>( h ),
                                          static_cast<SpecUtils_DetectorType>( type ) );
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileChangeDetectorName
  ( JNIEnv *env, jclass, jlong h, jstring joriginal, jstring jnewname )
{
  if( check_handle( env, h, "specFileChangeDetectorName" ) )
    return JNI_FALSE;
  return guard( env, "specFileChangeDetectorName", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 orig( env, joriginal ), name( env, jnewname );
    if( orig.is_null() || name.is_null() )
      return JNI_FALSE;
    return SpecUtils_SpecFile_change_detector_name( handle_as<SpecUtils_SpecFile>( h ), orig.c_str(),
                                                    name.c_str() ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetEnergyCalibrationFromCALpFile
  ( JNIEnv *env, jclass, jlong h, jstring jpath )
{
  if( check_handle( env, h, "specFileSetEnergyCalibrationFromCALpFile" ) )
    return JNI_FALSE;
  return guard( env, "specFileSetEnergyCalibrationFromCALpFile", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 path( env, jpath );
    if( bad_path( env, path ) )
      return JNI_FALSE;
    return set_energy_calibration_from_CALp_file( handle_as<SpecUtils_SpecFile>( h ), path.c_str() )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

// Per-measurement setters (only valid for measurements owned by the SpecFile; the C layer looks the
//  measurement up in the file, and returns false if it is not there).

#define SPECFILE_CHECK_MEAS( name )                                                 \
  if( check_handle( env, h, name ) || check_handle( env, mh, name " measurement" ) ) \
    return JNI_FALSE;

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementLiveTime
  ( JNIEnv *env, jclass, jlong h, jfloat t, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementLiveTime" )
  return guard( env, "specFileSetMeasurementLiveTime", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_live_time( handle_as<SpecUtils_SpecFile>( h ), t,
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementRealTime
  ( JNIEnv *env, jclass, jlong h, jfloat t, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementRealTime" )
  return guard( env, "specFileSetMeasurementRealTime", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_real_time( handle_as<SpecUtils_SpecFile>( h ), t,
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementStartTimeUsecs
  ( JNIEnv *env, jclass, jlong h, jlong usecs, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementStartTimeUsecs" )
  return guard( env, "specFileSetMeasurementStartTimeUsecs", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_start_time( handle_as<SpecUtils_SpecFile>( h ), usecs,
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementStartTimeStr
  ( JNIEnv *env, jclass, jlong h, jstring jdt, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementStartTimeStr" )
  return guard( env, "specFileSetMeasurementStartTimeStr", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 dt( env, jdt );
    if( dt.is_null() )
      return JNI_FALSE;
    return SpecUtils_SpecFile_set_measurement_start_time_str( handle_as<SpecUtils_SpecFile>( h ), dt.c_str(),
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementRemarks
  ( JNIEnv *env, jclass, jlong h, jobjectArray jarr, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementRemarks" )
  return guard( env, "specFileSetMeasurementRemarks", jboolean( JNI_FALSE ), [&]() -> jboolean {
    JStringArrayUtf8 arr( env, jarr );
    if( !arr.ok() )
      return JNI_FALSE;
    return SpecUtils_SpecFile_set_measurement_remarks( handle_as<SpecUtils_SpecFile>( h ), arr.data(),
                                         arr.size(), handle_as<const SpecUtils_Measurement>( mh ) )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementSourceType
  ( JNIEnv *env, jclass, jlong h, jint type, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementSourceType" )
  return guard( env, "specFileSetMeasurementSourceType", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_source_type( handle_as<SpecUtils_SpecFile>( h ),
                                         static_cast<SpecUtils_SourceType>( type ),
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementPosition
  ( JNIEnv *env, jclass, jlong h, jdouble lon, jdouble lat, jlong usecs, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementPosition" )
  return guard( env, "specFileSetMeasurementPosition", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_position( handle_as<SpecUtils_SpecFile>( h ), lon, lat, usecs,
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementTitle
  ( JNIEnv *env, jclass, jlong h, jstring jtitle, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementTitle" )
  return guard( env, "specFileSetMeasurementTitle", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 title( env, jtitle );
    if( env->ExceptionCheck() )
      return JNI_FALSE;
    return SpecUtils_SpecFile_set_measurement_title( handle_as<SpecUtils_SpecFile>( h ), title.c_str_or_empty(),
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementContainedNeutrons
  ( JNIEnv *env, jclass, jlong h, jboolean contained, jfloat counts, jfloat nlt, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementContainedNeutrons" )
  return guard( env, "specFileSetMeasurementContainedNeutrons", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_contained_neutrons( handle_as<SpecUtils_SpecFile>( h ),
                                         (contained == JNI_TRUE), counts, nlt,
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_specFileSetMeasurementEnergyCalibration
  ( JNIEnv *env, jclass, jlong h, jlong refH, jlong mh )
{
  SPECFILE_CHECK_MEAS( "specFileSetMeasurementEnergyCalibration" )
  if( check_handle( env, refH, "specFileSetMeasurementEnergyCalibration cal" ) )
    return JNI_FALSE;
  return guard( env, "specFileSetMeasurementEnergyCalibration", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_SpecFile_set_measurement_energy_calibration( handle_as<SpecUtils_SpecFile>( h ),
                                         handle_as<SpecUtils_CountedRef_EnergyCal>( refH ),
                                         handle_as<const SpecUtils_Measurement>( mh ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

#undef SPECFILE_CHECK_MEAS

// =============================================================================
//  Measurement
// =============================================================================

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_measurementCreate
  ( JNIEnv *env, jclass )
{
  return guard( env, "measurementCreate", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_Measurement_create() );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_measurementClone
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementClone" ) )
    return 0;
  return guard( env, "measurementClone", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_Measurement_clone( handle_as<const SpecUtils_Measurement>( h ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementDestroy
  ( JNIEnv *env, jclass, jlong h )
{
  if( h == 0 )
    return;
  guard_void( env, "measurementDestroy", [&]() {
    SpecUtils_Measurement_destroy( handle_as<SpecUtils_Measurement>( h ) );
  } );
}

extern "C" JNIEXPORT jint JNICALL
Java_gov_sandia_specutils_internal_Native_measurementMemorySize
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementMemorySize" ) )
    return 0;
  return guard( env, "measurementMemorySize", jint( 0 ), [&]() -> jint {
    return to_jint( SpecUtils_Measurement_memmorysize( handle_as<const SpecUtils_Measurement>( h ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetEqual
  ( JNIEnv *env, jclass, jlong lhs, jlong rhs )
{
  if( check_handle( env, lhs, "measurementSetEqual" ) || check_handle( env, rhs, "measurementSetEqual rhs" ) )
    return;
  if( lhs == rhs )
    return;
  guard_void( env, "measurementSetEqual", [&]() {
    SpecUtils_Measurement_set_equal( handle_as<SpecUtils_Measurement>( lhs ),
                                     handle_as<const SpecUtils_Measurement>( rhs ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementReset
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementReset" ) )
    return;
  guard_void( env, "measurementReset", [&]() {
    SpecUtils_Measurement_reset( handle_as<SpecUtils_Measurement>( h ) );
  } );
}

// ---- Measurement string getters/setters ----

#define MEAS_STR_GETTER( jname, cname )                                             \
extern "C" JNIEXPORT jstring JNICALL                                                \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return nullptr;                                                                 \
  return guard( env, #jname, jstring( nullptr ), [&]() -> jstring {                 \
    return to_jstring( env, cname( handle_as<const SpecUtils_Measurement>( h ) ) ); \
  } );                                                                              \
}

// A null Java string sets the value to empty.
#define MEAS_STR_SETTER( jname, cname )                                             \
extern "C" JNIEXPORT void JNICALL                                                   \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h, jstring js )                                      \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return;                                                                         \
  guard_void( env, #jname, [&]() {                                                  \
    const JStringUtf8 s( env, js );                                                 \
    if( !env->ExceptionCheck() )                                                    \
      cname( handle_as<SpecUtils_Measurement>( h ), s.c_str_or_empty() );           \
  } );                                                                              \
}

MEAS_STR_GETTER( measurementDescription,     SpecUtils_Measurement_description )
MEAS_STR_SETTER( measurementSetDescription,  SpecUtils_Measurement_set_description )
MEAS_STR_GETTER( measurementSourceString,    SpecUtils_Measurement_source_string )
MEAS_STR_SETTER( measurementSetSourceString, SpecUtils_Measurement_set_source_string )
MEAS_STR_GETTER( measurementTitle,           SpecUtils_Measurement_title )
MEAS_STR_SETTER( measurementSetTitle,        SpecUtils_Measurement_set_title )
MEAS_STR_GETTER( measurementDetectorName,    SpecUtils_Measurement_detector_name )
MEAS_STR_SETTER( measurementSetDetectorName, SpecUtils_Measurement_set_detector_name )
MEAS_STR_GETTER( measurementDetectorType,    SpecUtils_Measurement_detector_type )

// ---- Measurement numeric getters ----

#define MEAS_GETTER( jtype, fallback, jname, expr )                                 \
extern "C" JNIEXPORT jtype JNICALL                                                  \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return fallback;                                                                \
  return guard( env, #jname, jtype( fallback ), [&]() -> jtype {                    \
    const SpecUtils_Measurement * const m = handle_as<const SpecUtils_Measurement>( h ); \
    return expr;                                                                    \
  } );                                                                              \
}

#define MEAS_FLT_GETTER( jname, cname )  MEAS_GETTER( jfloat, 0.0f, jname, cname( m ) )
#define MEAS_DBL_GETTER( jname, cname )  MEAS_GETTER( jdouble, 0.0, jname, cname( m ) )
#define MEAS_BOOL_GETTER( jname, cname ) MEAS_GETTER( jboolean, JNI_FALSE, jname, (cname( m ) ? JNI_TRUE : JNI_FALSE) )
#define MEAS_UINT_GETTER( jname, cname ) MEAS_GETTER( jint, 0, jname, to_jint( cname( m ) ) )
#define MEAS_ENUM_GETTER( jname, cname ) MEAS_GETTER( jint, 0, jname, static_cast<jint>( cname( m ) ) )

MEAS_FLT_GETTER ( measurementRealTime,              SpecUtils_Measurement_real_time )
MEAS_FLT_GETTER ( measurementLiveTime,              SpecUtils_Measurement_live_time )
MEAS_FLT_GETTER ( measurementNeutronLiveTime,       SpecUtils_Measurement_neutron_live_time )
MEAS_DBL_GETTER ( measurementGammaCountSum,         SpecUtils_Measurement_gamma_count_sum )
MEAS_DBL_GETTER ( measurementNeutronCountSum,       SpecUtils_Measurement_neutron_count_sum )
MEAS_BOOL_GETTER( measurementIsOccupied,            SpecUtils_Measurement_is_occupied )
MEAS_BOOL_GETTER( measurementContainedNeutron,      SpecUtils_Measurement_contained_neutron )
MEAS_UINT_GETTER( measurementNumberGammaChannels,   SpecUtils_Measurement_number_gamma_channels )
MEAS_GETTER     ( jint, 0, measurementSampleNumber, SpecUtils_Measurement_sample_number( m ) )
MEAS_FLT_GETTER ( measurementSpeed,                 SpecUtils_Measurement_speed )
MEAS_BOOL_GETTER( measurementHasGpsInfo,            SpecUtils_Measurement_has_gps_info )
MEAS_DBL_GETTER ( measurementLatitude,              SpecUtils_Measurement_latitude )
MEAS_DBL_GETTER ( measurementLongitude,             SpecUtils_Measurement_longitude )
MEAS_FLT_GETTER ( measurementDoseRate,              SpecUtils_Measurement_dose_rate )
MEAS_FLT_GETTER ( measurementExposureRate,          SpecUtils_Measurement_exposure_rate )
MEAS_UINT_GETTER( measurementNumberRemarks,         SpecUtils_Measurement_number_remarks )
MEAS_UINT_GETTER( measurementNumberParseWarnings,   SpecUtils_Measurement_number_parse_warnings )
MEAS_ENUM_GETTER( measurementOccupancyStatus,       SpecUtils_Measurement_occupancy_status )
MEAS_ENUM_GETTER( measurementQualityStatus,         SpecUtils_Measurement_quality_status )
MEAS_ENUM_GETTER( measurementSourceType,            SpecUtils_Measurement_source_type )
MEAS_GETTER     ( jint, 0, measurementDerivedDataProperties,
                  static_cast<jint>( SpecUtils_Measurement_derived_data_properties( m ) ) )
// `m` is const, but older versions of the C API take a non-const pointer here.
MEAS_GETTER     ( jlong, 0, measurementStartTimeUsecs,
                  SpecUtils_Measurement_start_time_usecs( const_cast<SpecUtils_Measurement *>( m ) ) )
MEAS_GETTER     ( jlong, 0, measurementPositionTimeMicrosec, SpecUtils_Measurement_position_time_microsec( m ) )
MEAS_GETTER     ( jchar, 0, measurementPcfTag,
                  static_cast<jchar>( static_cast<unsigned char>( SpecUtils_Measurement_pcf_tag( m ) ) ) )

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetStartTimeUsecs
  ( JNIEnv *env, jclass, jlong h, jlong usecs )
{
  if( check_handle( env, h, "measurementSetStartTimeUsecs" ) )
    return;
  guard_void( env, "measurementSetStartTimeUsecs", [&]() {
    SpecUtils_Measurement_set_start_time_usecs( handle_as<SpecUtils_Measurement>( h ), usecs );
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetStartTimeStr
  ( JNIEnv *env, jclass, jlong h, jstring jstr )
{
  if( check_handle( env, h, "measurementSetStartTimeStr" ) )
    return JNI_FALSE;
  return guard( env, "measurementSetStartTimeStr", jboolean( JNI_FALSE ), [&]() -> jboolean {
    const JStringUtf8 s( env, jstr );
    if( s.is_null() )
      return JNI_FALSE;
    return SpecUtils_Measurement_set_start_time_str( handle_as<SpecUtils_Measurement>( h ), s.c_str() )
           ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetPcfTag
  ( JNIEnv *env, jclass, jlong h, jchar c )
{
  if( check_handle( env, h, "measurementSetPcfTag" ) )
    return;
  guard_void( env, "measurementSetPcfTag", [&]() {
    SpecUtils_Measurement_set_pcf_tag( handle_as<SpecUtils_Measurement>( h ),
                                       static_cast<char>( static_cast<unsigned char>( c & 0xFF ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetSampleNumber
  ( JNIEnv *env, jclass, jlong h, jint n )
{
  if( check_handle( env, h, "measurementSetSampleNumber" ) )
    return;
  guard_void( env, "measurementSetSampleNumber", [&]() {
    SpecUtils_Measurement_set_sample_number( handle_as<SpecUtils_Measurement>( h ), n );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetOccupancyStatus
  ( JNIEnv *env, jclass, jlong h, jint status )
{
  if( check_handle( env, h, "measurementSetOccupancyStatus" ) )
    return;
  guard_void( env, "measurementSetOccupancyStatus", [&]() {
    SpecUtils_Measurement_set_occupancy_status( handle_as<SpecUtils_Measurement>( h ),
                                                static_cast<SpecUtils_OccupancyStatus>( status ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetSourceType
  ( JNIEnv *env, jclass, jlong h, jint type )
{
  if( check_handle( env, h, "measurementSetSourceType" ) )
    return;
  guard_void( env, "measurementSetSourceType", [&]() {
    SpecUtils_Measurement_set_source_type( handle_as<SpecUtils_Measurement>( h ),
                                           static_cast<SpecUtils_SourceType>( type ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetPosition
  ( JNIEnv *env, jclass, jlong h, jdouble lon, jdouble lat, jlong usecs )
{
  if( check_handle( env, h, "measurementSetPosition" ) )
    return;
  guard_void( env, "measurementSetPosition", [&]() {
    SpecUtils_Measurement_set_position( handle_as<SpecUtils_Measurement>( h ), lon, lat, usecs );
  } );
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_gov_sandia_specutils_internal_Native_measurementGammaChannelCounts
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementGammaChannelCounts" ) )
    return nullptr;
  return guard( env, "measurementGammaChannelCounts", jfloatArray( nullptr ), [&]() -> jfloatArray {
    const SpecUtils_Measurement * const m = handle_as<const SpecUtils_Measurement>( h );
    const uint32_t n = SpecUtils_Measurement_number_gamma_channels( m );
    const float * const data = SpecUtils_Measurement_gamma_channel_counts( m );
    return make_jfloat_array( env, data, n );
  } );
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_gov_sandia_specutils_internal_Native_measurementEnergyBounds
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementEnergyBounds" ) )
    return nullptr;
  return guard( env, "measurementEnergyBounds", jfloatArray( nullptr ), [&]() -> jfloatArray {
    // Size the copy from the calibration the energies come from (it has num_channels + 1 entries),
    //  rather than from the number of gamma counts, so the two disagreeing can never over-read.
    const SpecUtils_Measurement * const m = handle_as<const SpecUtils_Measurement>( h );
    const SpecUtils_EnergyCal * const cal = SpecUtils_Measurement_energy_calibration( m );
    const uint32_t nchannel = cal ? SpecUtils_EnergyCal_number_channels( cal ) : uint32_t( 0 );
    const float * const data = (nchannel > 0) ? SpecUtils_EnergyCal_channel_energies( cal ) : nullptr;
    return make_jfloat_array( env, data, data ? (nchannel + 1) : uint32_t( 0 ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_measurementEnergyCalibrationPtr
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementEnergyCalibrationPtr" ) )
    return 0;
  return guard( env, "measurementEnergyCalibrationPtr", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_Measurement_energy_calibration( handle_as<const SpecUtils_Measurement>( h ) ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_measurementEnergyCalibrationRef
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "measurementEnergyCalibrationRef" ) )
    return 0;
  return guard( env, "measurementEnergyCalibrationRef", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_Measurement_energy_calibration_ref( handle_as<const SpecUtils_Measurement>( h ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetGammaCounts
  ( JNIEnv *env, jclass, jlong h, jfloatArray jcounts, jfloat lt, jfloat rt )
{
  if( check_handle( env, h, "measurementSetGammaCounts" ) )
    return;
  guard_void( env, "measurementSetGammaCounts", [&]() {
    std::vector<float> counts;
    if( !copy_jfloats( env, jcounts, counts ) )
      return;
    SpecUtils_Measurement_set_gamma_counts( handle_as<SpecUtils_Measurement>( h ),
                                            counts.empty() ? nullptr : counts.data(),
                                            static_cast<uint32_t>( counts.size() ), lt, rt );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetNeutronCounts
  ( JNIEnv *env, jclass, jlong h, jfloatArray jcounts, jfloat nlt )
{
  if( check_handle( env, h, "measurementSetNeutronCounts" ) )
    return;
  guard_void( env, "measurementSetNeutronCounts", [&]() {
    std::vector<float> counts;
    if( !copy_jfloats( env, jcounts, counts ) )
      return;
    SpecUtils_Measurement_set_neutron_counts( handle_as<SpecUtils_Measurement>( h ),
                                              counts.empty() ? nullptr : counts.data(),
                                              static_cast<uint32_t>( counts.size() ), nlt );
  } );
}

extern "C" JNIEXPORT jstring JNICALL
Java_gov_sandia_specutils_internal_Native_measurementRemark
  ( JNIEnv *env, jclass, jlong h, jint i )
{
  if( check_handle( env, h, "measurementRemark" ) || (i < 0) )
    return nullptr;
  return guard( env, "measurementRemark", jstring( nullptr ), [&]() -> jstring {
    return to_jstring( env, SpecUtils_Measurement_remark( handle_as<const SpecUtils_Measurement>( h ),
                                                          static_cast<uint32_t>( i ) ) );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetRemarks
  ( JNIEnv *env, jclass, jlong h, jobjectArray jarr )
{
  if( check_handle( env, h, "measurementSetRemarks" ) )
    return;
  guard_void( env, "measurementSetRemarks", [&]() {
    JStringArrayUtf8 arr( env, jarr );
    if( arr.ok() )
      SpecUtils_Measurement_set_remarks( handle_as<SpecUtils_Measurement>( h ), arr.data(), arr.size() );
  } );
}

extern "C" JNIEXPORT jstring JNICALL
Java_gov_sandia_specutils_internal_Native_measurementParseWarning
  ( JNIEnv *env, jclass, jlong h, jint i )
{
  if( check_handle( env, h, "measurementParseWarning" ) || (i < 0) )
    return nullptr;
  return guard( env, "measurementParseWarning", jstring( nullptr ), [&]() -> jstring {
    return to_jstring( env, SpecUtils_Measurement_parse_warning( handle_as<const SpecUtils_Measurement>( h ),
                                                                 static_cast<uint32_t>( i ) ) );
  } );
}

extern "C" JNIEXPORT jdouble JNICALL
Java_gov_sandia_specutils_internal_Native_measurementGammaIntegral
  ( JNIEnv *env, jclass, jlong h, jfloat lo, jfloat hi )
{
  if( check_handle( env, h, "measurementGammaIntegral" ) )
    return 0.0;
  return guard( env, "measurementGammaIntegral", jdouble( 0.0 ), [&]() -> jdouble {
    return SpecUtils_Measurement_gamma_integral( handle_as<const SpecUtils_Measurement>( h ), lo, hi );
  } );
}

extern "C" JNIEXPORT jdouble JNICALL
Java_gov_sandia_specutils_internal_Native_measurementGammaChannelsSum
  ( JNIEnv *env, jclass, jlong h, jint start, jint end )
{
  if( check_handle( env, h, "measurementGammaChannelsSum" ) )
    return 0.0;
  if( start < 0 ) // A negative `end` is converted to a large number, and so gives the last channel
  {
    throw_illegal_argument( env, "gammaChannelsSum: the starting channel must not be negative" );
    return 0.0;
  }
  return guard( env, "measurementGammaChannelsSum", jdouble( 0.0 ), [&]() -> jdouble {
    return SpecUtils_Measurement_gamma_channels_sum( handle_as<const SpecUtils_Measurement>( h ),
                                                     static_cast<uint32_t>( start ),
                                                     static_cast<uint32_t>( end ) );
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_measurementCombineGammaChannels
  ( JNIEnv *env, jclass, jlong h, jint n )
{
  if( check_handle( env, h, "measurementCombineGammaChannels" ) )
    return JNI_FALSE;
  return guard( env, "measurementCombineGammaChannels", jboolean( JNI_FALSE ), [&]() -> jboolean {
    // Less than two channels is a no-op
    return SpecUtils_Measurement_combine_gamma_channels( handle_as<SpecUtils_Measurement>( h ),
                                                         static_cast<uint32_t>( std::max( n, jint( 0 ) ) ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_measurementRebin
  ( JNIEnv *env, jclass, jlong h, jlong refH )
{
  if( check_handle( env, h, "measurementRebin" ) || check_handle( env, refH, "measurementRebin cal" ) )
    return JNI_FALSE;
  return guard( env, "measurementRebin", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_Measurement_rebin( handle_as<SpecUtils_Measurement>( h ),
                                        handle_as<SpecUtils_CountedRef_EnergyCal>( refH ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_measurementSetEnergyCalibration
  ( JNIEnv *env, jclass, jlong h, jlong refH )
{
  if( check_handle( env, h, "measurementSetEnergyCalibration" )
      || check_handle( env, refH, "measurementSetEnergyCalibration cal" ) )
    return JNI_FALSE;
  return guard( env, "measurementSetEnergyCalibration", jboolean( JNI_FALSE ), [&]() -> jboolean {
    return SpecUtils_Measurement_set_energy_calibration( handle_as<SpecUtils_Measurement>( h ),
                                        handle_as<SpecUtils_CountedRef_EnergyCal>( refH ) ) ? JNI_TRUE : JNI_FALSE;
  } );
}

// =============================================================================
//  EnergyCalibration
// =============================================================================

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalCreate
  ( JNIEnv *env, jclass )
{
  return guard( env, "energyCalCreate", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_EnergyCal_create() );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalDestroy
  ( JNIEnv *env, jclass, jlong h )
{
  if( h == 0 )
    return;
  guard_void( env, "energyCalDestroy", [&]() {
    SpecUtils_EnergyCal_destroy( handle_as<SpecUtils_EnergyCal>( h ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_countedRefEnergyCalCreate
  ( JNIEnv *env, jclass )
{
  return guard( env, "countedRefEnergyCalCreate", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_CountedRef_EnergyCal_create() );
  } );
}

extern "C" JNIEXPORT void JNICALL
Java_gov_sandia_specutils_internal_Native_countedRefEnergyCalDestroy
  ( JNIEnv *env, jclass, jlong h )
{
  if( h == 0 )
    return;
  guard_void( env, "countedRefEnergyCalDestroy", [&]() {
    SpecUtils_CountedRef_EnergyCal_destroy( handle_as<SpecUtils_CountedRef_EnergyCal>( h ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalPtrFromRef
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "energyCalPtrFromRef" ) )
    return 0;
  return guard( env, "energyCalPtrFromRef", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_EnergyCal_ptr_from_ref( handle_as<SpecUtils_CountedRef_EnergyCal>( h ) ) );
  } );
}

extern "C" JNIEXPORT jlong JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalMakeCountedRef
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "energyCalMakeCountedRef" ) )
    return 0;
  return guard( env, "energyCalMakeCountedRef", jlong( 0 ), [&]() -> jlong {
    return to_handle( SpecUtils_EnergyCal_make_counted_ref( handle_as<SpecUtils_EnergyCal>( h ) ) );
  } );
}

#define ENERGYCAL_GETTER( jtype, fallback, jname, expr )                            \
extern "C" JNIEXPORT jtype JNICALL                                                  \
Java_gov_sandia_specutils_internal_Native_##jname                                   \
  ( JNIEnv *env, jclass, jlong h )                                                  \
{                                                                                   \
  if( check_handle( env, h, #jname ) )                                              \
    return fallback;                                                                \
  return guard( env, #jname, jtype( fallback ), [&]() -> jtype {                    \
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h ); \
    return expr;                                                                    \
  } );                                                                              \
}

ENERGYCAL_GETTER( jint, 0, energyCalType, static_cast<jint>( SpecUtils_EnergyCal_type( cal ) ) )
ENERGYCAL_GETTER( jboolean, JNI_FALSE, energyCalValid, (SpecUtils_EnergyCal_valid( cal ) ? JNI_TRUE : JNI_FALSE) )
ENERGYCAL_GETTER( jint, 0, energyCalNumberCoefficients, to_jint( SpecUtils_EnergyCal_number_coefficients( cal ) ) )
ENERGYCAL_GETTER( jint, 0, energyCalNumberDeviationPairs, to_jint( SpecUtils_EnergyCal_number_deviation_pairs( cal ) ) )
ENERGYCAL_GETTER( jint, 0, energyCalNumberChannels, to_jint( SpecUtils_EnergyCal_number_channels( cal ) ) )
ENERGYCAL_GETTER( jfloatArray, nullptr, energyCalCoefficients,
                  make_jfloat_array( env, SpecUtils_EnergyCal_coefficients( cal ),
                                     SpecUtils_EnergyCal_number_coefficients( cal ) ) )

extern "C" JNIEXPORT jfloatArray JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalChannelEnergies
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "energyCalChannelEnergies" ) )
    return nullptr;
  return guard( env, "energyCalChannelEnergies", jfloatArray( nullptr ), [&]() -> jfloatArray {
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h );
    // The channel energies have one more entry than the number of channels (when there are any).
    const uint32_t n = SpecUtils_EnergyCal_number_channels( cal );
    const float * const data = (n > 0) ? SpecUtils_EnergyCal_channel_energies( cal ) : nullptr;
    return make_jfloat_array( env, data, data ? (n + 1) : uint32_t( 0 ) );
  } );
}

extern "C" JNIEXPORT jfloat JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalDeviationEnergy
  ( JNIEnv *env, jclass, jlong h, jint i )
{
  if( check_handle( env, h, "energyCalDeviationEnergy" ) || (i < 0) )
    return 0.0f;
  return guard( env, "energyCalDeviationEnergy", jfloat( 0.0f ), [&]() -> jfloat {
    return SpecUtils_EnergyCal_deviation_energy( handle_as<const SpecUtils_EnergyCal>( h ),
                                                 static_cast<uint32_t>( i ) );
  } );
}

extern "C" JNIEXPORT jfloat JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalDeviationOffset
  ( JNIEnv *env, jclass, jlong h, jint i )
{
  if( check_handle( env, h, "energyCalDeviationOffset" ) || (i < 0) )
    return 0.0f;
  return guard( env, "energyCalDeviationOffset", jfloat( 0.0f ), [&]() -> jfloat {
    return SpecUtils_EnergyCal_deviation_offset( handle_as<const SpecUtils_EnergyCal>( h ),
                                                 static_cast<uint32_t>( i ) );
  } );
}

namespace
{
// Shared implementation of energyCalSetPolynomial / energyCalSetFullRangeFraction.
template<typename SetFcn>
jboolean set_coefficients( JNIEnv *env, const char *what, const jlong h, const jint numChannels,
                           const jfloatArray jcoeffs, const jfloatArray jdev, SetFcn set_fcn )
{
  if( check_handle( env, h, what ) )
    return JNI_FALSE;
  if( numChannels < 0 )
  {
    throw_illegal_argument( env, "number of channels must not be negative" );
    return JNI_FALSE;
  }

  return guard( env, what, jboolean( JNI_FALSE ), [&]() -> jboolean {
    std::vector<float> coeffs, devs;
    if( !copy_jfloats( env, jcoeffs, coeffs ) || !copy_jfloats( env, jdev, devs ) )
      return JNI_FALSE;
    if( devs.size() % 2 )
    {
      throw_illegal_argument( env, "deviation pairs must have an even number of entries" );
      return JNI_FALSE;
    }
    return set_fcn( handle_as<SpecUtils_EnergyCal>( h ), static_cast<uint32_t>( numChannels ),
                    coeffs.empty() ? nullptr : coeffs.data(), static_cast<uint32_t>( coeffs.size() ),
                    devs.empty() ? nullptr : devs.data(), static_cast<uint32_t>( devs.size() / 2 ) )
           ? JNI_TRUE : JNI_FALSE;
  } );
}//set_coefficients(...)
}//namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalSetPolynomial
  ( JNIEnv *env, jclass, jlong h, jint numChannels, jfloatArray jcoeffs, jfloatArray jdev )
{
  return set_coefficients( env, "energyCalSetPolynomial", h, numChannels, jcoeffs, jdev,
                           &SpecUtils_EnergyCal_set_polynomial );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalSetFullRangeFraction
  ( JNIEnv *env, jclass, jlong h, jint numChannels, jfloatArray jcoeffs, jfloatArray jdev )
{
  return set_coefficients( env, "energyCalSetFullRangeFraction", h, numChannels, jcoeffs, jdev,
                           &SpecUtils_EnergyCal_set_full_range_fraction );
}

extern "C" JNIEXPORT jboolean JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalSetLowerChannelEnergy
  ( JNIEnv *env, jclass, jlong h, jint numChannels, jfloatArray jenergies )
{
  if( check_handle( env, h, "energyCalSetLowerChannelEnergy" ) )
    return JNI_FALSE;
  if( numChannels < 0 )
  {
    throw_illegal_argument( env, "number of channels must not be negative" );
    return JNI_FALSE;
  }
  return guard( env, "energyCalSetLowerChannelEnergy", jboolean( JNI_FALSE ), [&]() -> jboolean {
    std::vector<float> energies;
    if( !copy_jfloats( env, jenergies, energies ) )
      return JNI_FALSE;
    return SpecUtils_EnergyCal_set_lower_channel_energy( handle_as<SpecUtils_EnergyCal>( h ),
                                      static_cast<uint32_t>( numChannels ),
                                      static_cast<uint32_t>( energies.size() ),
                                      energies.empty() ? nullptr : energies.data() ) ? JNI_TRUE : JNI_FALSE;
  } );
}

// The channel/energy queries throw in SpecUtils when no calibration is set, or (for lower channel
//  edge calibrations) when the input is outside the calibrated range; we check for these cases up
//  front so they reliably become a SpecUtilsException, whatever the C layer returns for them.

extern "C" JNIEXPORT jdouble JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalChannelForEnergy
  ( JNIEnv *env, jclass, jlong h, jdouble energy )
{
  if( check_handle( env, h, "energyCalChannelForEnergy" ) )
    return 0.0;
  return guard( env, "energyCalChannelForEnergy", jdouble( 0.0 ), [&]() -> jdouble {
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h );
    if( check_cal_set( env, cal, "channelForEnergy" ) )
      return 0.0;

    if( SpecUtils_EnergyCal_type( cal ) == SpecUtils_EnergyCal_LowerChannelEdge )
    {
      // Matches EnergyCalibration::channel_for_energy, which compares as float
      const uint32_t n = SpecUtils_EnergyCal_number_channels( cal );
      const float * const energies = SpecUtils_EnergyCal_channel_energies( cal );
      const float e = static_cast<float>( energy );
      if( !energies || (n < 1) || !(e >= energies[0]) || !(e < energies[n]) )
      {
        throw_specutils( env, "channelForEnergy: energy is outside the range of the lower channel"
                              " edge energy calibration" );
        return 0.0;
      }
    }//if( LowerChannelEdge )

    return SpecUtils_EnergyCal_channel_for_energy( cal, energy );
  } );
}

extern "C" JNIEXPORT jdouble JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalEnergyForChannel
  ( JNIEnv *env, jclass, jlong h, jdouble channel )
{
  if( check_handle( env, h, "energyCalEnergyForChannel" ) )
    return 0.0;
  return guard( env, "energyCalEnergyForChannel", jdouble( 0.0 ), [&]() -> jdouble {
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h );
    if( check_cal_set( env, cal, "energyForChannel" ) )
      return 0.0;

    if( SpecUtils_EnergyCal_type( cal ) == SpecUtils_EnergyCal_LowerChannelEdge )
    {
      // Valid channels are [0, num_channels]; this also keeps NaN away from a float->integer cast.
      const uint32_t n = SpecUtils_EnergyCal_number_channels( cal );
      if( !(channel >= 0.0) || !(channel <= static_cast<double>( n )) )
      {
        throw_specutils( env, "energyForChannel: channel is outside the range of the lower channel"
                              " edge energy calibration" );
        return 0.0;
      }
    }//if( LowerChannelEdge )

    return SpecUtils_EnergyCal_energy_for_channel( cal, channel );
  } );
}

extern "C" JNIEXPORT jfloat JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalLowerEnergy
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "energyCalLowerEnergy" ) )
    return 0.0f;
  return guard( env, "energyCalLowerEnergy", jfloat( 0.0f ), [&]() -> jfloat {
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h );
    if( check_cal_set( env, cal, "lowerEnergy" ) )
      return 0.0f;
    return SpecUtils_EnergyCal_lower_energy( cal );
  } );
}

extern "C" JNIEXPORT jfloat JNICALL
Java_gov_sandia_specutils_internal_Native_energyCalUpperEnergy
  ( JNIEnv *env, jclass, jlong h )
{
  if( check_handle( env, h, "energyCalUpperEnergy" ) )
    return 0.0f;
  return guard( env, "energyCalUpperEnergy", jfloat( 0.0f ), [&]() -> jfloat {
    const SpecUtils_EnergyCal * const cal = handle_as<const SpecUtils_EnergyCal>( h );
    if( check_cal_set( env, cal, "upperEnergy" ) )
      return 0.0f;
    return SpecUtils_EnergyCal_upper_energy( cal );
  } );
}
