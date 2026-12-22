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
#include <iomanip>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <vector>
#include <sstream>
#include <cmath>
#include <chrono>
#include <memory>
#include <random>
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
    SaveSpectrumAsType::Asc, "Asc",
    false, true, true, true, false, true, true, 0.001f,
    true, 1,
    []( SpecFile &sf, istream &is ) { return sf.load_from_asc( is ); }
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
       || fmt.format == SaveSpectrumAsType::Pcf
       || fmt.format == SaveSpectrumAsType::Asc )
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
            || fmt.format == SaveSpectrumAsType::Pcf
            || fmt.format == SaveSpectrumAsType::Asc)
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


TEST_CASE( "ASC write and read back" )
{
  // A background and two foreground samples, from two detectors with different calibrations,
  //  with neutrons and the file-level information the ASC DNDO block holds.
  SpecFile spec;
  spec.set_uuid( "01234567-89ab-cdef-0123-456789abcdef" );
  spec.set_inspection( "Primary" );
  spec.set_lane_number( 3 );
  spec.set_instrument_type( "PortalMonitor" );
  spec.set_manufacturer( "Acme" );
  spec.set_instrument_model( "RPM-9000" );
  spec.set_instrument_id( "SN1234" );
  spec.set_measurement_location_name( "Gate 3" );
  spec.set_remarks( { "Some remark", "ItemDescription: Truck", "CargoType: Bananas", "OccupancyNumber: 7" } );

  // The gains need more than the four significant figures GADRAS writes parameters with
  auto poly_cal = make_shared<EnergyCalibration>();
  poly_cal->set_polynomial( 1024, { -1.25f, 2.937713f, 1.2e-5f }, {} );
  auto frf_cal = make_shared<EnergyCalibration>();
  frf_cal->set_full_range_fraction( 1024, { 3.5f, 3001.237f, -10.5f, 1.25f, 0.5f }, {} );

  const vector<string> det_names = { "Aa1", "Ba1" };
  const SpecUtils::time_point_t start = SpecUtils::time_from_string( "2024-03-05T10:11:12.34" );
  for( int sample = 1; sample <= 3; ++sample )
  {
    for( size_t det = 0; det < det_names.size(); ++det )
    {
      const bool non_integer = ((sample == 3) && (det == 1));
      auto counts = make_shared<vector<float>>( 1024 );
      for( size_t i = 0; i < counts->size(); ++i )
      {
        (*counts)[i] = static_cast<float>( (7*i + 13*det + 101*sample) % 1000 );
        if( non_integer )  // e.g., background subtracted, so with some negative values
          (*counts)[i] = 0.123f*(*counts)[i] - 1.5f;
      }

      auto m = make_shared<Measurement>();
      m->set_gamma_counts( counts, 299.987f + sample, 300.0123f + sample );
      m->set_neutron_counts( { static_cast<float>( 10*(sample - 1) + det ) }, 299.987f + sample );
      m->set_energy_calibration( det ? frf_cal : poly_cal );
      m->set_sample_number( sample );
      m->set_detector_name( det_names[det] );
      m->set_source_type( (sample == 1) ? SourceType::Background : SourceType::Foreground );
      m->set_title( (sample == 1) ? string() : ("Survey " + std::to_string(sample)) );
      m->set_start_time( start + chrono::seconds( 300*(sample - 1) ) );
      m->set_remarks( { "Description: Inject run, test", "Source: Cs137,100uCi{26,10}" } );
      m->set_pcf_tag( (sample == 2) ? 'T' : '\0' );
      m->set_occupancy_status( (sample == 1) ? OccupancyStatus::NotOccupied : OccupancyStatus::Occupied );
      spec.add_measurement( m, false );
    }//for( loop over detectors )
  }//for( loop over samples )
  spec.cleanup_after_load( SpecFile::DontChangeOrReorderSamples );
  REQUIRE( spec.num_measurements() == 6 );

  stringstream strm;
  REQUIRE( spec.write_asc( strm ) );
  const string asc = strm.str();

  // The layout GADRAS writes
  CHECK( SpecUtils::istarts_with( asc, "  1024 ECAL " ) );
  CHECK( asc.find( "Primary                                ! DNDO%Inspection\r\n" ) != string::npos );
  CHECK( asc.find( "\r\n! Record # 1\r\nBackground Det=Aa1\r\nInject run, test\r\nCs137,100uCi{26,10}\r\n \r\n05-Mar-2024 10:11:12.34\r\n" ) != string::npos );
  CHECK( asc.find( "! Record # 6\r\nSurvey 3 Foreground Det=Ba1\r\n" ) != string::npos );
  CHECK( asc.find( "! Record # 7" ) == string::npos );

  SpecFile reread;
  {
    istringstream input( asc );
    REQUIRE( reread.load_from_asc( input ) );
  }

  CHECK( reread.uuid() == spec.uuid() );
  CHECK( reread.inspection() == "Primary" );
  CHECK( reread.lane_number() == 3 );
  CHECK( reread.instrument_type() == "PortalMonitor" );
  CHECK( reread.manufacturer() == "Acme" );
  CHECK( reread.instrument_model() == "RPM-9000" );
  CHECK( reread.instrument_id() == "SN1234" );
  CHECK( reread.measurement_location_name() == "Gate 3" );
  for( const string &remark : spec.remarks() )
  {
    CAPTURE( remark );
    CHECK( std::count( begin(reread.remarks()), end(reread.remarks()), remark ) == 1 );
  }

  REQUIRE( reread.num_measurements() == spec.num_measurements() );
  for( size_t i = 0; i < spec.num_measurements(); ++i )
  {
    CAPTURE( i );
    const shared_ptr<const Measurement> orig = spec.measurement_at_index( i );
    const shared_ptr<const Measurement> back = reread.measurement_at_index( i );

    // The source type is added to the title, if the title doesnt already indicate it
    CHECK( back->title() == (orig->title().empty() ? string("Background") : (orig->title() + " Foreground")) );
    CHECK( back->sample_number() == orig->sample_number() );
    CHECK( back->detector_name() == orig->detector_name() );
    CHECK( back->source_type() == orig->source_type() );
    CHECK( back->occupied() == orig->occupied() );
    CHECK( back->pcf_tag() == orig->pcf_tag() );
    // Values are written with enough digits to read back the same float, but some float parsing
    //  methods SpecUtils can be built with (i.e., boost) can be off by a bit in the last place.
    CHECK( back->live_time() == doctest::Approx( orig->live_time() ).epsilon( 2.5E-7 ) );
    CHECK( back->real_time() == doctest::Approx( orig->real_time() ).epsilon( 2.5E-7 ) );
    CHECK( back->start_time() == orig->start_time() );
    CHECK( back->contained_neutron() );
    CHECK( back->neutron_counts_sum() == orig->neutron_counts_sum() );
    CHECK( back->remarks() == orig->remarks() );

    // Counts read back to float precision, including the non-integer spectrum
    REQUIRE( back->gamma_counts() );
    const vector<float> &orig_counts = *orig->gamma_counts();
    const vector<float> &back_counts = *back->gamma_counts();
    REQUIRE( back_counts.size() == orig_counts.size() );
    double max_rel_diff = 0.0;
    for( size_t channel = 0; channel < orig_counts.size(); ++channel )
    {
      const double diff = fabs( double(orig_counts[channel]) - back_counts[channel] );
      max_rel_diff = std::max( max_rel_diff, diff / std::max( 1.0, fabs( double(orig_counts[channel]) ) ) );
    }
    CHECK( max_rel_diff < 2.5E-7 );

    // Polynomial calibrations are written as full range fraction coefficients
    const shared_ptr<const vector<float>> orig_energies = orig->channel_energies();
    const shared_ptr<const vector<float>> back_energies = back->channel_energies();
    REQUIRE( orig_energies );
    REQUIRE( back_energies );
    REQUIRE( orig_energies->size() == back_energies->size() );
    double max_energy_diff = 0.0;
    for( size_t channel = 0; channel < orig_energies->size(); ++channel )
      max_energy_diff = std::max( max_energy_diff, fabs( double((*orig_energies)[channel]) - (*back_energies)[channel] ) );
    CHECK( max_energy_diff < 0.01 );
  }//for( loop over measurements )

  // Writing what was read back in gives the same file; except, as above, the last digit of
  //  floating point values may differ for some float parsing methods (which can then change
  //  where lines wrap), so we compare word by word.
  stringstream rewritten;
  REQUIRE( reread.write_asc( rewritten ) );
  if( rewritten.str() != asc )
  {
    vector<string> orig_words, rewritten_words;
    SpecUtils::split( orig_words, asc, " \r\n" );
    SpecUtils::split( rewritten_words, rewritten.str(), " \r\n" );
    REQUIRE( orig_words.size() == rewritten_words.size() );
    for( size_t i = 0; i < orig_words.size(); ++i )
    {
      if( orig_words[i] == rewritten_words[i] )
        continue;

      CAPTURE( orig_words[i] );
      CAPTURE( rewritten_words[i] );
      float orig_val = 0.0f, rewritten_val = 0.0f;
      REQUIRE( SpecUtils::parse_float( orig_words[i].c_str(), orig_words[i].size(), orig_val ) );
      REQUIRE( SpecUtils::parse_float( rewritten_words[i].c_str(), rewritten_words[i].size(), rewritten_val ) );
      CHECK( rewritten_val == doctest::Approx( orig_val ).epsilon( 2.5E-7 ) );
    }//for( loop over words )
  }//if( rewritten file isnt identical )
}//TEST_CASE( "ASC write and read back" )


TEST_CASE( "ASC record parameters are interpreted like GADRAS" )
{
  // The ten values after the timing line are half-life, molecular weight, count multiplier,
  //  five full range fraction energy calibration coefficients, occupancy, and neutron counts.
  const string asc = "     8 ECAL 0.00 3000.00 0.00 0.00 0.00\r\n"
                     "! Record # 1\r\n"
                     "Foreground Det: Aa1\r\n"
                     "Some description\r\n"
                     "Cs137,1uCi\r\n"
                     "K\r\n"
                     "01-Feb-2020 01:02:03.45\r\n"
                     "10.00 12.00 8\r\n"
                     "0 0 2.000E+00 1.000E+00 1.500E+03 0 0 0 1.000E+00 4.200E+01\r\n"
                     "1 2 3 4 5 6 7 8\r\n"
                     "! Record # 2\r\n"
                     "Background Det: Aa1\r\n"
                     " \r\n"
                     " \r\n"
                     " \r\n"
                     "\r\n"
                     "20.00 20.00 8\r\n"
                     "0 0 0 0 0 0 0 0 -1.000E+00 0\r\n"
                     "1 1 1 1 1 1 1 1\r\n";

  SpecFile spec;
  istringstream input( asc );
  REQUIRE( spec.load_from_asc( input ) );
  REQUIRE( spec.num_measurements() == 2 );

  // Records stay in file order
  const shared_ptr<const Measurement> fore = spec.measurement_at_index( 0 );
  const shared_ptr<const Measurement> back = spec.measurement_at_index( 1 );

  CHECK( fore->title() == "Foreground" );
  CHECK( fore->detector_name() == "Aa1" );
  CHECK( fore->source_type() == SourceType::Foreground );
  CHECK( fore->sample_number() == 1 );
  CHECK( fore->pcf_tag() == 'K' );
  CHECK( fore->remarks() == vector<string>{ "Description: Some description", "Source: Cs137,1uCi" } );
  CHECK( fore->start_time() == SpecUtils::time_from_string( "2020-02-01T01:02:03.45" ) );
  CHECK( fore->live_time() == 10.0f );
  CHECK( fore->real_time() == 12.0f );
  CHECK( fore->gamma_count_sum() == doctest::Approx( 72.0 ) );  // multiplied by two
  CHECK( fore->occupied() == OccupancyStatus::Occupied );
  CHECK( fore->contained_neutron() );
  CHECK( fore->neutron_counts_sum() == doctest::Approx( 42.0 ) );
  REQUIRE( fore->channel_energies() );
  CHECK( fore->channel_energies()->back() == doctest::Approx( 1501.0 ) );  // records calibration

  CHECK( back->title() == "Background" );
  CHECK( back->source_type() == SourceType::Background );
  CHECK( back->sample_number() == 2 );
  CHECK( back->pcf_tag() == '\0' );
  CHECK( back->remarks().empty() );
  CHECK( SpecUtils::is_special( back->start_time() ) );
  CHECK( back->gamma_count_sum() == doctest::Approx( 8.0 ) );
  CHECK( back->occupied() == OccupancyStatus::NotOccupied );
  CHECK( back->contained_neutron() );
  CHECK( back->neutron_counts_sum() == 0.0 );
  REQUIRE( back->channel_energies() );
  CHECK( back->channel_energies()->back() == doctest::Approx( 3000.0 ) );  // ECAL header calibration

  // GADRAS style detector names ("Det=Aa1"), a comma separated timing line (GADRAS accepts these),
  //  and values left after the counts, which GADRAS ignores.
  const string gadras_titles = "8\r\n"
                               "! Record # 1\r\n"
                               "Survey 1 Det=Ab2 Foreground @250cm\r\n"
                               " \r\n \r\n \r\n\r\n"
                               "10.00, 12.00, 8\r\n"
                               "0 0 0 0 0 0 0 0 0 0\r\n"
                               "1 2 3 4 5 6 7 8 9 10\r\n";
  SpecFile titles;
  istringstream titles_input( gadras_titles );
  REQUIRE( titles.load_from_asc( titles_input ) );
  REQUIRE( titles.num_measurements() == 1 );
  const shared_ptr<const Measurement> survey = titles.measurement_at_index( 0 );
  CHECK( survey->detector_name() == "Ab2" );
  CHECK( survey->title() == "Survey 1 Foreground @250cm" );
  CHECK( survey->source_type() == SourceType::Foreground );
  CHECK( survey->live_time() == 10.0f );
  CHECK( survey->gamma_count_sum() == doctest::Approx( 36.0 ) );
  CHECK( survey->parse_warnings().size() == 1 );
}//TEST_CASE( "ASC record parameters are interpreted like GADRAS" )


TEST_CASE( "ASC titles keep the source type and detector name" )
{
  auto cal = make_shared<EnergyCalibration>();
  cal->set_full_range_fraction( 64, { 0.0f, 3000.0f }, {} );

  SpecFile spec;
  const vector<pair<string,SourceType>> titles = {
    { string( 140, 'x' ), SourceType::Background },                  // source type survives truncation
    { "Recalibrated item", SourceType::Foreground },                 // "Calib" wins when read back
    { "Cs137 Det: 7", SourceType::Foreground },                      // detector name is replaced
    { string( 110, 'z' ) + " Background", SourceType::Background }   // source word isnt cut off
  };
  for( size_t i = 0; i < titles.size(); ++i )
  {
    auto m = make_shared<Measurement>();
    m->set_gamma_counts( make_shared<vector<float>>( 64, 1.0f ), 1.0f, 1.0f );
    m->set_energy_calibration( cal );
    m->set_title( titles[i].first );
    m->set_source_type( titles[i].second );
    m->set_detector_name( "Det " + std::to_string(i) );
    m->set_sample_number( 1 );
    spec.add_measurement( m, false );
  }
  spec.cleanup_after_load( SpecFile::DontChangeOrReorderSamples );

  stringstream strm;
  REQUIRE( spec.write_asc( strm ) );

  // GADRAS only sees "Det=" in the first 64 characters, so it goes first for long titles
  const string asc = strm.str();
  CHECK( asc.find( "\r\nDet=Det_0 xxxx" ) != string::npos );
  CHECK( asc.find( "\r\nCs137 Foreground Det=Det_2\r\n" ) != string::npos );

  SpecFile reread;
  REQUIRE( reread.load_from_asc( strm ) );
  REQUIRE( reread.num_measurements() == 4 );

  const shared_ptr<const Measurement> first = reread.measurement_at_index( 0 );
  CHECK( first->source_type() == SourceType::Background );
  CHECK( first->detector_name() == "Det_0" );
  CHECK( SpecUtils::starts_with( first->title(), "xxxx" ) );
  CHECK( first->title().size() < 128 );

  CHECK( reread.measurement_at_index( 1 )->title() == "Recalibrated item" );
  CHECK( reread.measurement_at_index( 1 )->source_type() == SourceType::Calibration );

  CHECK( reread.measurement_at_index( 2 )->title() == "Cs137 Foreground" );
  CHECK( reread.measurement_at_index( 2 )->detector_name() == "Det_2" );

  const shared_ptr<const Measurement> last = reread.measurement_at_index( 3 );
  CHECK( last->source_type() == SourceType::Background );
  CHECK( last->detector_name() == "Det_3" );
  CHECK( SpecUtils::istarts_with( last->title(), "zzzz" ) );
}//TEST_CASE( "ASC titles keep the source type and detector name" )


TEST_CASE( "ASC records keep their samples" )
{
  const auto make_asc = []( const vector<pair<string,string>> &title_dates ) -> string {
    string asc = "8\r\n";
    for( size_t i = 0; i < title_dates.size(); ++i )
      asc += "! Record # " + std::to_string(i + 1) + "\r\n" + title_dates[i].first + "\r\n \r\n \r\n \r\n"
             + title_dates[i].second + "\r\n1.00 1.00 8\r\n0 0 0 0 0 0 0 0 0 0\r\n1 1 1 1 1 1 1 1\r\n";
    return asc;
  };

  const auto load = []( const string &asc ) -> vector<pair<int,string>> {
    SpecFile spec;
    istringstream input( asc );
    REQUIRE( spec.load_from_asc( input ) );
    vector<pair<int,string>> samples_dets;
    for( const auto &m : spec.measurements() )
      samples_dets.emplace_back( m->sample_number(), m->detector_name() + ":" + m->title() );
    return samples_dets;
  };

  // GADRAS inject style: the background record doesnt name a detector
  CHECK( load( make_asc( { {"Background", ""}, {"Foreground Det=Aa1", ""} } ) )
         == vector<pair<int,string>>{ {1, "Aa1:Background"}, {2, "Aa1:Foreground"} } );

  CHECK( load( make_asc( { {"Background", ""}, {"Foreground Det=Aa1", ""}, {"Foreground Det=Ba1", ""} } ) )
         == vector<pair<int,string>>{ {1, ":Background"}, {2, "Aa1:Foreground"}, {2, "Ba1:Foreground"} } );

  // Detectors of a sample with different start times stay in their sample, ordered by detector
  CHECK( load( make_asc( { {"Foreground Det=Ba1", "01-Feb-2020 01:00:05.00"},
                           {"Foreground Det=Aa1", "01-Feb-2020 01:00:06.00"},
                           {"Background Det=Ba1", "01-Feb-2020 00:00:00.00"},
                           {"Background Det=Aa1", "01-Feb-2020 00:00:01.00"} } ) )
         == vector<pair<int,string>>{ {1, "Aa1:Foreground"}, {1, "Ba1:Foreground"},
                                      {2, "Aa1:Background"}, {2, "Ba1:Background"} } );

  // Neutron counts of a measurement without gamma data go into its samples gamma record
  auto cal = make_shared<EnergyCalibration>();
  cal->set_full_range_fraction( 64, { 0.0f, 3000.0f }, {} );
  auto gamma = make_shared<Measurement>();
  gamma->set_gamma_counts( make_shared<vector<float>>( 64, 1.0f ), 1.0f, 1.0f );
  gamma->set_energy_calibration( cal );
  gamma->set_detector_name( "Aa1" );
  auto neutron = make_shared<Measurement>();
  neutron->set_neutron_counts( { 123.0f }, 1.0f );
  neutron->set_detector_name( "Aa1N" );

  SpecFile spec;
  spec.add_measurement( gamma, false );
  spec.add_measurement( neutron, false );
  spec.cleanup_after_load( SpecFile::DontChangeOrReorderSamples );

  stringstream strm;
  REQUIRE( spec.write_asc( strm ) );
  SpecFile reread;
  REQUIRE( reread.load_from_asc( strm ) );
  REQUIRE( reread.num_measurements() == 1 );
  CHECK( reread.measurement_at_index( 0 )->contained_neutron() );
  CHECK( reread.measurement_at_index( 0 )->neutron_counts_sum() == doctest::Approx( 123.0 ) );
}//TEST_CASE( "ASC records keep their samples" )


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


TEST_CASE( "IEC record 1 with an over-long identification" )
{
  // A Canberra IEC 1455 export had a 10 character detector name, pushing the ADC, segment, and
  //  digital offset fields two characters past their fixed columns.
  ostringstream out;
  out << "A004        Scionix2x2   1   1     0\r\n"
      << "A004    298.330000    300.000000  1024\r\n"
      << "A00413/02/15 10:41:39 13/02/15 10:41:39\r\n"
      << "A004           -10        1.4959      6.4e-005             0\r\n"
      << "A004\r\n";
  for( size_t channel = 0; channel < 1024; channel += 5 )
    out << "A004" << std::setw(6) << channel << "         1         2         3         4         5\r\n";

  SpecFile file;
  istringstream input( out.str() );
  REQUIRE( file.load_from_spectraline_iec( input ) );
  REQUIRE( file.num_measurements() == 1 );
  const shared_ptr<const Measurement> meas = file.measurements()[0];
  CHECK( file.instrument_id() == "Scionix2x2" );
  CHECK( file.instrument_model().empty() );
  CHECK( file.manufacturer().empty() );  // IEC 1455 is a generic format, so no manufacturer is assumed
  CHECK( meas->title() == "Scionix2x2" );
  CHECK( meas->parse_warnings().empty() );  // the digital offset is zero
  CHECK( std::count( begin(meas->remarks()), end(meas->remarks()), string("ADC number: 1") ) == 1 );
  CHECK( meas->num_gamma_channels() == 1024 );
  CHECK( meas->live_time() == doctest::Approx(298.33f) );
}//TEST_CASE( "IEC record 1 with an over-long identification" )


TEST_CASE( "ARAM energy calibration from the gamma peaks header" )
{
  // Without a <Calibration> block, the calibration is fit to the "gamma peaks" line's
  //  (channel, ?, energy, area, FWHM%) groups; here E = 5 + 4.8*channel.
  string channels;
  for( int i = 0; i < 1024; ++i )
    channels += " " + std::to_string( 10 + (i % 7) );

  const string event = "<event monitor_type=\"ARAM\" start_iso8601=\"2015-09-30T16:53:41.286Z\">\n"
    "<detectors><gamma type=\"mca\"><sample><channels size=\"1024\" realtime=\"22418\" livetime=\"21675\">"
    + channels + "</channels></sample></gamma></detectors>\n</event>\n";
  const string header = "20150930  09:24:12\nDON  Version 2.7.2\n"
    "gamma peaks 100.0 293.0 485.0 1000.0 8.0  300.0 879.0 1445.0 500.0 6.0  500.0 1466.0 2405.0 100.0 5.0\n";

  const auto calibration = []( const string &contents ) -> vector<float> {
    SpecFile file;
    istringstream input( contents );
    REQUIRE( file.load_from_aram( input ) );
    REQUIRE( file.num_measurements() == 1 );
    const shared_ptr<const EnergyCalibration> cal = file.measurements()[0]->energy_calibration();
    REQUIRE( cal );
    REQUIRE( cal->type() == EnergyCalType::Polynomial );
    return cal->coefficients();
  };

  const vector<float> fit = calibration( header + event );
  REQUIRE( fit.size() >= 2 );
  CHECK( fit[0] == doctest::Approx(5.0f).epsilon(1.0E-3) );
  CHECK( fit[1] == doctest::Approx(4.8f).epsilon(1.0E-4) );

  // A <Calibration> block is used in preference to the header peaks
  const vector<float> given = calibration( header + event
    + "<Calibration Type=\"Energy\" ID=\"en\" EnergyUnits=\"keV\">\n<Equation Model=\"Polynomial\">\n"
      "<Coefficients> 1.0 3.0 </Coefficients>\n</Equation>\n</Calibration>\n" );
  REQUIRE( given.size() == 2 );
  CHECK( given[0] == 1.0f );
  CHECK( given[1] == 3.0f );
}//TEST_CASE( "ARAM energy calibration from the gamma peaks header" )


TEST_CASE( "TKA times in real/live order are swapped" )
{
  // TKA files give live time then real time, but some (e.g., the IAEA 1995 test spectrum
  //  "ADD1N100") have a first value larger than the second, so must be real then live.
  const auto load_tka = []( const float first, const float second, SpecFile &spec ) -> bool {
    ostringstream contents;
    contents << first << "\r\n" << second << "\r\n";
    for( int i = 0; i < 64; ++i )
      contents << (i % 5) << "\r\n";
    istringstream input( contents.str() );
    return spec.load_from_tka( input );
  };

  SpecFile normal;
  REQUIRE( load_tka( 1800.0f, 1816.0f, normal ) );
  REQUIRE( normal.num_measurements() == 1 );
  CHECK( normal.measurements()[0]->live_time() == 1800.0f );
  CHECK( normal.measurements()[0]->real_time() == 1816.0f );
  CHECK( normal.measurements()[0]->parse_warnings().empty() );
  CHECK( normal.measurements()[0]->num_gamma_channels() == 64 );

  SpecFile swapped;
  REQUIRE( load_tka( 2020.0f, 1995.0f, swapped ) );
  REQUIRE( swapped.num_measurements() == 1 );
  CHECK( swapped.measurements()[0]->live_time() == 1995.0f );
  CHECK( swapped.measurements()[0]->real_time() == 2020.0f );
  CHECK( swapped.measurements()[0]->parse_warnings().size() == 1 );
}//TEST_CASE( "TKA times in real/live order are swapped" )


TEST_CASE( "Georadis TKA-like files" )
{
  // Times in milliseconds, and a final line of four values with decimal commas, where the first
  //  and third are energy offset and gain.
  const auto make_file = []( const string &last_line ) -> string {
    string contents = "57378\r\n57517\r\n";
    for( int i = 0; i < 1024; ++i )
      contents += std::to_string( (i % 7) ) + "\r\n";
    return contents + last_line + "\r\n";
  };
  
  SpecFile spec;
  istringstream input( make_file( "6,39 0,000000 3,000000 0,000000" ) );
  REQUIRE( spec.load_from_tka( input ) );
  REQUIRE( spec.num_measurements() == 1 );
  const shared_ptr<const Measurement> m = spec.measurements()[0];
  CHECK( m->num_gamma_channels() == 1024 );
  CHECK( m->live_time() == doctest::Approx(57.378f) );
  CHECK( m->real_time() == doctest::Approx(57.517f) );
  CHECK( m->parse_warnings().empty() );
  CHECK( spec.manufacturer() == "Georadis" );
  REQUIRE( m->energy_calibration() );
  REQUIRE( m->energy_calibration()->type() == EnergyCalType::Polynomial );
  REQUIRE( m->energy_calibration()->coefficients().size() == 2 );
  CHECK( m->energy_calibration()->coefficients()[0] == doctest::Approx(6.39f) );
  CHECK( m->energy_calibration()->coefficients()[1] == doctest::Approx(3.0f) );
  
  // LabCenter exports (e.g., from an RT-50) have times in microseconds, which we take them to be
  //  when they would be implausibly long as milliseconds.
  {
    string labcenter = make_file( "0,0 0 3 0" );
    labcenter.replace( 0, labcenter.find( "\r\n0\r\n" ), "583895439\r\n595889557" );
    SpecFile lab;
    istringstream lab_input( labcenter );
    REQUIRE( lab.load_from_tka( lab_input ) );
    REQUIRE( lab.num_measurements() == 1 );
    CHECK( lab.measurements()[0]->live_time() == doctest::Approx(583.895439f) );
    CHECK( lab.measurements()[0]->real_time() == doctest::Approx(595.889557f) );
    CHECK( lab.measurements()[0]->parse_warnings().size() == 1 );
  }
  
  // Content following the calibration line, or a wrong number of values, isnt accepted
  SpecFile bad;
  istringstream trailing( make_file( "6,39 0 3 0\r\n5" ) );
  CHECK( !bad.load_from_tka( trailing ) );
  istringstream three_values( make_file( "6,39 3,0 0" ) );
  CHECK( !bad.load_from_tka( three_values ) );
  
  // Plain TKA files have times in seconds
  SpecFile plain;
  istringstream plain_input( make_file( "" ) );
  REQUIRE( plain.load_from_tka( plain_input ) );
  CHECK( plain.measurements()[0]->live_time() == doctest::Approx(57378.0f) );
  CHECK( plain.manufacturer().empty() );
}//TEST_CASE( "Georadis TKA-like files" )


TEST_CASE( "N42-2006 Detective GPS in ddmm.mmmm format" )
{
  // Some Detective-EX100 give coordinates as "ddmm.mmmm dddmm.mmmm elevation"
  const auto load_coords = []( const string &coords, SpecFile &spec ) -> bool {
    string channels;
    for( int i = 0; i < 64; ++i )
      channels += std::to_string( i % 5 ) + " ";
    const string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<N42InstrumentData xmlns=\"http://physics.nist.gov/Divisions/Div846/Gp4/ANSIN4242/2005/ANSIN4242\">\n"
      "<Measurement>\n"
      "<InstrumentInformation><Manufacturer>ORTEC</Manufacturer>"
      "<InstrumentModel>Detective-EX-100</InstrumentModel></InstrumentInformation>\n"
      "<MeasuredItemInformation><MeasurementLocation>"
      "<Coordinates Time=\"2014-04-25T10:12:17-04:00\">" + coords + "</Coordinates>"
      "</MeasurementLocation></MeasuredItemInformation>\n"
      "<Spectrum Type=\"PHA\"><StartTime>2014-04-25T14:12:16+00:00</StartTime>"
      "<RealTime>PT301.32S</RealTime><LiveTime>PT283.54S</LiveTime>"
      "<ChannelData>" + channels + "</ChannelData></Spectrum>\n"
      "</Measurement>\n"
      "</N42InstrumentData>\n";
    istringstream input( xml );
    return spec.load_from_N42( input ) && (spec.num_measurements() == 1);
  };
  
  const auto check_coords = [&]( const string &coords, const double lat, const double lon ) {
    CAPTURE( coords );
    SpecFile spec;
    REQUIRE( load_coords( coords, spec ) );
    const shared_ptr<const Measurement> m = spec.measurements()[0];
    REQUIRE( m->has_gps_info() );
    CHECK( m->latitude() == doctest::Approx(lat).epsilon(1.0E-7) );
    CHECK( m->longitude() == doctest::Approx(lon).epsilon(1.0E-7) );
  };
  
  check_coords( "4939.1093 718.2799 460.5", 49.0 + 39.1093/60.0, 7.0 + 18.2799/60.0 );
  check_coords( "3839.541600 -7714.840200 32", 38.0 + 39.5416/60.0, -(77.0 + 14.8402/60.0) );
  check_coords( "-3351.0 1512.5", -(33.0 + 51.0/60.0), 15.0 + 12.5/60.0 );
  check_coords( "49.6518 7.3047 460.5", 49.6518, 7.3047 );  // Normal decimal degrees
  
  // Minutes of 60 or more are not ddmm.mmmm, longitude-first decimal degrees shouldnt be taken as
  //  ddmm.mmmm, and coordinates we cant fully parse shouldnt be used.
  for( const string coords : { "4979.1093 718.2799", "-122.4194 37.7749", "151.2093 -33.8688",
                               "120.5 30.25", "4939.1093,718.2799", "49.6518,7.3047", "-999.9 -999.9" } )
  {
    CAPTURE( coords );
    SpecFile invalid;
    REQUIRE( load_coords( coords, invalid ) );
    CHECK( !invalid.measurements()[0]->has_gps_info() );
  }
}//TEST_CASE( "N42-2006 Detective GPS in ddmm.mmmm format" )


TEST_CASE( "RadAssist CSV" )
{
  // Full export: channel 0 counts are the live time (in microseconds), and VD1 = VD3 + VD4
  const int nchannel = 32;
  string full = "\r\nRadAssist,,5.4.10.0,,July 31, 2014\r\n"
    "Device Type,, RS-701\r\n"
    "Device Serial,, 7035,,D\r\n"
    "Start Time,,UTC1423665601, 02/11/2015,09:40:01\r\n"
    "End Time,,UTC1423665910, 02/11/2015,09:45:10\r\n"
    "\r\n"
    "Spect.An.,Result,VD,1\r\n"
    "ResultCode,,0\r\n"
    "IsoCount,,2\r\n"
    "Idx,IsoID,IsoName, A, SNR, Dose,Category \r\n"
    "[1],8,Sodium,22,34.00528,8.52322,2\r\n"
    "[2],25,Cosm,0,7.42749,3.81131,5\r\n"
    "\r\n"
    "Field, Unit, VD1, VD2, VD3, VD4\r\n"
    "AcqTime, Microsec,309999732,0,309999627,309999732,\r\n"
    "LiveTime, Microsec,309883341,0,309878544,309888756,\r\n"
    "DetCount, -,2,0,1,1,\r\n"
    "\r\n"
    "Linear Spectrum,, " + std::to_string(nchannel) + " ch\r\n"
    "LinChannel, keV, VD1, VD2, VD3, VD4\r\n"
    "0, 0,309883341,0,309878544,309888756,\r\n";
  for( int i = 1; i < nchannel; ++i )
    full += std::to_string(i) + ", " + std::to_string(3*i) + "," + std::to_string(2*i + (i%3)) + ",0,"
            + std::to_string(i) + "," + std::to_string(i + (i%3)) + ",\r\n";
  full += "\r\n\r\nCompressed Spectrum,, 2 ch\r\nCmprChannel, keV, VD1, VD2, VD3, VD4\r\n"
          "0, 0,309883341,0,309878544,309888756,\r\n1, 3,5,0,2,3,\r\n";
  
  SpecFile spec;
  istringstream full_input( full );
  REQUIRE( spec.load_from_txt_or_csv( full_input ) );
  CHECK( spec.manufacturer() == "Radiation Solutions Inc." );
  CHECK( spec.instrument_model() == "RS-701" );
  CHECK( spec.instrument_id() == "7035" );
  CHECK( spec.detector_type() == DetectorType::Rsi701 );
  REQUIRE( spec.num_measurements() == 4 );
  
  typedef std::underlying_type<Measurement::DerivedDataProperties>::type DerivedProps_t;
  const DerivedProps_t is_derived = static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::IsDerived )
                                     | static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::SumOfOtherDetectors );
  for( const shared_ptr<const Measurement> &m : spec.measurements() )
  {
    const string &name = m->detector_name();
    CAPTURE( name );
    REQUIRE( m->num_gamma_channels() == nchannel );
    CHECK( m->gamma_counts()->front() == 0.0f );
    // Local time (the file gives "UTC1423665601", which is 14:40:01 UTC, and "09:40:01" local)
    CHECK( SpecUtils::to_iso_string( m->start_time() ) == "20150211T094001" );
    REQUIRE( m->energy_calibration() );
    CHECK( m->energy_calibration()->type() == EnergyCalType::Polynomial );
    CHECK( m->energy_calibration()->energy_for_channel(10) == doctest::Approx(30.0) );
    CHECK( ((m->derived_data_properties() & is_derived) == is_derived) == (name == "VD1") );
    if( name == "VD1" )
    {
      CHECK( m->live_time() == doctest::Approx(309.883341f) );
      CHECK( m->real_time() == doctest::Approx(309.999732f) );
      REQUIRE( m->remarks().size() == 1 );
      CHECK( m->remarks()[0].find( "VD3 + VD4" ) != string::npos );
    }else
    {
      CHECK( m->remarks().empty() );
    }
  }//for( loop over measurements )
  
  REQUIRE( spec.detectors_analysis() );
  REQUIRE( spec.detectors_analysis()->results_.size() == 2 );
  CHECK( spec.detectors_analysis()->results_[0].nuclide_ == "Sodium-22" );
  CHECK( spec.detectors_analysis()->results_[0].detector_ == "VD1" );
  CHECK( spec.detectors_analysis()->results_[1].nuclide_ == "Cosm" );
  
  // Unexpected non-numeric rows in the per-VD table are skipped
  {
    string other = full;
    const string det_count = "DetCount, -,2,0,1,1,";
    other.replace( other.find(det_count), det_count.size(), "DetType, -,NaI,,NaI,NaI,\r\n" + det_count );
    SpecFile with_det_type;
    istringstream other_input( other );
    REQUIRE( with_det_type.load_from_txt_or_csv( other_input ) );
    REQUIRE( with_det_type.num_measurements() == 4 );
    for( const shared_ptr<const Measurement> &m : with_det_type.measurements() )
      CHECK( ((m->derived_data_properties() & is_derived) == is_derived) == (m->detector_name() == "VD1") );
  }
  
  // If the per-detector counts dont add up, VD1 isnt taken to be a sum
  {
    string other = full;
    const string det_count = "DetCount, -,2,0,1,1,";
    other.replace( other.find(det_count), det_count.size(), "DetCount, -,1,0,1,1," );
    SpecFile not_sum;
    istringstream other_input( other );
    REQUIRE( not_sum.load_from_txt_or_csv( other_input ) );
    for( const shared_ptr<const Measurement> &m : not_sum.measurements() )
      CHECK( (m->derived_data_properties() & is_derived) == 0 );
  }
  
  // Short export
  string short_export = "\r\nCh,En[keV],Last Sample,Selection,\r\n0,0.00,999807.0000,327896414.0000,\r\n";
  for( int i = 1; i < nchannel; ++i )
    short_export += std::to_string(i) + "," + std::to_string(3*i) + ".00," + std::to_string(i%2)
                    + ".0000," + std::to_string(10*i) + ".0000,\r\n";
  SpecFile short_spec;
  istringstream short_input( short_export );
  REQUIRE( short_spec.load_from_txt_or_csv( short_input ) );
  REQUIRE( short_spec.num_measurements() == 2 );
  CHECK( short_spec.measurements()[0]->title() == "Last Sample" );
  CHECK( short_spec.measurements()[0]->live_time() == doctest::Approx(0.999807f) );
  CHECK( short_spec.measurements()[1]->title() == "Selection" );
  CHECK( short_spec.measurements()[1]->live_time() == doctest::Approx(327.896414f) );
  CHECK( short_spec.measurements()[1]->gamma_counts()->front() == 0.0f );
  CHECK( short_spec.measurements()[1]->gamma_count_sum() == doctest::Approx(10.0*nchannel*(nchannel-1)/2) );
  
  // Spaces in the header are fine
  {
    string spaced = short_export;
    spaced.replace( spaced.find("Ch,En[keV],Last Sample,Selection,"), 33, "Ch, En[keV], Last Sample, Selection," );
    SpecFile spaced_spec;
    istringstream spaced_input( spaced );
    REQUIRE( spaced_spec.load_from_txt_or_csv( spaced_input ) );
    CHECK( spaced_spec.manufacturer() == "Radiation Solutions Inc." );
    CHECK( spaced_spec.measurements()[0]->live_time() == doctest::Approx(0.999807f) );
  }
  
  // A generic "Ch,En[keV],Counts" CSV, whose channel 0 is just counts, isnt taken as RadAssist
  {
    string generic = "Ch,En[keV],Counts\r\n";
    for( int i = 0; i < nchannel; ++i )
      generic += std::to_string(i) + "," + std::to_string(3*i) + "," + std::to_string(100 + i) + "\r\n";
    SpecFile generic_spec;
    istringstream generic_input( generic );
    REQUIRE( generic_spec.load_from_txt_or_csv( generic_input ) );
    CHECK( generic_spec.manufacturer() != "Radiation Solutions Inc." );
    REQUIRE( generic_spec.num_measurements() == 1 );
    CHECK( generic_spec.measurements()[0]->gamma_counts()->front() == 100.0f );
  }
}//TEST_CASE( "RadAssist CSV" )


TEST_CASE( "RadAssist CSV sums with many VDs" )
{
  // 20 VDs; VD1..VD18 are single detectors with increasing counts, VD19 = VD17 + VD18, and
  //  VD20 = VD1 + VD2 + VD3.  An all-zero VD isnt a part of anything.
  const int nvd = 20, nchannel = 64;
  vector<vector<int>> counts( nvd, vector<int>(nchannel, 0) );
  for( int vd = 0; vd < 18; ++vd )
    for( int i = 1; i < nchannel; ++i )
      counts[vd][i] = (vd + 1)*10 + ((i*(vd+3)) % 7);
  for( int i = 1; i < nchannel; ++i )
  {
    counts[18][i] = counts[16][i] + counts[17][i];
    counts[19][i] = counts[0][i] + counts[1][i] + counts[2][i];
  }
  
  string header = "Field, Unit", acq = "AcqTime, Microsec", live = "LiveTime, Microsec";
  string spec_header = "LinChannel, keV";
  for( int vd = 0; vd < nvd; ++vd )
  {
    header += ", VD" + std::to_string(vd + 1);
    spec_header += ", VD" + std::to_string(vd + 1);
    acq += ",10000000";
    live += ",9000000";
  }
  
  string csv = "RadAssist,,5.4.10.0,,July 31, 2014\r\nDevice Type,, RS-705\r\n\r\n"
               + header + "\r\n" + acq + "\r\n" + live + "\r\n\r\n"
               "Linear Spectrum,, " + std::to_string(nchannel) + " ch\r\n" + spec_header + "\r\n";
  for( int i = 0; i < nchannel; ++i )
  {
    csv += std::to_string(i) + ", " + std::to_string(3*i);
    for( int vd = 0; vd < nvd; ++vd )
      csv += "," + std::to_string( i ? counts[vd][i] : 9000000 );
    csv += ",\r\n";
  }
  
  SpecFile spec;
  istringstream input( csv );
  REQUIRE( spec.load_from_txt_or_csv( input ) );
  REQUIRE( spec.num_measurements() == nvd );
  
  typedef std::underlying_type<Measurement::DerivedDataProperties>::type DerivedProps_t;
  const DerivedProps_t is_derived = static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::IsDerived )
                                     | static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::SumOfOtherDetectors );
  for( const shared_ptr<const Measurement> &m : spec.measurements() )
  {
    const string &name = m->detector_name();
    CAPTURE( name );
    const bool derived = ((m->derived_data_properties() & is_derived) == is_derived);
    CHECK( derived == ((name == "VD19") || (name == "VD20")) );
    if( name == "VD19" )
    {
      REQUIRE( m->remarks().size() == 1 );
      CHECK( m->remarks()[0].find( "VD17 + VD18" ) != string::npos );
    }else if( name == "VD20" )
    {
      REQUIRE( m->remarks().size() == 1 );
      CHECK( m->remarks()[0].find( "VD1 + VD2 + VD3" ) != string::npos );
    }
  }//for( loop over measurements )
}//TEST_CASE( "RadAssist CSV sums with many VDs" )


TEST_CASE( "N42 detectors that are sums of other detectors are marked derived" )
{
  // Writes a two-sample N42-2012 file with detectors VD1, VD2, VD3, where VD3 = VD1 + VD2 (unless
  //  modified by `tweak`), then reads it back.
  const auto make_and_load = []( const float scale, const bool tweak, const size_t nchannel,
                                 SpecFile &loaded ) {
    SpecFile spec;
    for( int sample = 1; sample <= 2; ++sample )
    {
      vector<vector<float>> counts( 3, vector<float>(nchannel, 0.0f) );
      for( size_t i = 0; i < nchannel; ++i )
      {
        counts[0][i] = std::floor( scale * (5 + ((i*(3 + sample)) % 11)) );
        counts[1][i] = std::floor( scale * (7 + ((i*(5 + sample)) % 13)) );
        counts[2][i] = counts[0][i] + counts[1][i];
      }
      if( tweak && (sample == 2) )
        counts[2][17] += 1.0f;
      
      for( size_t det = 0; det < 3; ++det )
      {
        auto m = make_shared<Measurement>();
        m->set_detector_name( "VD" + std::to_string(det + 1) );
        m->set_sample_number( sample );
        m->set_gamma_counts( make_shared<vector<float>>( counts[det] ), 10.0f, 10.5f );
        spec.add_measurement( m, false );
      }
    }//for( loop over samples )
    spec.cleanup_after_load();
    
    stringstream strm;
    REQUIRE( spec.write_2012_N42( strm ) );
    REQUIRE( loaded.load_from_N42( strm ) );
    REQUIRE( loaded.num_measurements() == 6 );
  };//make_and_load
  
  typedef std::underlying_type<Measurement::DerivedDataProperties>::type DerivedProps_t;
  const DerivedProps_t is_derived = static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::IsDerived )
                                     | static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::SumOfOtherDetectors );
  
  SpecFile summed;
  make_and_load( 1.0f, false, 128, summed );
  for( const shared_ptr<const Measurement> &m : summed.measurements() )
  {
    CAPTURE( m->detector_name() );
    const bool is_sum = (m->detector_name() == "VD3");
    CHECK( ((m->derived_data_properties() & is_derived) == is_derived) == is_sum );
    if( is_sum )
    {
      REQUIRE( m->remarks().size() == 1 );
      CHECK( m->remarks()[0] == "Sum of VD1 + VD2 (determined from channel counts)." );
    }
  }
  
  // The summed detector shares sample numbers with its parts, but is ordered after them (as derived
  //  data), so make sure looking it up, and summing it, still works.
  for( const int sample : {1, 2} )
  {
    CAPTURE( sample );
    const shared_ptr<const Measurement> vd3 = summed.measurement( sample, string("VD3") );
    REQUIRE( vd3 );
    CHECK( vd3->detector_name() == "VD3" );
    CHECK( vd3->sample_number() == sample );
    REQUIRE( summed.measurement( sample, string("VD1") ) );
    
    const shared_ptr<Measurement> sum = summed.sum_measurements( {sample}, {"VD3"}, nullptr );
    REQUIRE( sum );
    CHECK( sum->gamma_count_sum() == doctest::Approx( vd3->gamma_count_sum() ) );
  }
  
  // Writing and reading back again keeps things the same (and doesnt add another remark)
  {
    stringstream strm;
    REQUIRE( summed.write_2012_N42( strm ) );
    SpecFile reread;
    REQUIRE( reread.load_from_N42( strm ) );
    for( const shared_ptr<const Measurement> &m : reread.measurements() )
    {
      CHECK( ((m->derived_data_properties() & is_derived) == is_derived) == (m->detector_name() == "VD3") );
      CHECK( m->remarks().size() == ((m->detector_name() == "VD3") ? 1 : 0) );
      CHECK( m->title().empty() );
    }
  }
  
  // Not a sum in every sample, or too few counts to be sure (here, VD3 has 62 counts), isnt marked
  for( const bool low_counts : {false, true} )
  {
    CAPTURE( low_counts );
    SpecFile not_summed;
    make_and_load( (low_counts ? 0.0667f : 1.0f), !low_counts, (low_counts ? 64 : 128), not_summed );
    if( low_counts )
      CHECK( not_summed.gamma_count_sum() > 100.0 );  // The sum is still there, just not marked
    for( const shared_ptr<const Measurement> &m : not_summed.measurements() )
    {
      CHECK( (m->derived_data_properties() & is_derived) == 0 );
      CHECK( m->remarks().empty() );
    }
  }
}//TEST_CASE( "N42 detectors that are sums of other detectors are marked derived" )


TEST_CASE( "Looking for summed detectors takes a limited time" )
{
  // The number of combinations of detectors to check grows exponentially, so N42 files with many
  //  similar detectors used to take about 50 ms per detector (in optimized builds) to load.
  const size_t nchannel = 16;
  
  const auto write_and_load = []( const vector<vector<float>> &counts, SpecFile &loaded ) {
    SpecFile spec;
    for( size_t det = 0; det < counts.size(); ++det )
    {
      auto m = make_shared<Measurement>();
      m->set_detector_name( "D" + std::to_string(det + 1) );
      m->set_sample_number( 1 );
      m->set_gamma_counts( make_shared<vector<float>>( counts[det] ), 10.0f, 10.5f );
      spec.add_measurement( m, false );
    }
    spec.cleanup_after_load();
    
    stringstream strm;
    REQUIRE( spec.write_2012_N42( strm ) );
    REQUIRE( loaded.load_from_N42( strm ) );
    REQUIRE( loaded.num_measurements() == counts.size() );
  };//write_and_load
  
  const auto num_sums = []( const SpecFile &spec ) -> size_t {
    size_t nsum = 0;
    for( const shared_ptr<const Measurement> &m : spec.measurements() )
      nsum += (m->derived_data_properties() != 0);
    return nsum;
  };//num_sums
  
  // No two of these can add up to another one; this should be fast, and not reach the limit on work.
  {
    vector<vector<float>> counts;
    for( size_t det = 0; det < 300; ++det )
      counts.push_back( vector<float>( nchannel, 1000.0f + det ) );
    
    SpecFile loaded;
    write_and_load( counts, loaded );
    CHECK( num_sums( loaded ) == 0 );
    CHECK( loaded.parse_warnings().empty() );
  }
  
  std::mt19937 rng( 1 );
  vector<vector<float>> small_dets( 20, vector<float>(nchannel) );
  for( vector<float> &counts : small_dets )
  {
    for( float &count : counts )
      count = static_cast<float>( 1000 + (rng() % 1000) );
  }
  
  // A sum of many detectors is still found when there are other detectors with similar counts
  {
    vector<vector<float>> counts = small_dets;
    vector<float> sum( nchannel, 0.0f );
    for( size_t det = 0; det < small_dets.size(); det += 2 )
    {
      for( size_t i = 0; i < nchannel; ++i )
        sum[i] += small_dets[det][i];
    }
    counts.push_back( sum );
    
    SpecFile loaded;
    write_and_load( counts, loaded );
    CHECK( num_sums( loaded ) == 1 );
    CHECK( loaded.parse_warnings().empty() );
    const shared_ptr<const Measurement> m = loaded.measurement( 1, string("D21") );
    REQUIRE( m );
    REQUIRE( m->remarks().size() == 1 );
    CHECK( m->remarks()[0] == "Sum of D1 + D3 + D5 + D7 + D9 + D11 + D13 + D15 + D17 + D19"
                              " (determined from channel counts)." );
  }
  
  // Detectors with about half the counts of 20 others combined need checking against a large part of
  //  the million combinations each; we should give up, and say so (but only once).
  {
    vector<vector<float>> counts = small_dets;
    for( size_t det = 0; det < 200; ++det )
    {
      vector<float> large( nchannel );
      for( float &count : large )
        count = static_cast<float>( 15000 + (rng() % 2000) );
      counts.push_back( large );
    }
    
    SpecFile loaded, reread;
    write_and_load( counts, loaded );
    CHECK( num_sums( loaded ) == 0 );
    REQUIRE( loaded.parse_warnings().size() == 1 );
    CHECK( loaded.parse_warnings()[0].find( "too many similar detectors" ) != string::npos );
    
    stringstream strm;
    REQUIRE( loaded.write_2012_N42( strm ) );
    REQUIRE( reread.load_from_N42( strm ) );
    CHECK( reread.parse_warnings().size() == 1 );
  }
}//TEST_CASE( "Looking for summed detectors takes a limited time" )


TEST_CASE( "Keeping an energy calibration variant updates summed detector remarks" )
{
  // RSI files name detectors like "VD1_intercal_LinEnCal"; keeping one variant renames them "VD1".
  SpecFile spec;
  const size_t nchannel = 64;
  vector<vector<float>> counts( 3, vector<float>(nchannel, 0.0f) );
  for( size_t i = 0; i < nchannel; ++i )
  {
    counts[0][i] = static_cast<float>( 5 + ((i*3) % 11) );
    counts[1][i] = static_cast<float>( 7 + ((i*5) % 13) );
    counts[2][i] = counts[0][i] + counts[1][i];
  }
  // The two variants have the same counts, but different energy calibrations, so parts must not be
  //  taken from the other variant.
  for( const string variant : { "LinEnCal", "CmpEnCal" } )
  {
    auto cal = make_shared<EnergyCalibration>();
    cal->set_polynomial( nchannel, {0.0f, (variant == "LinEnCal") ? 3.0f : 12.0f}, {} );
    for( size_t det = 0; det < 3; ++det )
    {
      auto m = make_shared<Measurement>();
      m->set_detector_name( "VD" + std::to_string(det + 1) + "_intercal_" + variant );
      m->set_sample_number( 1 );
      m->set_gamma_counts( make_shared<vector<float>>( counts[det] ), 10.0f, 10.5f );
      m->set_energy_calibration( cal );
      spec.add_measurement( m, false );
    }
  }
  spec.cleanup_after_load();
  REQUIRE( spec.mark_summed_detectors_as_derived() );
  
  // Two sums in a sample (one per variant) must still get unique <Spectrum> ids, and read back
  {
    stringstream strm;
    REQUIRE( spec.write_2012_N42( strm ) );
    const string xml = strm.str();
    CHECK( xml.find( "VD3_intercal_LinEnCal" ) != string::npos );
    size_t pos = 0, nsums = 0;
    set<string> sum_ids;
    while( (pos = xml.find( "Spectrum-DetSum\"", pos )) != string::npos )
    {
      const size_t start_pos = xml.rfind( '"', pos );
      sum_ids.insert( xml.substr( start_pos, pos - start_pos ) );
      ++nsums;
      ++pos;
    }
    CHECK( nsums == 2 );
    CHECK( sum_ids.size() == 2 );
    
    SpecFile reread;
    REQUIRE( reread.load_from_N42( strm ) );
    CHECK_NOTHROW( SpecFile::equal_enough( spec, reread ) );
  }
  
  spec.keep_energy_cal_variants( {"LinEnCal"} );
  const shared_ptr<const Measurement> vd3 = spec.measurement( 1, string("VD3") );
  REQUIRE( vd3 );
  REQUIRE( vd3->remarks().size() == 1 );
  CHECK( vd3->remarks()[0] == "Sum of VD1 + VD2 (determined from channel counts)." );
}//TEST_CASE( "Keeping an energy calibration variant updates summed detector remarks" )


TEST_CASE( "Summed detectors in passthrough files keep their sample numbers through N42-2012" )
{
  // A long background, then many short foreground samples, of detectors A, B, and C = A + B.
  auto cal = make_shared<EnergyCalibration>();
  cal->set_polynomial( 128, {0.0f, 24.0f}, {} );
  
  const auto make_meas = [&cal]( const string &name, const int sample, const vector<float> &counts,
                                 const float real_time, const time_point_t start,
                                 const SourceType type ) -> shared_ptr<Measurement> {
    auto m = make_shared<Measurement>();
    m->set_detector_name( name );
    m->set_sample_number( sample );
    m->set_gamma_counts( make_shared<vector<float>>( counts ), 0.98f*real_time, real_time );
    m->set_energy_calibration( cal );
    m->set_start_time( start );
    m->set_source_type( type );
    return m;
  };
  
  typedef std::underlying_type<Measurement::DerivedDataProperties>::type DerivedProps_t;
  const DerivedProps_t det_sum = static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::IsDerived )
                                 | static_cast<DerivedProps_t>( Measurement::DerivedDataProperties::SumOfOtherDetectors );
  
  for( const unsigned int flags : { static_cast<unsigned int>(SpecFile::StandardCleanup),
                                    static_cast<unsigned int>(SpecFile::ReorderSamplesByTime) } )
  {
    CAPTURE( flags );
    SpecFile spec;
    time_point_t start = time_from_string( "2024-01-02T03:04:05" );
    for( int sample = 1; sample <= 40; ++sample )
    {
      const bool is_back = (sample == 1);
      vector<float> a( 128 ), b( 128 );
      for( size_t i = 0; i < 128; ++i )
      {
        a[i] = static_cast<float>( (is_back ? 50 : 3) + ((i*(sample + 2)) % 7) );
        b[i] = static_cast<float>( (is_back ? 40 : 2) + ((i*(sample + 5)) % 5) );
      }
      vector<float> c( 128 );
      for( size_t i = 0; i < 128; ++i )
        c[i] = a[i] + b[i];
      
      const float real_time = is_back ? 60.0f : 0.5f;
      const SourceType type = is_back ? SourceType::Background : SourceType::Foreground;
      spec.add_measurement( make_meas( "A", sample, a, real_time, start, type ), false );
      spec.add_measurement( make_meas( "B", sample, b, real_time, start, type ), false );
      spec.add_measurement( make_meas( "C", sample, c, real_time, start, type ), false );
      start += std::chrono::milliseconds( is_back ? 60000 : 500 );
    }//for( loop over samples )
    spec.cleanup_after_load( flags );
    REQUIRE( spec.mark_summed_detectors_as_derived( flags ) );
    
    const auto check = [&det_sum]( const SpecFile &f ) {
      REQUIRE( f.sample_numbers().size() == 40 );
      for( const int sample : f.sample_numbers() )
      {
        const shared_ptr<const Measurement> c = f.measurement( sample, string("C") );
        REQUIRE( c );
        CHECK( c->derived_data_properties() == det_sum );
        CHECK( c->title().empty() );
        REQUIRE( f.measurement( sample, string("A") ) );
        CHECK( f.measurement( sample, string("A") )->start_time() == c->start_time() );
      }
    };//check
    
    check( spec );
    
    stringstream strm;
    REQUIRE( spec.write_2012_N42( strm ) );
    
    // Every "id" attribute in the file must be unique
    const string xml = strm.str();
    set<string> ids;
    size_t pos = 0, nids = 0;
    while( (pos = xml.find( " id=\"", pos )) != string::npos )
    {
      pos += 5;
      const size_t end_pos = xml.find( '"', pos );
      REQUIRE( end_pos != string::npos );
      ids.insert( xml.substr( pos, end_pos - pos ) );
      ++nids;
    }
    CHECK( ids.size() == nids );
    
    SpecFile reread;
    REQUIRE( reread.load_from_N42( strm ) );
    check( reread );
  }//for( loop over cleanup flags )
}//TEST_CASE( "Summed detectors in passthrough files keep their sample numbers through N42-2012" )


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
