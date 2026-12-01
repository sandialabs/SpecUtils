/* SpecUtils: a library to parse, save, and manipulate gamma spectrum data files.

 Copyright 2018 National Technology & Engineering Solutions of Sandia, LLC
 (NTESS). Under the terms of Contract DE-NA0003525 with NTESS, the U.S.
 Government retains certain rights in this software.
 For questions contact William Johnson via email at wcjohns@sandia.gov, or
 alternative emails of interspec@sandia.gov.

 This library is free software; you can redistribute it and/or
 modify it under the terms of the GNU Lesser General Public
 License as published by the Free Software Foundation; either
 version 2.1 of the License, or (at your option) any later version.

 This library is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 Lesser General Public License for more details.

 You should have received a copy of the GNU Lesser General Public
 License along with this library; if not, write to the Free Software
 Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <vector>
#include <sstream>
#include <cmath>
#include <chrono>
#include <memory>
#include <functional>
#include <iostream>

#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#include "SpecUtils/SpecFile.h"
#include "SpecUtils/CAMIO.h"
#include "SpecUtils/EnergyCalibration.h"
#include "SpecUtils/DateTime.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/Filesystem.h"

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include <zlib.h>
#include "SpecUtils/UriSpectrum.h"
#endif

using namespace std;
using namespace SpecUtils;

// Command-line arguments, captured in main() so tests can access --indir=
static vector<string> g_cl_args;

int main( int argc, char **argv )
{
  for( int i = 0; i < argc; ++i )
    g_cl_args.push_back( argv[i] );

  return doctest::Context( argc, argv ).run();
}


static string get_indir()
{
  string indir;
  for( size_t i = 1; i < g_cl_args.size(); ++i )
  {
    if( SpecUtils::istarts_with( g_cl_args[i], "--indir=" ) )
      indir = g_cl_args[i].substr( 8 );
  }

  SpecUtils::ireplace_all( indir, "%20", " " );
  while( indir.size() && (indir[0] == '"' || indir[0] == '\\') )
    indir = indir.substr( 1 );
  while( indir.size() && (indir.back() == '"' || indir.back() == '\\') )
    indir = indir.substr( 0, indir.size() - 1 );

  return indir;
}


struct FormatInfo
{
  SaveSpectrumAsType format;
  const char *name;
  bool is_single_spectrum;     // true = format sums all records into one spectrum on write
  bool preserves_live_time;
  bool preserves_real_time;
  bool preserves_neutron_counts;
  bool preserves_gps;
  bool preserves_num_channels;  // false for Exploranium (may truncate channels)
  bool preserves_exact_counts;  // false for formats that may round/truncate counts
  float count_tolerance;        // relative tolerance for gamma count sum comparison
  bool preserves_start_time;    // true if format stores a measurement start time
  int start_time_tolerance_sec; // allowed round-trip drift; 1 for whole-second-precision formats
  function<bool( SpecFile &, istream & )> loader;
};


static vector<FormatInfo> get_formats()
{
  vector<FormatInfo> formats;

  // Multi-record formats
  formats.push_back( {
    SaveSpectrumAsType::N42_2012, "N42_2012",
    false, true, true, true, true, true, true, 0.001f,
    true, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_N42( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::N42_2006, "N42_2006",
    false, true, true, true, true, true, true, 0.001f,
    true, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_N42( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::Pcf, "Pcf",
    false, true, true, true, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_pcf( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::Txt, "Txt",
    false, true, true, false, false, true, true, 0.001f,
    false, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_txt_or_csv( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::Csv, "Csv",
    false, false, false, false, false, true, true, 0.001f,
    false, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_txt_or_csv( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::ExploraniumGr130v0, "ExploraniumGr130v0",
    false, false, false, false, false, false, false, 0.15f,
    false, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_binary_exploranium( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::ExploraniumGr135v2, "ExploraniumGr135v2",
    false, false, false, false, false, false, false, 0.15f,
    false, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_binary_exploranium( is ); }
  } );

  // Single-spectrum formats (sum all records on write)
  formats.push_back( {
    SaveSpectrumAsType::Chn, "Chn",
    true, true, true, false, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_chn( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::SpcBinaryInt, "SpcBinaryInt",
    true, true, true, false, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_binary_spc( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::SpcBinaryFloat, "SpcBinaryFloat",
    true, true, true, false, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_binary_spc( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::SpcAscii, "SpcAscii",
    true, true, true, false, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_iaea_spc( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::SpeIaea, "SpeIaea",
    true, true, true, false, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_iaea( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::Cnf, "Cnf",
    true, true, true, false, true, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_cnf( is ); }
  } );

  formats.push_back( {
    SaveSpectrumAsType::Tka, "Tka",
    true, false, false, false, false, true, true, 0.01f,
    false, 0,
    []( SpecFile &sf, istream &is ) { return sf.load_from_tka( is ); }
  } );

#if( SpecUtils_ENABLE_URI_SPECTRA )
  formats.push_back( {
    SaveSpectrumAsType::Uri, "Uri",
    true, true, true, true, false, true, true, 0.01f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_uri( is ); }
  } );
#endif

  return formats;
}//get_formats()


// Helper to compare a reloaded file against the original for a given format.
// For single-spectrum formats with multi-record input, the original's summed measurement
// is used as the reference.
static void compare_roundtrip( const SpecFile &original,
                               const SpecFile &reloaded,
                               const FormatInfo &fmt )
{
  // Basic check: reloaded file has at least one measurement
  CHECK_MESSAGE( reloaded.num_measurements() >= 1,
    fmt.name << ": reloaded file has no measurements" );

  if( reloaded.num_measurements() < 1 )
    return;

  if( fmt.is_single_spectrum )
  {
    // For single-spectrum formats, compare against summed original
    const set<int> &samples = original.sample_numbers();
    const vector<string> &det_names = original.gamma_detector_names();

    shared_ptr<Measurement> summed = original.sum_measurements( samples, det_names, nullptr );
    CHECK_MESSAGE( summed != nullptr, fmt.name << ": failed to sum original measurements" );
    if( !summed )
      return;

    // Reloaded should have exactly 1 measurement
    CHECK_MESSAGE( reloaded.num_measurements() == 1,
      fmt.name << ": expected 1 measurement, got " << reloaded.num_measurements() );

    const shared_ptr<const Measurement> reloaded_meas = reloaded.measurement_at_index( 0 );
    CHECK_MESSAGE( reloaded_meas != nullptr, fmt.name << ": reloaded measurement is null" );
    if( !reloaded_meas )
      return;

    // Compare gamma count sum
    const double orig_counts = summed->gamma_count_sum();
    const double reload_counts = reloaded_meas->gamma_count_sum();

    if( orig_counts > 1.0 )
    {
      const double rel_diff = fabs( orig_counts - reload_counts ) / orig_counts;
      CHECK_MESSAGE( rel_diff < fmt.count_tolerance,
        fmt.name << ": gamma count sum mismatch: original=" << orig_counts
        << " reloaded=" << reload_counts << " rel_diff=" << rel_diff );
    }

    // Compare number of channels
    if( fmt.preserves_num_channels && summed->gamma_counts() && reloaded_meas->gamma_counts() )
    {
      CHECK_MESSAGE( summed->gamma_counts()->size() == reloaded_meas->gamma_counts()->size(),
        fmt.name << ": channel count mismatch: original=" << summed->gamma_counts()->size()
        << " reloaded=" << reloaded_meas->gamma_counts()->size() );
    }

    // Compare live time
    if( fmt.preserves_live_time && summed->live_time() > 0.0f )
    {
      const float orig_lt = summed->live_time();
      const float reload_lt = reloaded_meas->live_time();
      const float rel_diff = fabsf( orig_lt - reload_lt ) / orig_lt;
      CHECK_MESSAGE( rel_diff < 0.01f,
        fmt.name << ": live time mismatch: original=" << orig_lt
        << " reloaded=" << reload_lt );
    }

    // Compare real time
    if( fmt.preserves_real_time && summed->real_time() > 0.0f )
    {
      const float orig_rt = summed->real_time();
      const float reload_rt = reloaded_meas->real_time();
      const float rel_diff = fabsf( orig_rt - reload_rt ) / orig_rt;
      CHECK_MESSAGE( rel_diff < 0.01f,
        fmt.name << ": real time mismatch: original=" << orig_rt
        << " reloaded=" << reload_rt );
    }

    // Compare start time
    if( fmt.preserves_start_time
        && !SpecUtils::is_special( summed->start_time() )
        && !SpecUtils::is_special( reloaded_meas->start_time() ) )
    {
      const SpecUtils::time_point_t orig_st = summed->start_time();
      const SpecUtils::time_point_t reload_st = reloaded_meas->start_time();
      const auto signed_diff = orig_st - reload_st;
      const auto diff = (signed_diff < signed_diff.zero()) ? -signed_diff : signed_diff;
      const auto tolerance = std::chrono::seconds( fmt.start_time_tolerance_sec );
      CHECK_MESSAGE( diff <= tolerance,
        fmt.name << ": start time mismatch: original="
        << SpecUtils::to_iso_string( orig_st )
        << " reloaded=" << SpecUtils::to_iso_string( reload_st ) );
    }
  }
  else
  {
    // Multi-record formats: compare aggregate quantities

    // For formats that truly preserve record structure, check measurement count
    if( fmt.format == SaveSpectrumAsType::N42_2012
       || fmt.format == SaveSpectrumAsType::N42_2006
       || fmt.format == SaveSpectrumAsType::Pcf )
    {
      CHECK_MESSAGE( reloaded.num_measurements() == original.num_measurements(),
        fmt.name << ": measurement count mismatch: original=" << original.num_measurements()
        << " reloaded=" << reloaded.num_measurements() );
    }

    // Compare total gamma count sum
    const double orig_counts = original.gamma_count_sum();
    const double reload_counts = reloaded.gamma_count_sum();

    if( orig_counts > 1.0 )
    {
      const double rel_diff = fabs( orig_counts - reload_counts ) / orig_counts;
      CHECK_MESSAGE( rel_diff < fmt.count_tolerance,
        fmt.name << ": gamma count sum mismatch: original=" << orig_counts
        << " reloaded=" << reload_counts << " rel_diff=" << rel_diff );
    }

    // Compare total live time
    if( fmt.preserves_live_time && original.gamma_live_time() > 0.0f )
    {
      const float orig_lt = original.gamma_live_time();
      const float reload_lt = reloaded.gamma_live_time();
      const float rel_diff = fabsf( orig_lt - reload_lt ) / orig_lt;
      CHECK_MESSAGE( rel_diff < 0.01f,
        fmt.name << ": total live time mismatch: original=" << orig_lt
        << " reloaded=" << reload_lt );
    }

    // Compare total real time
    if( fmt.preserves_real_time && original.gamma_real_time() > 0.0f )
    {
      const float orig_rt = original.gamma_real_time();
      const float reload_rt = reloaded.gamma_real_time();
      const float rel_diff = fabsf( orig_rt - reload_rt ) / orig_rt;
      CHECK_MESSAGE( rel_diff < 0.01f,
        fmt.name << ": total real time mismatch: original=" << orig_rt
        << " reloaded=" << reload_rt );
    }

    // Compare neutron counts
    if( fmt.preserves_neutron_counts && original.neutron_counts_sum() > 0.0 )
    {
      const double orig_n = original.neutron_counts_sum();
      const double reload_n = reloaded.neutron_counts_sum();
      const double rel_diff = fabs( orig_n - reload_n ) / orig_n;
      CHECK_MESSAGE( rel_diff < 0.01,
        fmt.name << ": neutron count mismatch: original=" << orig_n
        << " reloaded=" << reload_n );
    }

    // Compare GPS info
    if( fmt.preserves_gps && original.has_gps_info() )
    {
      CHECK_MESSAGE( reloaded.has_gps_info(),
        fmt.name << ": GPS info lost in roundtrip" );

      if( reloaded.has_gps_info() )
      {
        CHECK_MESSAGE( fabs( original.mean_latitude() - reloaded.mean_latitude() ) < 0.001,
          fmt.name << ": latitude mismatch" );
        CHECK_MESSAGE( fabs( original.mean_longitude() - reloaded.mean_longitude() ) < 0.001,
          fmt.name << ": longitude mismatch" );
      }
    }

    // Compare per-measurement start time on formats that preserve record structure.
    if( fmt.preserves_start_time
        && (fmt.format == SaveSpectrumAsType::N42_2012
            || fmt.format == SaveSpectrumAsType::N42_2006
            || fmt.format == SaveSpectrumAsType::Pcf)
        && (reloaded.num_measurements() == original.num_measurements()) )
    {
      const auto tolerance = std::chrono::seconds( fmt.start_time_tolerance_sec );
      for( size_t i = 0; i < original.num_measurements(); ++i )
      {
        const std::shared_ptr<const Measurement> orig_m = original.measurement_at_index( i );
        const std::shared_ptr<const Measurement> reload_m = reloaded.measurement_at_index( i );
        if( !orig_m || !reload_m )
          continue;
        if( SpecUtils::is_special( orig_m->start_time() )
            || SpecUtils::is_special( reload_m->start_time() ) )
          continue;
        const auto signed_diff = orig_m->start_time() - reload_m->start_time();
        const auto diff = (signed_diff < signed_diff.zero()) ? -signed_diff : signed_diff;
        CHECK_MESSAGE( diff <= tolerance,
          fmt.name << " meas " << i << ": start time mismatch: original="
          << SpecUtils::to_iso_string( orig_m->start_time() )
          << " reloaded=" << SpecUtils::to_iso_string( reload_m->start_time() ) );
      }
    }
  }//if single-spectrum / else multi-record
}//compare_roundtrip(...)


static void run_roundtrip_for_file( const string &filepath, const string &filename )
{
  SpecFile original;
  const bool loaded = original.load_file( filepath, ParserType::Auto, filename );
  REQUIRE_MESSAGE( loaded, "Failed to load " << filepath );
  REQUIRE_MESSAGE( original.num_measurements() >= 1, "No measurements in " << filepath );

  // Build sample and detector number sets for write()
  const set<int> &sample_nums = original.sample_numbers();
  const vector<int> &det_nums_vec = original.detector_numbers();
  const set<int> det_nums( det_nums_vec.begin(), det_nums_vec.end() );

  CHECK_MESSAGE( !sample_nums.empty(), "No sample numbers in " << filepath );
  CHECK_MESSAGE( !det_nums.empty(), "No detector numbers in " << filepath );

  const vector<FormatInfo> formats = get_formats();

  for( const FormatInfo &fmt : formats )
  {
    SUBCASE( fmt.name )
    {
      // For single-spectrum formats with multiple measurements, pre-sum into a single
      //  spectrum since some formats (e.g., URI) can only represent a limited number of spectra.
      const SpecFile *write_src = &original;
      SpecFile summed;
      set<int> write_sample_nums = sample_nums;
      set<int> write_det_nums = det_nums;

      if( fmt.is_single_spectrum && (original.num_measurements() > 1) )
      {
        auto sum_meas = original.sum_measurements( sample_nums, original.detector_names(), nullptr );
        if( !sum_meas )
        {
          CHECK_MESSAGE( false, fmt.name << ": failed to create summed measurement" );
          continue;
        }
        summed.add_measurement( sum_meas, true );
        write_src = &summed;
        write_sample_nums = summed.sample_numbers();
        const vector<int> &sdn = summed.detector_numbers();
        write_det_nums = set<int>( sdn.begin(), sdn.end() );
      }//if( single-spectrum format with multiple measurements )

      // Step 1: Write to stringstream
      stringstream ss( ios::in | ios::out | ios::binary );

      bool write_ok = false;
      try
      {
        write_src->write( ss, write_sample_nums, write_det_nums, fmt.format );
        write_ok = true;
      }
      catch( const exception &e )
      {
        CHECK_MESSAGE( false, fmt.name << ": write() threw: " << e.what() );
      }

      if( !write_ok )
        continue;

      const string data = ss.str();
      CHECK_MESSAGE( !data.empty(), fmt.name << ": write produced empty output" );
      if( data.empty() )
        continue;

      // Step 2: Re-parse from the written data
      istringstream iss( data, ios::binary );
      SpecFile reloaded;

      bool reload_ok = false;
      try
      {
        reload_ok = fmt.loader( reloaded, iss );
      }
      catch( const exception &e )
      {
        CHECK_MESSAGE( false, fmt.name << ": loader threw: " << e.what() );
      }

      CHECK_MESSAGE( reload_ok, fmt.name << ": failed to re-parse written data" );
      if( !reload_ok )
        continue;

      // Step 3: Compare
      compare_roundtrip( *write_src, reloaded, fmt );
    }//SUBCASE( fmt.name )
  }//for( each format )
}//run_roundtrip_for_file(...)


TEST_CASE( "Roundtrip Mn56_DetX_Shielded.n42" )
{
  const string indir = get_indir();
  REQUIRE_MESSAGE( !indir.empty(), "No --indir specified" );

  const string filepath = SpecUtils::append_path( indir, "spectra/Mn56_DetX_Shielded.n42" );
  REQUIRE_MESSAGE( SpecUtils::is_file( filepath ), "Test file not found: " << filepath );

  run_roundtrip_for_file( filepath, "Mn56_DetX_Shielded.n42" );
}


TEST_CASE( "Roundtrip passthrough.n42" )
{
  const string indir = get_indir();
  REQUIRE_MESSAGE( !indir.empty(), "No --indir specified" );

  // passthrough.n42 is in bindings/python/examples/ relative to the repo root.
  // indir points to unit_tests/test_data, so go up two levels.
  const string repo_root = SpecUtils::parent_path( SpecUtils::parent_path( indir ) );
  const string filepath = SpecUtils::append_path( repo_root,
    "bindings/python/examples/passthrough.n42" );

  REQUIRE_MESSAGE( SpecUtils::is_file( filepath ), "Test file not found: " << filepath );

  run_roundtrip_for_file( filepath, "passthrough.n42" );
}


/** A SpecFile that keeps the sample numbers in the file, like InterSpec does for files it wrote. */
class KeepSampleNumbersSpecFile : public SpecFile
{
public:
  virtual void cleanup_after_load( const unsigned int flags = StandardCleanup ) override
  {
    SpecFile::cleanup_after_load( flags | SpecFile::DontChangeOrReorderSamples );
  }
};//class KeepSampleNumbersSpecFile


TEST_CASE( "N42-2012 search-mode with leading background keeps sample numbers" )
{
  // Search-mode data whose first sample is a long background is written with positional
  //  <RadMeasurement> ids ("Background", "Survey<index>"), which GADRAS relies on; the
  //  <Spectrum> and <GrossCounts> ids, which the sample numbers are read from, must still give the
  //  real sample numbers.
  for( const int first_sample : {1, 5} )
  {
    CAPTURE( first_sample );

    auto cal = make_shared<EnergyCalibration>();
    cal->set_polynomial( 64, {0.0f, 3.0f}, {} );

    SpecFile spec;
    for( int index = 0; index < 11; ++index )
    {
      const float real_time = index ? 4.0f : 300.0f;
      auto m = make_shared<Measurement>();
      m->set_gamma_counts( make_shared<vector<float>>( 64, static_cast<float>(index + 1) ), 0.98f*real_time, real_time );
      m->set_neutron_counts( { static_cast<float>(index + 2) }, 0.98f*real_time );
      m->set_energy_calibration( cal );
      m->set_sample_number( first_sample + index );
      m->set_detector_name( "Aa1" );
      m->set_source_type( index ? SourceType::Foreground : SourceType::Background );
      m->set_start_time( SpecUtils::time_from_string( "2026-10-21T12:00:00" )
                         + chrono::seconds( index ? (296 + 4*index) : 0 ) );
      spec.add_measurement( m, false );
    }//for( loop over samples )
    spec.cleanup_after_load( SpecFile::DontChangeOrReorderSamples );
    REQUIRE( spec.passthrough() );

    stringstream strm;
    REQUIRE( spec.write_2012_N42( strm ) );
    const string xml = strm.str();

    // The RadMeasurement ids are positional; the Spectrum and GrossCounts ids have the sample number.
    CHECK( xml.find( "<RadMeasurement id=\"Background\"" ) != string::npos );
    for( int index = 0; index < 11; ++index )
    {
      const string sample = std::to_string( first_sample + index );
      if( index )
        CHECK( xml.find( "<RadMeasurement id=\"Survey" + std::to_string(index) + "\"" ) != string::npos );
      CHECK( xml.find( "id=\"Sample" + sample + "Det0Spectrum\"" ) != string::npos );
      CHECK( xml.find( "id=\"Sample" + sample + "Neutron" ) != string::npos );
    }
    CHECK( xml.find( "id=\"Survey1Det0Spectrum\"" ) == string::npos );

    // Keeping the file's sample numbers gives back the original numbers, with the same data.
    KeepSampleNumbersSpecFile kept;
    {
      istringstream input( xml );
      REQUIRE( kept.load_from_N42( input ) );
    }
    CHECK( kept.sample_numbers() == spec.sample_numbers() );

    // The standard cleanup numbers from 1, as it did before the Spectrum ids changed.
    SpecFile standard;
    {
      istringstream input( xml );
      REQUIRE( standard.load_from_N42( input ) );
    }
    REQUIRE( standard.sample_numbers().size() == 11 );
    CHECK( *standard.sample_numbers().begin() == 1 );
    CHECK( *standard.sample_numbers().rbegin() == 11 );

    for( int index = 0; index < 11; ++index )
    {
      CAPTURE( index );
      const int orig_sample = first_sample + index;
      const vector<shared_ptr<const Measurement>> orig = spec.sample_measurements( orig_sample );
      const vector<shared_ptr<const Measurement>> kept_meas = kept.sample_measurements( orig_sample );
      const vector<shared_ptr<const Measurement>> std_meas = standard.sample_measurements( index + 1 );
      REQUIRE( orig.size() == 1 );
      REQUIRE( !kept_meas.empty() );
      REQUIRE( !std_meas.empty() );

      double kept_gamma = 0.0, kept_neut = 0.0, std_gamma = 0.0, std_neut = 0.0;
      for( const auto &m : kept_meas )
      {
        kept_gamma += m->gamma_count_sum();
        kept_neut += m->neutron_counts_sum();
      }
      for( const auto &m : std_meas )
      {
        std_gamma += m->gamma_count_sum();
        std_neut += m->neutron_counts_sum();
      }

      CHECK( kept_gamma == doctest::Approx( orig[0]->gamma_count_sum() ) );
      CHECK( kept_neut == doctest::Approx( orig[0]->neutron_counts_sum() ) );
      CHECK( std_gamma == doctest::Approx( orig[0]->gamma_count_sum() ) );
      CHECK( std_neut == doctest::Approx( orig[0]->neutron_counts_sum() ) );
    }//for( loop over samples )
  }//for( const int first_sample : {1, 5} )
}//TEST_CASE( "N42-2012 search-mode with leading background keeps sample numbers" )


TEST_CASE( "IEC declarations are bounded and match retained channel data" )
{
  const auto make_iec_test_input = []( const string &declaration, const size_t count,
                                       const size_t first_channel = 0 ) {
    ostringstream out;
    out << "A004 SYSTEM  SUBSYS  00000000000000\n"
        << "A004 1 1 " << declaration << "\n"
        << "A004 01/01/24 00:00:00 01/01/24 00:00:01\n"
        << "A004 0 1 0 0\n"
        << "A004 1 0 0 0 0.5\n";

    for( size_t offset = 0; offset < count; offset += 5 )
    {
      out << "A004 " << (first_channel + offset);
      const size_t row_count = std::min(size_t(5), count - offset);
      for( size_t i = 0; i < row_count; ++i )
        out << " 1";
      out << "\n";
    }
    return out.str();
  };

  for( const string &declaration : {"9999999", "131073", "64.5", "nan"} )
  {
    SpecFile file;
    istringstream input( make_iec_test_input(declaration, 64) );
    CHECK_FALSE( file.load_from_spectraline_iec(input) );
  }

  // A file that declares more channels than it carries is accepted as a truncated
  // spectrum: the retained counts still start at channel 0 and are contiguous, so
  // they line up with the energy calibration.  The shortfall is reported.
  {
    SpecFile file;
    istringstream input( make_iec_test_input("128", 65) );
    CHECK( file.load_from_spectraline_iec(input) );
    REQUIRE( file.measurements().size() == 1 );
    const auto meas = file.measurements().front();
    CHECK( meas->num_gamma_channels() == 65 );
    bool noted_truncation = false;
    for( const string &warning : meas->parse_warnings() )
      noted_truncation |= (warning.find("truncated") != string::npos);
    CHECK( noted_truncation );
  }

  // Channel data that does not begin at channel 0 is rejected - accepting it would
  // shift every count against the record-4 energy polynomial.
  {
    SpecFile file;
    istringstream input( make_iec_test_input("128", 125, 5) );
    CHECK_FALSE( file.load_from_spectraline_iec(input) );
  }
  {
    SpecFile file;
    istringstream input( make_iec_test_input("64", 64) );
    CHECK( file.load_from_spectraline_iec(input) );
    REQUIRE( file.measurements().size() == 1 );
    CHECK( file.measurements().front()->num_gamma_channels() == 64 );
  }
  {
    SpecFile file;
    const size_t maximum = EnergyCalibration::sm_max_channels;
    istringstream input( make_iec_test_input(std::to_string(maximum), maximum) );
    CHECK( file.load_from_spectraline_iec(input) );
    REQUIRE( file.measurements().size() == 1 );
    CHECK( file.measurements().front()->num_gamma_channels() == maximum );
  }
}


TEST_CASE( "PHD #g_Energy calibration does not depend on block order" )
{
  // IMS 2.0 doesnt fix the order of the data blocks; e.g., CALIBPHD files have been seen with
  //  #g_Energy before #g_Spectrum, which used to lose the #g_Energy calibration.
  const string energy_block = "#g_Energy\n"
                              "55.0     100.0    0.0\n"
                              "205.0    400.0    0.0\n"
                              "305.0    600.0    0.0\n"
                              "405.0    800.0    0.0\n"
                              "505.0    1000.0   0.0\n";
  string spectrum_block = "#g_Spectrum\n1024  512\n";
  for( size_t channel = 1; channel <= 1024; channel += 5 )
  {
    spectrum_block += std::to_string(channel);
    for( size_t i = 0; (i < 5) && ((channel + i) <= 1024); ++i )
      spectrum_block += " " + std::to_string( (channel + i) % 7 );
    spectrum_block += "\n";
  }

  const string header = "BEGIN IMS2.0\nDATA_TYPE SAMPLEPHD\n"
                        "#Acquisition\n2026/08/31 17:27:22   100.0      90.0\n";

  for( const bool energy_first : {true, false} )
  {
    CAPTURE( energy_first );

    const string contents = header
                            + (energy_first ? (energy_block + spectrum_block) : (spectrum_block + energy_block))
                            + "STOP\n";
    SpecFile file;
    istringstream input( contents );
    REQUIRE( file.load_from_phd(input) );
    REQUIRE( file.measurements().size() == 1 );

    const shared_ptr<const Measurement> meas = file.measurements().front();
    CHECK( meas->num_gamma_channels() == 1024 );
    CHECK( meas->real_time() == doctest::Approx(100.0f) );
    CHECK( meas->live_time() == doctest::Approx(90.0f) );
    CHECK( meas->parse_warnings().empty() );

    // The #g_Spectrum block alone would give E = 0.5*channel; #g_Energy gives E = 5 + 0.5*channel
    const shared_ptr<const EnergyCalibration> cal = meas->energy_calibration();
    REQUIRE( cal );
    REQUIRE( cal->type() == EnergyCalType::Polynomial );
    REQUIRE( cal->coefficients().size() >= 2 );
    CHECK( cal->coefficients()[0] == doctest::Approx(5.0f).epsilon(1.0E-3) );
    CHECK( cal->coefficients()[1] == doctest::Approx(0.5f).epsilon(1.0E-4) );
  }
}//TEST_CASE( "PHD #g_Energy calibration does not depend on block order" )


TEST_CASE( "N42-2006 detector descriptions remain XML text" )
{
  const string indir = get_indir();
  REQUIRE_MESSAGE( !indir.empty(), "No --indir specified" );
  const string repo_root = SpecUtils::parent_path( SpecUtils::parent_path(indir) );
  const string path = SpecUtils::append_path(repo_root, "bindings/python/examples/passthrough.n42");
  ifstream input_file( path, ios::binary );
  REQUIRE( input_file.good() );
  string input( (istreambuf_iterator<char>(input_file)), istreambuf_iterator<char>() );

  const string original = "<DetectorType>HPGe 50%</DetectorType>";
  const string replacement =
      "<DetectorType>safe&lt;/DetectorType&gt;&lt;ChannelData&gt;injected"
      "&lt;/ChannelData&gt;&lt;DetectorType&gt;</DetectorType>";
  const size_t position = input.find(original);
  REQUIRE( position != string::npos );
  input.replace(position, original.size(), replacement);

  SpecFile file;
  istringstream input_stream(input);
  REQUIRE( file.load_from_N42(input_stream) );
  ostringstream output;
  REQUIRE( file.write_2006_N42(output) );
  const string xml = output.str();
  CHECK( xml.find("safe&lt;/DetectorType&gt;&lt;ChannelData&gt;injected") != string::npos );
  CHECK( xml.find("<DetectorType>safe</DetectorType><ChannelData>injected") == string::npos );
}


template<typename T>
static void write_cam_test_value( vector<byte_type> &data, const size_t offset, const T value )
{
  REQUIRE( offset + sizeof(T) <= data.size() );
  std::memcpy( data.data() + offset, &value, sizeof(T) );
}


static vector<byte_type> make_cam_geometry_security_test_input(
    const uint16_t entry_size, const uint16_t record_size = 64, const uint16_t records = 1 )
{
  const size_t block_pos = 0x800;
  const size_t data_size = block_pos + 0x30 + static_cast<size_t>(record_size) * records;
  vector<byte_type> data( std::max(size_t(0x600), data_size), 0 );

  write_cam_test_value<uint32_t>( data, 0x70,
      static_cast<uint32_t>(CAMInputOutput::CAMIO::CAMBlock::GEOM) );
  write_cam_test_value<uint32_t>( data, 0x70 + 0x0a, static_cast<uint32_t>(block_pos) );
  write_cam_test_value<uint16_t>( data, block_pos + 0x04, 0x0700 );
  write_cam_test_value<uint16_t>( data, block_pos + 0x10, 0x0030 );
  write_cam_test_value<uint16_t>( data, block_pos + 0x1e, records );
  write_cam_test_value<uint16_t>( data, block_pos + 0x20, record_size );
  write_cam_test_value<uint16_t>( data, block_pos + 0x28, 0 );
  write_cam_test_value<uint16_t>( data, block_pos + 0x2a, entry_size );
  data[block_pos + 0x30] = 1;
  return data;
}


TEST_CASE( "CAM geometry rejects non-advancing and undersized entries" )
{
  for( const uint16_t entry_size : {uint16_t(0), uint16_t(12)} )
  {
    CAMInputOutput::CAMIO reader;
    reader.ReadFile( make_cam_geometry_security_test_input(entry_size) );
    CHECK_THROWS( reader.GetEfficiencyPoints() );
  }

  CAMInputOutput::CAMIO excessive_reader;
  const uint16_t entry_size = 13;
  const uint16_t record_size = numeric_limits<uint16_t>::max();
  const uint16_t records = 27;
  auto excessive_input = make_cam_geometry_security_test_input(entry_size, record_size, records);
  const size_t first_record = 0x800 + 0x30;
  for( size_t record = 0; record < records; ++record )
  {
    const size_t start = first_record + record * static_cast<size_t>(record_size);
    const size_t end = start + record_size;
    for( size_t location = start; location + entry_size <= end; location += entry_size )
      excessive_input[location] = static_cast<byte_type>(record + 1);
  }
  excessive_reader.ReadFile( excessive_input );
  CHECK_THROWS( excessive_reader.GetEfficiencyPoints() );
  CHECK_THROWS( excessive_reader.GetEfficiencyPoints() );
}


TEST_CASE( "CAM energy calibration is clamped to the four ENGCAL coefficients" )
{
  // ENGCAL is four floats at offset 0x32E of the ACQP parameter section, and the fields that
  //  follow start immediately after, so an unclamped write corrupts them.  Ten coefficients, not
  //  six: 0x32E + 6*4 == 0x346, so the SEVENTH is the first to land on the "keV" units string -
  //  six only writes into the eight bytes between ENGCAL and it.
  const vector<float> four_coefs = { 1.0f, 3.0f, 0.001f, 0.0f };
  vector<float> ten_coefs = four_coefs;
  while( ten_coefs.size() < 10 )
    ten_coefs.push_back( 9.0f );

  const auto write_file = []( const vector<float> &coefs ) -> vector<byte_type> {
    CAMInputOutput::CAMIO writer;
    writer.AddEnergyCalibration( coefs );
    writer.AddSpectrum( vector<uint32_t>( 128, 5 ) );
    return writer.CreateCAMFile();
  };

  const vector<byte_type> baseline = write_file( four_coefs );
  const vector<byte_type> excessive = write_file( ten_coefs );

  // Deliberately NOT asserting on the coefficients that come back: GetEnergyCalibration() only
  //  ever reads the four floats at 0x32E, which the overflow never touches, so such a check
  //  passes with the bug present.
  const auto count_occurrences = []( const vector<byte_type> &data, const char * const text ) {
    const size_t len = strlen( text );
    size_t count = 0;
    for( size_t i = 0; (i + len) <= data.size(); ++i )
      count += (memcmp( data.data() + i, text, len ) == 0);
    return count;
  };

  // The "keV" units string survives - it goes to zero occurrences with the clamp lifted.
  CHECK( count_occurrences( baseline, "keV" ) == 1 );
  CHECK( count_occurrences( excessive, "keV" ) == 1 );

  // ...as does the coefficient count word at 0x46C of the ACQP parameter section, which was
  //  written as the full input size rather than what actually fit.
  const auto acqp_count_word = []( const vector<byte_type> &data ) -> uint16_t {
    for( size_t i = 0; i < 28; ++i )
    {
      uint32_t block_id = 0, block_pos = 0;
      memcpy( &block_id, data.data() + 0x70 + i*0x30, sizeof(block_id) );
      if( block_id != static_cast<uint32_t>(CAMInputOutput::CAMIO::CAMBlock::ACQP) )
        continue;
      memcpy( &block_pos, data.data() + 0x70 + i*0x30 + 0x0a, sizeof(block_pos) );

      uint16_t head_size = 0, count = 0;
      memcpy( &head_size, data.data() + block_pos + 0x10, sizeof(head_size) );
      REQUIRE( (block_pos + head_size + 0x46C + 2) <= data.size() );
      memcpy( &count, data.data() + block_pos + head_size + 0x46C, sizeof(count) );
      return count;
    }
    return 0xFFFF;
  };

  CHECK( acqp_count_word( baseline ) == 4 );
  CHECK( acqp_count_word( excessive ) == 4 );

  // And the over-long input still produces a file that parses.
  CAMInputOutput::CAMIO reader;
  reader.ReadFile( excessive );
  CHECK( reader.GetEnergyCalibration().size() == 4 );  //literal: this is the format's contract
}


TEST_CASE( "CAM spectrum round-trips any number of channels" )
{
  // The SPEC block header declares channels rounded up to a power of two (at least 512), but
  //  only the actual channels used to be written, so reading overran the data; and the BITES
  //  byte was written as a word, clobbering the low byte of the ACQP channel count.
  for( const size_t nchannel : {size_t(1), size_t(100), size_t(256), size_t(300), size_t(511),
                                size_t(512), size_t(600), size_t(1000), size_t(5000), size_t(16384), size_t(40000), size_t(65535)} )
  {
    CAPTURE( nchannel );

    vector<uint32_t> counts( nchannel );
    for( size_t i = 0; i < nchannel; ++i )
      counts[i] = static_cast<uint32_t>( i + 1 );

    CAMInputOutput::CAMIO writer;
    writer.AddEnergyCalibration( {0.0f, 3.0f} );
    writer.AddSpectrum( counts );
    const vector<byte_type> data = writer.CreateCAMFile();

    CAMInputOutput::CAMIO reader;
    reader.ReadFile( data );
    CHECK( reader.GetNumChannelsFromAcqp() == nchannel );
    REQUIRE_NOTHROW( reader.GetSpectrum() );
    CHECK( reader.GetSpectrum() == counts );
  }

  // The SPEC header stores the channel count as a uint16
  CAMInputOutput::CAMIO writer;
  CHECK_THROWS( writer.AddSpectrum( vector<uint32_t>( 65536, 1 ) ) );

  // Files SpecUtils wrote before 20261005 have the low byte of the ACQP channel count zeroed;
  //  emulate one, and make sure the (non-zero) channels past that count arent trimmed off.
  CAMInputOutput::CAMIO old_writer;
  old_writer.AddSpectrum( vector<uint32_t>( 1000, 7 ) );
  vector<byte_type> old_file = old_writer.CreateCAMFile();
  for( size_t i = 0; i < 28; ++i )
  {
    uint32_t block_id = 0, block_pos = 0;
    memcpy( &block_id, old_file.data() + 0x70 + i*0x30, sizeof(block_id) );
    if( block_id != static_cast<uint32_t>(CAMInputOutput::CAMIO::CAMBlock::ACQP) )
      continue;
    memcpy( &block_pos, old_file.data() + 0x70 + i*0x30 + 0x0a, sizeof(block_pos) );
    uint16_t head_size = 0;
    memcpy( &head_size, old_file.data() + block_pos + 0x10, sizeof(head_size) );
    old_file[block_pos + head_size + 0x89] = 0;  // 1000 -> 768
    break;
  }
  CAMInputOutput::CAMIO old_reader;
  old_reader.ReadFile( old_file );
  REQUIRE( old_reader.GetNumChannelsFromAcqp() == 768 );
  const vector<uint32_t> &old_spectrum = old_reader.GetSpectrum();
  CHECK( old_spectrum.size() == 1024 );  //Not trimmed to 768, so we get the padding too
  CHECK( vector<uint32_t>( begin(old_spectrum), begin(old_spectrum) + 1000 ) == vector<uint32_t>( 1000, 7 ) );
}//TEST_CASE( "CAM spectrum round-trips any number of channels" )


TEST_CASE( "CAM block directory entries past the 28th are read" )
{
  // The block directory (0x70 up to the first block at 0x800) holds 40 entries; Genie files have
  //  been seen with 30, with the SPEC block as the 30th - which used to be missed, as only the
  //  first 28 entries were read.  So move the SPEC entry to later slots, and make sure its found.
  vector<uint32_t> counts( 1024 );
  for( size_t i = 0; i < counts.size(); ++i )
    counts[i] = static_cast<uint32_t>( i % 17 );

  CAMInputOutput::CAMIO writer;
  writer.AddEnergyCalibration( {0.0f, 3.0f} );
  writer.AddRealTime( 100.0f );
  writer.AddLiveTime( 99.0f );
  writer.AddSpectrum( counts );
  const vector<byte_type> data = writer.CreateCAMFile();

  const uint32_t spec_id = static_cast<uint32_t>( CAMInputOutput::CAMIO::CAMBlock::SPEC );
  size_t spec_slot = 40;
  for( size_t i = 0; (spec_slot == 40) && (i < 28); ++i )
  {
    uint32_t block_id = 0;
    memcpy( &block_id, data.data() + 0x70 + i*0x30, sizeof(block_id) );
    if( block_id == spec_id )
      spec_slot = i;
  }
  REQUIRE( spec_slot < 28 );

  for( const size_t new_slot : {size_t(29), size_t(39)} )
  {
    CAPTURE( new_slot );

    vector<byte_type> moved = data;
    uint32_t block_id = 0;
    memcpy( &block_id, moved.data() + 0x70 + new_slot*0x30, sizeof(block_id) );
    REQUIRE( block_id == 0 );  //The writer only uses the first 28 entries

    std::copy( begin(data) + 0x70 + spec_slot*0x30, begin(data) + 0x70 + (spec_slot + 1)*0x30,
               begin(moved) + 0x70 + new_slot*0x30 );
    std::fill( begin(moved) + 0x70 + spec_slot*0x30, begin(moved) + 0x70 + (spec_slot + 1)*0x30, byte_type(0) );

    CAMInputOutput::CAMIO reader;
    reader.ReadFile( moved );
    REQUIRE_NOTHROW( reader.GetSpectrum() );
    CHECK( reader.GetSpectrum() == counts );

    SpecFile spec;
    const string str( begin(moved), end(moved) );
    std::istringstream strm( str );
    REQUIRE( spec.load_from_cnf( strm ) );
    REQUIRE( spec.num_measurements() == 1 );
    CHECK( spec.measurements()[0]->num_gamma_channels() == counts.size() );
  }
}//TEST_CASE( "CAM block directory entries past the 28th are read" )


TEST_CASE( "CNF text in Windows-1252 is read as UTF-8" )
{
  // Genie 2000 on a Spanish system writes "Fondo bote vacío" as Windows-1252 bytes
  const auto title_after_reading = []( const string &title ) -> string {
    CAMInputOutput::CAMIO writer;
    writer.AddEnergyCalibration( {0.0f, 3.0f} );
    writer.AddSampleTitle( title );
    writer.AddSpectrum( vector<uint32_t>( 1024, 1 ) );
    const vector<byte_type> data = writer.CreateCAMFile();

    SpecFile spec;
    const string str( begin(data), end(data) );
    std::istringstream strm( str );
    REQUIRE( spec.load_from_cnf( strm ) );
    REQUIRE( spec.num_measurements() == 1 );
    return spec.measurements()[0]->title();
  };

  CHECK( title_after_reading( "Fondo bote vac\xEDo" ) == "Fondo bote vac\xC3\xAD" "o" );

  // Text that is already UTF-8 (e.g., written by SpecUtils) is left as-is
  CHECK( title_after_reading( "Fondo bote vac\xC3\xAD" "o" ) == "Fondo bote vac\xC3\xAD" "o" );
  CHECK( title_after_reading( "Background" ) == "Background" );
}//TEST_CASE( "CNF text in Windows-1252 is read as UTF-8" )

#if( SpecUtils_ENABLE_URI_SPECTRA )
// Returns a minimal CNF holding `counts`, with `embedded_cnf` (if non-empty) ZIP-ed into an
//  EMBEDDED_FILE block, laid out like a Genie-written one.  If `corrupt_crc`, the CRC won't match.
static vector<byte_type> make_cnf_with_embedded( const vector<uint32_t> &counts,
                                                 const string &title,
                                                 const vector<byte_type> &embedded_cnf,
                                                 const bool corrupt_crc = false )
{
  CAMInputOutput::CAMIO writer;
  writer.AddEnergyCalibration( {0.0f, 3.0f} );
  writer.AddSampleTitle( title );
  writer.AddRealTime( 100.0f );
  writer.AddLiveTime( 99.0f );
  writer.AddSpectrum( counts );
  vector<byte_type> data = writer.CreateCAMFile();

  if( embedded_cnf.empty() )
    return data;

  // zlib-wrapped DEFLATE is raw DEFLATE with a 2 byte header and a 4 byte trailer
  vector<uint8_t> deflated;
  deflate_compress( embedded_cnf.data(), embedded_cnf.size(), deflated );
  REQUIRE( deflated.size() > 6 );
  const vector<uint8_t> raw( begin(deflated) + 2, end(deflated) - 4 );

  uint32_t crc = static_cast<uint32_t>( crc32( crc32(0L, Z_NULL, 0), embedded_cnf.data(),
                                               static_cast<uInt>(embedded_cnf.size()) ) );
  if( corrupt_crc )
    crc ^= 0x1;

  const auto put16 = []( vector<byte_type> &v, const uint16_t val ) {
    v.push_back( val & 0xFF ); v.push_back( (val >> 8) & 0xFF );
  };
  const auto put32 = [&put16]( vector<byte_type> &v, const uint32_t val ) {
    put16( v, val & 0xFFFF ); put16( v, (val >> 16) & 0xFFFF );
  };

  const string member_name = "bkg.CNF";
  vector<byte_type> zip;
  put32( zip, 0x04034b50 );                                 // local file header signature
  put16( zip, 20 );                                         // version needed
  put16( zip, 0 );                                          // flags
  put16( zip, 8 );                                          // method: DEFLATE
  put32( zip, 0 );                                          // mod time and date
  put32( zip, crc );
  put32( zip, static_cast<uint32_t>(raw.size()) );
  put32( zip, static_cast<uint32_t>(embedded_cnf.size()) );
  put16( zip, static_cast<uint16_t>(member_name.size()) );
  put16( zip, 0 );                                          // extra field length
  zip.insert( end(zip), begin(member_name), end(member_name) );
  zip.insert( end(zip), begin(raw), end(raw) );
  // (Genie writes a central directory here too, but the reader doesnt need it)

  const uint32_t header_size = 0x110;
  const string path = "C:\\GENIE2K\\CAMFILES\\" + member_name;
  vector<byte_type> block;
  put32( block, header_size );
  put32( block, static_cast<uint32_t>(header_size + zip.size()) );
  put32( block, static_cast<uint32_t>(CAMInputOutput::CAMIO::CAMBlock::EMBEDDED_FILE) );
  block.insert( end(block), begin(path), end(path) );
  block.resize( header_size, 0 );
  block.insert( end(block), begin(zip), end(zip) );

  // Genie puts blocks on 512 byte boundaries
  const uint32_t block_pos = static_cast<uint32_t>( 512 * ((data.size() + 511) / 512) );
  data.resize( block_pos, 0 );
  data.insert( end(data), begin(block), end(block) );

  // Register it in the first empty slot of the file header's block directory
  for( size_t i = 0; i < 28; ++i )
  {
    const size_t entry = 0x70 + i*0x30;
    uint32_t block_id = 0;
    memcpy( &block_id, data.data() + entry, sizeof(block_id) );
    if( block_id != 0 )
      continue;

    const uint32_t embedded_id = static_cast<uint32_t>(CAMInputOutput::CAMIO::CAMBlock::EMBEDDED_FILE);
    memcpy( data.data() + entry, &embedded_id, sizeof(embedded_id) );
    memcpy( data.data() + entry + 0x0a, &block_pos, sizeof(block_pos) );
    return data;
  }

  REQUIRE_MESSAGE( false, "No free CAM header slot" );
  return data;
}//make_cnf_with_embedded(...)


TEST_CASE( "CNF embedded background files" )
{
  const auto load = []( const vector<byte_type> &data, SpecFile &spec ) -> bool {
    const string str( begin(data), end(data) );
    std::istringstream strm( str );
    return spec.load_from_cnf( strm );
  };

  const vector<uint32_t> oldest_counts( 256, 1 ), middle_counts( 300, 2 ), outer_counts( 1024, 3 );
  const vector<byte_type> oldest = make_cnf_with_embedded( oldest_counts, "Oldest", {} );
  const vector<byte_type> middle = make_cnf_with_embedded( middle_counts, "Middle", oldest );

  SUBCASE( "Chain of embedded files is read" )
  {
    SpecFile spec;
    REQUIRE( load( make_cnf_with_embedded( outer_counts, "Outer", middle ), spec ) );
    REQUIRE( spec.num_measurements() == 3 );
    CHECK( spec.parse_warnings().empty() );

    const auto &meas = spec.measurements();
    CHECK( meas[0]->title() == "Outer" );
    CHECK( meas[0]->source_type() != SourceType::Background );
    CHECK( meas[0]->num_gamma_channels() == outer_counts.size() );

    CHECK( meas[1]->title() == "Middle" );
    CHECK( meas[1]->source_type() == SourceType::Background );
    CHECK( meas[1]->num_gamma_channels() == middle_counts.size() );
    CHECK( meas[1]->gamma_count_sum() == doctest::Approx( 2.0*middle_counts.size() ) );

    CHECK( meas[2]->title() == "Oldest" );
    CHECK( meas[2]->source_type() == SourceType::Background );
    CHECK( meas[2]->num_gamma_channels() == oldest_counts.size() );

    const set<int> samples( begin(spec.sample_numbers()), end(spec.sample_numbers()) );
    CHECK( samples == set<int>{1, 2, 3} );
  }

  SUBCASE( "Corrupt embedded file keeps the files already read" )
  {
    const vector<byte_type> bad_middle = make_cnf_with_embedded( middle_counts, "Middle", oldest, true );
    SpecFile spec;
    REQUIRE( load( make_cnf_with_embedded( outer_counts, "Outer", bad_middle ), spec ) );
    REQUIRE( spec.num_measurements() == 2 );
    CHECK( spec.measurements()[1]->title() == "Middle" );
    REQUIRE( spec.parse_warnings().size() == 1 );
    CHECK( spec.parse_warnings()[0].find( "CRC" ) != string::npos );
  }

  SUBCASE( "Deep nesting is capped" )
  {
    // Builds the chain 100 deep; the reader must stop at its limit, not overflow the stack
    vector<byte_type> chain = oldest;
    for( size_t i = 0; i < 100; ++i )
      chain = make_cnf_with_embedded( vector<uint32_t>( 64, 1 ), "Level", chain );

    SpecFile spec;
    REQUIRE( load( chain, spec ) );
    CHECK( spec.num_measurements() == 65 );  // the outer file, plus the 64 max embedded files
    REQUIRE( spec.parse_warnings().size() == 1 );
    CHECK( spec.parse_warnings()[0].find( "nested" ) != string::npos );
  }
}//TEST_CASE( "CNF embedded background files" )
#endif //SpecUtils_ENABLE_URI_SPECTRA
