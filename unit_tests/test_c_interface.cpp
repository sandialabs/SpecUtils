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

#include <string>
#include <vector>

#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#include <time.h>
#include <stdio.h>
#include <stdlib.h>

#include "SpecUtils/DateTime.h"
#include "SpecUtils/Filesystem.h"

#include "bindings/c/SpecUtils_c.h"


// I couldnt quite figure out how to access command line arguments
//  from doctest, so we'll just work around it a bit.
std::vector<std::string> g_cl_args;


int main(int argc, char** argv)
{
  for( int i = 0; i < argc; ++i )
    g_cl_args.push_back( argv[i] );
  
  return doctest::Context(argc, argv).run();
}



// Helper: locate a test spectrum file (with at least one measurement) from the various places the
//  tests might be run from.  Tries a few candidate files since not every checkout has the same data.
static std::string find_test_spectrum_file()
{
  // Accept "--indir <dir>", or "--indir=<dir>" (which is how CMake passes it, with escaped quotes)
  std::string indir;
  for( size_t i = 1; i < g_cl_args.size(); ++i )
  {
    if( (g_cl_args[i] == "--indir") && ((i + 1) < g_cl_args.size()) )
      indir = g_cl_args[i+1];
    else if( g_cl_args[i].compare( 0, 8, "--indir=" ) == 0 )
      indir = g_cl_args[i].substr( 8 );
  }

  while( !indir.empty() && ((indir.front() == '"') || (indir.front() == '\\')) )
    indir.erase( 0, 1 );
  while( !indir.empty() && ((indir.back() == '"') || (indir.back() == '\\')) )
    indir.pop_back();

  const std::string potential_input_paths[] = {
    indir,
    "",
    "./unit_tests/test_data",
    "../unit_tests/test_data",
    "../../unit_tests/test_data",
    "../../../unit_tests/test_data"
  };

  const std::string rel_file_names[] = {
    "spectra/drf_cal_HPGe_Am241.pcf",
    "spectra/Mn56_DetX_Shielded.n42"
  };

  for( const std::string &dir : potential_input_paths )
  {
    for( const std::string &rel_file_name : rel_file_names )
    {
      const std::string potential = SpecUtils::append_path( dir, rel_file_name );
      if( SpecUtils::is_file(potential) )
        return potential;
    }
  }

  return std::string();
}//find_test_spectrum_file()


TEST_CASE( "TestCWrapperOpenFile" )
{
  const std::string input_filename = find_test_spectrum_file();
  REQUIRE( !input_filename.empty() );

  // Create a SpecUtils::SpecFile object, that we will use to open a spectrum file.
  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();

  // Parse file into memory
  const bool success = SpecFile_load_file( specfile, input_filename.c_str() );

  if( !success )
    SpecUtils_SpecFile_destroy( specfile );

  REQUIRE( success );

  // This is just a smoke test that we can open a file and it has at least one measurement.
  const uint32_t num_meas = SpecUtils_SpecFile_number_measurements( specfile );
  CHECK( num_meas >= 1 );

  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperOpenFile" )


TEST_CASE( "TestCWrapperCountedRefMeasurement" )
{
  const std::string input_filename = find_test_spectrum_file();
  REQUIRE( !input_filename.empty() );

  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );

  const bool success = SpecFile_load_file( specfile, input_filename.c_str() );
  if( !success )
    SpecUtils_SpecFile_destroy( specfile );
  REQUIRE( success );

  const uint32_t num_meas = SpecUtils_SpecFile_number_measurements( specfile );
  REQUIRE( num_meas >= 1 );

  // Out-of-range index returns NULL (and must not throw a C++ exception across the C ABI).
  CHECK( SpecUtils_SpecFile_get_measurement_ref_by_index( specfile, num_meas ) == NULL );
  CHECK( SpecUtils_SpecFile_get_measurement_ref_by_index( specfile, 1000000u ) == NULL );

  // Get a reference-counted handle to the first measurement, and a view pointer into it.
  const SpecUtils_CountedRef_Measurement *meas_ref
                  = SpecUtils_SpecFile_get_measurement_ref_by_index( specfile, 0 );
  REQUIRE( meas_ref );

  const SpecUtils_Measurement *meas = SpecUtils_Measurement_ptr_from_ref( meas_ref );
  REQUIRE( meas );

  // The ref's view should point at the same underlying object as the raw borrowed accessor.
  const SpecUtils_Measurement *borrowed = SpecUtils_SpecFile_get_measurement_by_index( specfile, 0 );
  CHECK_EQ( meas, borrowed );

  // Capture values to compare after the file is gone.
  const double gamma_sum_before = SpecUtils_Measurement_gamma_count_sum( meas );
  const float real_time_before = SpecUtils_Measurement_real_time( meas );
  const int sample_num = SpecUtils_Measurement_sample_number( meas );
  const char * const det_name_c = SpecUtils_Measurement_detector_name( meas );
  REQUIRE( det_name_c );
  const std::string det_name_before = det_name_c;

  // The by-sample-and-detector ref should resolve to the same measurement object.
  const SpecUtils_CountedRef_Measurement *meas_ref2
       = SpecUtils_SpecFile_get_measurement_ref_by_sample_det( specfile, sample_num, det_name_before.c_str() );
  REQUIRE( meas_ref2 );
  CHECK_EQ( SpecUtils_Measurement_ptr_from_ref(meas_ref2), meas );
  SpecUtils_CountedRef_Measurement_destroy( meas_ref2 );

  // A non-existent sample/detector returns NULL.
  CHECK( SpecUtils_SpecFile_get_measurement_ref_by_sample_det( specfile, sample_num, "NoSuchDetector" ) == NULL );

  // The whole point of the counted ref: destroy the SpecFile while still holding the ref.  The
  //  measurement must remain alive and readable (no use-after-free), returning the same data.
  SpecUtils_SpecFile_destroy( specfile );
  specfile = NULL;

  CHECK_EQ( gamma_sum_before, SpecUtils_Measurement_gamma_count_sum( meas ) );
  CHECK_EQ( real_time_before, SpecUtils_Measurement_real_time( meas ) );
  const char * const det_name_after_c = SpecUtils_Measurement_detector_name( meas );
  REQUIRE( det_name_after_c );
  CHECK_EQ( det_name_before, std::string(det_name_after_c) );

  // Releasing the ref drops the last reference and frees the measurement.
  SpecUtils_CountedRef_Measurement_destroy( meas_ref );
}//TEST_CASE( "TestCWrapperCountedRefMeasurement" )


SpecUtils_Measurement *make_measurement( int id, const char *det_name, char tag )
{
  SpecUtils_Measurement *m = SpecUtils_Measurement_create();
  REQUIRE( m );
  SpecUtils_Measurement_set_detector_name(m, det_name);
  
  const char *setName = SpecUtils_Measurement_detector_name(m);
  CHECK( strcmp(det_name, setName) == 0 );
  
  SpecUtils_Measurement_set_pcf_tag( m, tag );
  CHECK( SpecUtils_Measurement_pcf_tag(m) == tag );
    
  const auto now_sys = std::chrono::system_clock::now();
  const auto now_tp = std::chrono::time_point_cast<std::chrono::microseconds>(now_sys);
  const SpecUtils::time_point_t epoch{};
  const auto total_time = std::chrono::duration_cast<std::chrono::microseconds>(now_tp - epoch);
  
  const int64_t now_usec = static_cast<int64_t>(total_time.count());
  const std::string now_str = SpecUtils::to_extended_iso_string( now_tp );
  
  bool set_time_with_str = SpecUtils_Measurement_set_start_time_str(m, "Invalid str");
  CHECK( !set_time_with_str );
  
  set_time_with_str = SpecUtils_Measurement_set_start_time_str(m, now_str.c_str());
  CHECK( set_time_with_str );
  
  const int64_t read_now_from_str = SpecUtils_Measurement_start_time_usecs(m);
  CHECK_EQ( now_usec, read_now_from_str );
  
  SpecUtils_Measurement_set_start_time_usecs(m, int64_t(0) );
  CHECK_EQ( SpecUtils_Measurement_start_time_usecs(m), 0 );
  
  SpecUtils_Measurement_set_start_time_usecs(m, now_usec );
  const int64_t read_now_usec = SpecUtils_Measurement_start_time_usecs(m);
  CHECK_EQ( now_usec, read_now_usec );

  const std::string title = "Test Measurement " + std::to_string(id) + " Det=" + det_name;
  SpecUtils_Measurement_set_title( m, title.c_str() );
  const char *readTitle = SpecUtils_Measurement_title( m );
  REQUIRE( readTitle );
  CHECK_EQ( title, std::string(readTitle) );

  const std::string descr = "test_descr " + std::to_string(id);
  SpecUtils_Measurement_set_description(m, descr.c_str());
  const char *readDesc = SpecUtils_Measurement_description( m );
  REQUIRE( readDesc );
  CHECK_EQ( descr, std::string(readDesc) );
  
  const std::string source = "source " + std::to_string(id);
  SpecUtils_Measurement_set_source_string(m, source.c_str());
  const char *readSrc = SpecUtils_Measurement_source_string(m);
  REQUIRE( readSrc );
  CHECK_EQ( source, std::string(readSrc) );
  
  const uint32_t num_channel = 128;
  const float gamma_live_time = id + 10.55F;
  const float real_time = id + 11.66F;
  
  double gamma_sum = 0.0;
  std::vector<float> spectrum;
  for( uint32_t i = 0; i < num_channel; i++ )
  {
    const float val = i * 1.0F;
    gamma_sum += val;
    spectrum.push_back(val);
  }
  SpecUtils_Measurement_set_gamma_counts(m, &(spectrum[0]), num_channel, gamma_live_time, real_time );
  
  const double returned_gamma_sum = SpecUtils_Measurement_gamma_count_sum(m);
  CHECK( fabs(gamma_sum - returned_gamma_sum) < 0.001 );
  
  const float returned_real_time = SpecUtils_Measurement_real_time(m);
  CHECK_EQ( returned_real_time, real_time );
  
  const float returned_live_time = SpecUtils_Measurement_live_time(m);
  CHECK_EQ( returned_live_time, gamma_live_time );
  
  CHECK( !SpecUtils_Measurement_contained_neutron(m) );
  
  
  const float neutron_live_time = real_time - 1.2f;
  const float num_neutron_counts[2] = {id + 99.0F, id + 1.0f};
  const size_t num_neut_tubes = sizeof(num_neutron_counts) / sizeof(num_neutron_counts[0]);
  double neut_sum = 0.0;
  for( size_t i = 0; i < num_neut_tubes; ++i )
    neut_sum += num_neutron_counts[i];
  
  SpecUtils_Measurement_set_neutron_counts( m, num_neutron_counts, num_neut_tubes, neutron_live_time );
  
  CHECK( SpecUtils_Measurement_contained_neutron(m) );
  
  const float returned_neut_live_time = SpecUtils_Measurement_neutron_live_time(m);
  CHECK_EQ( returned_neut_live_time, neutron_live_time );
  const double return_neut_sum = SpecUtils_Measurement_neutron_count_sum(m);
  CHECK_EQ( return_neut_sum, neut_sum );
  
  
  {// Begin quick check to make sure invalid energy calibrations are rejected
    SpecUtils_EnergyCal *invalid_cal = SpecUtils_EnergyCal_create();
    const float invalid_cal_coefs[] = {-0.1f, -1.2f };
    const bool valid_cal = SpecUtils_EnergyCal_set_polynomial( invalid_cal, num_channel, invalid_cal_coefs, 2, NULL, 0 );
    CHECK( !valid_cal );
    SpecUtils_EnergyCal_destroy( invalid_cal );
  }// End quick check to make sure invalid energy calibrations are rejected
  
  
  const float cal_coefs[] = {-0.1f, 1.2f, -0.0001f };
  const uint32_t num_cal_coefs = sizeof(cal_coefs) / sizeof(cal_coefs[0]);
  float upper_energy = 0;
  for( uint32_t i = 0; i < num_cal_coefs; ++i )
    upper_energy += cal_coefs[i]*std::pow(1.0f*num_channel,1.0f*i);
  
  const uint32_t number_dev_pairs = 10;
  float dev_pairs[2*number_dev_pairs] = {0.0f};
  for (size_t i = 0; i < number_dev_pairs; i++)
  {
    const float energy = i * upper_energy / number_dev_pairs;
    const float offset = i; //TODO: come up with a better slightly random offset energy
    dev_pairs[i*2] = energy;
    dev_pairs[i*2 + 1] = offset;
  }
  
  
  SpecUtils_EnergyCal *cal = SpecUtils_EnergyCal_create();
  const bool valid_cal = SpecUtils_EnergyCal_set_polynomial( cal, num_channel, cal_coefs, num_cal_coefs, dev_pairs, number_dev_pairs );
  CHECK( valid_cal );

  // This next line will make it so we MUST NOT call destroy on `cal`
  SpecUtils_CountedRef_EnergyCal *cal_ref = SpecUtils_EnergyCal_make_counted_ref(cal);
  CHECK_EQ( SpecUtils_EnergyCal_ptr_from_ref(cal_ref), cal );
  
  SpecUtils_Measurement_set_energy_calibration(m, cal_ref);
  
  //We still need to cleanup the counted ref though
  SpecUtils_CountedRef_EnergyCal_destroy( cal_ref );
  
  //The original `cal` object is still valid, and living in memory; SpecUtils::Measurement now has
  //  a counted ref to the object in memory, that it owns (really a c++ shared_ptr is used).
  
  // Now that we have set the energy calibration, we can sum over an energy range
  const double returned_gamma_integral = SpecUtils_Measurement_gamma_integral(m, -10000.0f, 10000000.0f );
  CHECK( fabs(gamma_sum - returned_gamma_integral) < 0.001 );
  
  return m;
}


TEST_CASE( "TestCWrapperCreateAndModifyFile" )
{
  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );
  
  const int ids[] = { 1, 4, 5 };
  const char *det_names[] = { "Aa1", "Ba1", "SomeOtherName" };
  char tags[] = { ' ', '\0', 'K' };
  
  double gamma_sum = 0.0, neutron_sum = 0.0;
  
  for( const int meas_id : ids )
  {
    for( const char *det_name : det_names )
    {
      for( const char tag : tags )
      {
        SpecUtils_Measurement *meas = make_measurement( meas_id, det_name, tag );
        REQUIRE( meas );
        
        gamma_sum += SpecUtils_Measurement_gamma_count_sum(meas);
        neutron_sum += SpecUtils_Measurement_neutron_count_sum(meas);
        
        const bool do_cleanup_now = false;
        SpecUtils_SpecFile_add_measurement(specfile, meas, do_cleanup_now);
      }//for( const char tag : tags )
    }//for( const char *det_name : det_names )
  }//for( const int meas_id : ids )
  
  const bool dont_change_sample_numbers = false;
  const bool reorder_by_time = false;
  SpecUtils_SpecFile_cleanup( specfile, dont_change_sample_numbers, reorder_by_time );
  
  uint32_t meas_index = 0;
  for( const int meas_id : ids )
  {
    for( const char *det_name : det_names )
    {
      for( const char tag : tags )
      {
        const SpecUtils_Measurement *m = SpecUtils_SpecFile_get_measurement_by_index(specfile, meas_index);
        REQUIRE( !!m );
        CHECK_EQ( std::string(det_name), std::string(SpecUtils_Measurement_detector_name(m)) );
        CHECK_EQ( tag, SpecUtils_Measurement_pcf_tag(m) );
        
        meas_index += 1;
      }//for( const char tag : tags )
    }//for( const char *det_name : det_names )
  }//for( const int meas_id : ids )

  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperCreateAndModifyFile" )


// Helper: a measurement we own, with `nchannel` channels, and (if nchannel > 1) a linear energy calibration.
static SpecUtils_Measurement *make_simple_measurement( const char *det_name, const int sample_num,
                                                       const uint32_t nchannel )
{
  SpecUtils_Measurement *m = SpecUtils_Measurement_create();
  REQUIRE( m );
  SpecUtils_Measurement_set_detector_name( m, det_name );
  SpecUtils_Measurement_set_sample_number( m, sample_num );

  if( nchannel )
  {
    const std::vector<float> counts( nchannel, 1.0f );
    SpecUtils_Measurement_set_gamma_counts( m, counts.data(), nchannel, 10.0f, 11.0f );
  }

  if( nchannel > 1 )
  {
    SpecUtils_EnergyCal *cal = SpecUtils_EnergyCal_create();
    const float coefs[] = { 0.0f, 3.0f };
    CHECK( SpecUtils_EnergyCal_set_polynomial( cal, nchannel, coefs, 2, NULL, 0 ) );
    SpecUtils_CountedRef_EnergyCal *ref = SpecUtils_EnergyCal_make_counted_ref( cal );
    REQUIRE( ref );
    CHECK( SpecUtils_Measurement_set_energy_calibration( m, ref ) );
    SpecUtils_CountedRef_EnergyCal_destroy( ref );
  }

  return m;
}//make_simple_measurement(...)


TEST_CASE( "TestCWrapperEnergyCalErrors" )
{
  // A default calibration is `InvalidEquationType`: the C++ functions throw, which must not cross the C ABI.
  SpecUtils_EnergyCal *cal = SpecUtils_EnergyCal_create();
  REQUIRE( cal );
  CHECK( !SpecUtils_EnergyCal_valid( cal ) );
  CHECK_EQ( SpecUtils_EnergyCal_lower_energy( cal ), -999.9f );
  CHECK_EQ( SpecUtils_EnergyCal_upper_energy( cal ), -999.9f );
  CHECK_EQ( SpecUtils_EnergyCal_channel_for_energy( cal, 661.7 ), -999.9 );
  CHECK_EQ( SpecUtils_EnergyCal_energy_for_channel( cal, 10.0 ), -999.9 );

  // A lower-channel-energy calibration throws for out-of-range inputs.
  const float lower_energies[] = { 10.0f, 20.0f, 30.0f, 40.0f, 50.0f };
  REQUIRE( SpecUtils_EnergyCal_set_lower_channel_energy( cal, 4, 5, lower_energies ) );
  CHECK_EQ( SpecUtils_EnergyCal_lower_energy( cal ), 10.0f );
  CHECK_EQ( SpecUtils_EnergyCal_upper_energy( cal ), 50.0f );
  CHECK( fabs(SpecUtils_EnergyCal_channel_for_energy( cal, 25.0 ) - 1.5) < 1.0E-6 );
  CHECK( fabs(SpecUtils_EnergyCal_energy_for_channel( cal, 1.5 ) - 25.0) < 1.0E-6 );
  CHECK_EQ( SpecUtils_EnergyCal_channel_for_energy( cal, 0.0 ), -999.9 );
  CHECK_EQ( SpecUtils_EnergyCal_channel_for_energy( cal, 1000.0 ), -999.9 );
  CHECK_EQ( SpecUtils_EnergyCal_energy_for_channel( cal, -1.0 ), -999.9 );
  CHECK_EQ( SpecUtils_EnergyCal_energy_for_channel( cal, 100.0 ), -999.9 );
  SpecUtils_EnergyCal_destroy( cal );

  // A measurement without an energy calibration (e.g., neutron-only) has an invalid calibration.
  SpecUtils_Measurement *m = SpecUtils_Measurement_create();
  REQUIRE( m );
  const SpecUtils_EnergyCal *meas_cal = SpecUtils_Measurement_energy_calibration( m );
  REQUIRE( meas_cal );
  CHECK_EQ( SpecUtils_EnergyCal_type( meas_cal ), SpecUtils_EnergyCal_InvalidEquationType );
  CHECK_EQ( SpecUtils_EnergyCal_channel_for_energy( meas_cal, 661.7 ), -999.9 );
  CHECK_EQ( SpecUtils_EnergyCal_lower_energy( meas_cal ), -999.9f );

  // A calibration owned by a Measurement can not be destroyed, modified, or adopted by a counted-ref.
  SpecUtils_EnergyCal *meas_cal_nonconst = (SpecUtils_EnergyCal *)meas_cal;
  SpecUtils_EnergyCal_destroy( meas_cal_nonconst ); //Detected and ignored
  const float coefs[] = { 0.0f, 3.0f };
  CHECK( !SpecUtils_EnergyCal_set_polynomial( meas_cal_nonconst, 16, coefs, 2, NULL, 0 ) );
  CHECK( SpecUtils_EnergyCal_make_counted_ref( meas_cal_nonconst ) == NULL );
  CHECK_EQ( SpecUtils_EnergyCal_type( SpecUtils_Measurement_energy_calibration( m ) ),
           SpecUtils_EnergyCal_InvalidEquationType );

  SpecUtils_Measurement_destroy( m );

  // NULL is a no-op for destroy functions
  SpecUtils_EnergyCal_destroy( NULL );
  SpecUtils_CountedRef_EnergyCal_destroy( NULL );

  // A counted-ref to a default calibration is usable, but invalid.
  SpecUtils_CountedRef_EnergyCal *default_ref = SpecUtils_CountedRef_EnergyCal_create();
  REQUIRE( default_ref );
  CHECK_EQ( SpecUtils_EnergyCal_lower_energy( SpecUtils_EnergyCal_ptr_from_ref( default_ref ) ), -999.9f );
  SpecUtils_CountedRef_EnergyCal_destroy( default_ref );
}//TEST_CASE( "TestCWrapperEnergyCalErrors" )


TEST_CASE( "TestCWrapperEnergyCalOwnership" )
{
  const uint32_t nchannel = 1024;
  SpecUtils_Measurement *m = make_simple_measurement( "Det1", 1, nchannel );

  SpecUtils_EnergyCal *cal = SpecUtils_EnergyCal_create();
  const float coefs[] = { 0.0f, 3.0f };
  REQUIRE( SpecUtils_EnergyCal_set_polynomial( cal, nchannel, coefs, 2, NULL, 0 ) );

  SpecUtils_CountedRef_EnergyCal *ref = SpecUtils_EnergyCal_make_counted_ref( cal );
  REQUIRE( ref );
  CHECK_EQ( SpecUtils_EnergyCal_ptr_from_ref( ref ), cal ); //No copy is made

  // Can only be made into a counted-ref once (a second would be a second, independent, owner).
  CHECK( SpecUtils_EnergyCal_make_counted_ref( cal ) == NULL );

  // The calibration can still be filled out, or changed, after making the counted-ref.
  const float other_coefs[] = { 0.0f, 1.0f };
  CHECK( SpecUtils_EnergyCal_set_polynomial( cal, 16, other_coefs, 2, NULL, 0 ) );
  CHECK_EQ( SpecUtils_EnergyCal_number_channels( SpecUtils_EnergyCal_ptr_from_ref( ref ) ), 16 );
  CHECK( SpecUtils_EnergyCal_set_polynomial( cal, nchannel, other_coefs, 2, NULL, 0 ) );

  REQUIRE( SpecUtils_Measurement_set_energy_calibration( m, ref ) );

  // Once a measurement uses it, it can be changed as long as the number of channels stays the same (which
  //  the measurement relies on), but it can not be destroyed.
  CHECK( SpecUtils_EnergyCal_set_polynomial( cal, nchannel, coefs, 2, NULL, 0 ) );
  CHECK( !SpecUtils_EnergyCal_set_polynomial( cal, 16, other_coefs, 2, NULL, 0 ) );
  CHECK( !SpecUtils_EnergyCal_set_full_range_fraction( cal, 16, other_coefs, 2, NULL, 0 ) );
  const float lower_energies[] = { 10.0f, 20.0f, 30.0f };
  CHECK( !SpecUtils_EnergyCal_set_lower_channel_energy( cal, 2, 3, lower_energies ) );
  SpecUtils_EnergyCal_destroy( cal ); //Detected and ignored

  CHECK_EQ( SpecUtils_EnergyCal_number_channels( cal ), nchannel );
  CHECK_EQ( SpecUtils_EnergyCal_number_channels( SpecUtils_Measurement_energy_calibration( m ) ), nchannel );

  {// A default constructed counted-ref can be filled out; and channel count is still protected after ref is gone.
    SpecUtils_CountedRef_EnergyCal *empty_ref = SpecUtils_CountedRef_EnergyCal_create();
    SpecUtils_EnergyCal *empty_cal = (SpecUtils_EnergyCal *)SpecUtils_EnergyCal_ptr_from_ref( empty_ref );
    REQUIRE( empty_cal );
    CHECK( SpecUtils_EnergyCal_set_polynomial( empty_cal, nchannel, coefs, 2, NULL, 0 ) );
    SpecUtils_Measurement *m2 = make_simple_measurement( "Det2", 1, nchannel );
    CHECK( SpecUtils_Measurement_set_energy_calibration( m2, empty_ref ) );
    SpecUtils_CountedRef_EnergyCal_destroy( empty_ref );
    CHECK( !SpecUtils_EnergyCal_set_polynomial( empty_cal, 16, coefs, 2, NULL, 0 ) );
    CHECK( SpecUtils_EnergyCal_set_polynomial( empty_cal, nchannel, other_coefs, 2, NULL, 0 ) );
    SpecUtils_Measurement_destroy( m2 );
  }
  const float * const bounds = SpecUtils_Measurement_energy_bounds( m );
  REQUIRE( bounds );
  CHECK( fabs(bounds[nchannel] - 3.0f*nchannel) < 0.01f );

  // Const-correct: the const counted-ref from a measurement can be passed straight back in.
  const SpecUtils_CountedRef_EnergyCal *meas_ref = SpecUtils_Measurement_energy_calibration_ref( m );
  REQUIRE( meas_ref );
  CHECK_EQ( SpecUtils_EnergyCal_ptr_from_ref( meas_ref ), cal );
  CHECK( SpecUtils_Measurement_rebin( m, meas_ref ) );
  SpecUtils_CountedRef_EnergyCal_destroy( meas_ref );

  SpecUtils_CountedRef_EnergyCal_destroy( ref );
  CHECK( fabs(SpecUtils_EnergyCal_upper_energy( cal ) - 3.0f*nchannel) < 0.01f ); //Still alive via `m`

  // NULL inputs
  CHECK( !SpecUtils_Measurement_rebin( NULL, meas_ref ) );
  CHECK( !SpecUtils_Measurement_rebin( m, NULL ) );
  CHECK( !SpecUtils_Measurement_set_energy_calibration( NULL, meas_ref ) );
  CHECK( !SpecUtils_Measurement_set_energy_calibration( m, NULL ) );
  CHECK( SpecUtils_EnergyCal_make_counted_ref( NULL ) == NULL );
  CHECK( !SpecUtils_EnergyCal_set_polynomial( NULL, 16, coefs, 2, NULL, 0 ) );

  SpecUtils_Measurement_destroy( m );
}//TEST_CASE( "TestCWrapperEnergyCalOwnership" )


TEST_CASE( "TestCWrapperSumMeasurements" )
{
  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );

  const uint32_t nchannel = 64;
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Aa1", 1, nchannel ), false ) );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Ba1", 1, nchannel ), false ) );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Aa1", 2, nchannel ), false ) );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Ba1", 2, nchannel ), false ) );
  SpecUtils_SpecFile_cleanup( specfile, true, false );
  REQUIRE_EQ( SpecUtils_SpecFile_number_measurements( specfile ), 4 );

  const int samples[] = { 1, 2 };
  const char *dets[] = { "Aa1", "Ba1" };

  SpecUtils_Measurement *sum = SpecUtils_SpecFile_sum_measurements( specfile, samples, 2, dets, 2 );
  REQUIRE( sum );
  CHECK( fabs(SpecUtils_Measurement_gamma_count_sum( sum ) - 4.0*nchannel) < 1.0E-6 );
  SpecUtils_Measurement_destroy( sum );

  // Invalid input returns NULL, instead of a C++ exception crossing the C ABI (or a debug assert)
  const char *bad_dets[] = { "NoSuchDet" };
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, samples, 2, bad_dets, 1 ) == NULL );
  const int bad_samples[] = { 1, 1000 };
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, bad_samples, 2, dets, 2 ) == NULL );
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, samples, 0, dets, 2 ) == NULL );
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, samples, 2, dets, 0 ) == NULL );
  const char *null_det[] = { "Aa1", NULL };
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, samples, 2, null_det, 2 ) == NULL );
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, NULL, 2, dets, 2 ) == NULL );
  CHECK( SpecUtils_SpecFile_sum_measurements( specfile, samples, 2, NULL, 2 ) == NULL );

  // The sum is ours, so can be added to a file
  sum = SpecUtils_SpecFile_sum_measurements( specfile, samples, 1, dets, 1 );
  REQUIRE( sum );
  SpecUtils_Measurement_set_sample_number( sum, 10 );
  CHECK( SpecUtils_SpecFile_add_measurement( specfile, sum, true ) );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( specfile ), 5 );

  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperSumMeasurements" )


TEST_CASE( "TestCWrapperMeasurementOwnership" )
{
  SpecUtils_SpecFile *file1 = SpecUtils_SpecFile_create();
  SpecUtils_SpecFile *file2 = SpecUtils_SpecFile_create();
  REQUIRE( file1 );
  REQUIRE( file2 );

  SpecUtils_Measurement *m = make_simple_measurement( "Det1", 1, 32 );
  REQUIRE( SpecUtils_SpecFile_add_measurement( file1, m, true ) );

  // Adding the same measurement again (to any file) would give it a second owner; this is detected.
  CHECK( !SpecUtils_SpecFile_add_measurement( file1, m, true ) );
  CHECK( !SpecUtils_SpecFile_add_measurement( file2, m, true ) );
  CHECK( !SpecUtils_SpecFile_add_measurement( file2, m, false ) );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 1 );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( file2 ), 0 );
  CHECK( !SpecUtils_SpecFile_add_measurement( file2, NULL, true ) );
  CHECK( !SpecUtils_SpecFile_add_measurement( NULL, m, true ) );

  const SpecUtils_Measurement *file_meas = SpecUtils_SpecFile_get_measurement_by_index( file1, 0 );
  REQUIRE( file_meas == m );
  const double gamma_sum = SpecUtils_Measurement_gamma_count_sum( file_meas );

  // Destroying a measurement a file owns is detected, and ignored.
  SpecUtils_Measurement_destroy( (SpecUtils_Measurement *)file_meas );
  CHECK_EQ( SpecUtils_Measurement_gamma_count_sum( file_meas ), gamma_sum );

  // A clone is ours, so can be added to another file
  SpecUtils_Measurement *copy = SpecUtils_Measurement_clone( file_meas );
  REQUIRE( copy );
  CHECK( copy != file_meas );
  CHECK( SpecUtils_SpecFile_add_measurement( file2, copy, true ) );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( file2 ), 1 );

  // Removing a measurement a file doesnt own returns false (and must not assert in debug builds)
  CHECK( !SpecUtils_SpecFile_remove_measurement( file2, file_meas, true ) );
  CHECK( !SpecUtils_SpecFile_remove_measurement( file1, NULL, true ) );

  // Remove while holding a counted ref; the old header said to then destroy the removed measurement,
  //  which would have been a double-free - that is now detected and ignored.
  const SpecUtils_CountedRef_Measurement *ref = SpecUtils_SpecFile_get_measurement_ref_by_index( file1, 0 );
  REQUIRE( ref );
  CHECK( SpecUtils_SpecFile_remove_measurement( file1, file_meas, true ) );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 0 );
  SpecUtils_Measurement_destroy( (SpecUtils_Measurement *)file_meas );
  CHECK_EQ( SpecUtils_Measurement_gamma_count_sum( SpecUtils_Measurement_ptr_from_ref( ref ) ), gamma_sum );

  // ... and a removed measurement can not be re-added (the counted-ref still co-owns it); clone it instead.
  CHECK( !SpecUtils_SpecFile_add_measurement( file1, (SpecUtils_Measurement *)SpecUtils_Measurement_ptr_from_ref( ref ), true ) );
  SpecUtils_CountedRef_Measurement_destroy( ref );
  SpecUtils_CountedRef_Measurement_destroy( NULL );

  // remove_measurements: duplicates in the input are only removed once
  {
    const SpecUtils_Measurement *only_meas = SpecUtils_SpecFile_get_measurement_by_index( file2, 0 );
    REQUIRE( only_meas );
    const SpecUtils_Measurement *to_remove[] = { only_meas, only_meas };
    CHECK( SpecUtils_SpecFile_remove_measurements( file2, to_remove, 2 ) );
    CHECK_EQ( SpecUtils_SpecFile_number_measurements( file2 ), 0 );
  }

  // remove_measurements: if any measurement isnt in the file, nothing is removed
  {
    REQUIRE( SpecUtils_SpecFile_add_measurement( file1, make_simple_measurement( "Det1", 1, 32 ), true ) );
    REQUIRE( SpecUtils_SpecFile_add_measurement( file1, make_simple_measurement( "Det2", 1, 32 ), true ) );
    REQUIRE( SpecUtils_SpecFile_add_measurement( file2, make_simple_measurement( "Det1", 1, 32 ), true ) );
    REQUIRE_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 2 );

    const SpecUtils_Measurement *to_remove[] = {
      SpecUtils_SpecFile_get_measurement_by_index( file1, 0 ),
      SpecUtils_SpecFile_get_measurement_by_index( file2, 0 )
    };
    CHECK( !SpecUtils_SpecFile_remove_measurements( file1, to_remove, 2 ) );
    CHECK_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 2 );

    const SpecUtils_Measurement *null_remove[] = { SpecUtils_SpecFile_get_measurement_by_index( file1, 0 ), NULL };
    CHECK( !SpecUtils_SpecFile_remove_measurements( file1, null_remove, 2 ) );
    CHECK_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 2 );

    CHECK( SpecUtils_SpecFile_remove_measurements( file1, NULL, 0 ) );
    CHECK( !SpecUtils_SpecFile_remove_measurements( file1, NULL, 1 ) );

    CHECK( SpecUtils_SpecFile_remove_measurements( file1, to_remove, 1 ) );
    CHECK_EQ( SpecUtils_SpecFile_number_measurements( file1 ), 1 );
  }

  SpecUtils_Measurement_destroy( NULL );
  SpecUtils_SpecFile_destroy( NULL );
  SpecUtils_SpecFile_destroy( file1 );
  SpecUtils_SpecFile_destroy( file2 );
}//TEST_CASE( "TestCWrapperMeasurementOwnership" )


TEST_CASE( "TestCWrapperNumGammaChannelsIsMax" )
{
  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );

  // `SpecFile::num_gamma_channels()` returns the first channel count > 6; the C API promises the maximum.
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Aa1", 1, 1024 ), false ) );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Ba1", 1, 4096 ), false ) );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Ca1", 1, 512 ), false ) );
  SpecUtils_SpecFile_cleanup( specfile, true, false );

  CHECK_EQ( SpecUtils_SpecFile_number_gamma_channels( specfile ), 4096 );

  const uint32_t nmeas = SpecUtils_SpecFile_number_measurements( specfile );
  REQUIRE_EQ( nmeas, 3 );
  for( uint32_t i = 0; i < nmeas; ++i )
  {
    const SpecUtils_Measurement *m = SpecUtils_SpecFile_get_measurement_by_index( specfile, i );
    REQUIRE( m );
    CHECK( SpecUtils_Measurement_number_gamma_channels( m ) <= SpecUtils_SpecFile_number_gamma_channels( specfile ) );
  }

  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperNumGammaChannelsIsMax" )


TEST_CASE( "TestCWrapperEnumsAndFileIO" )
{
  // The C enum values are fixed, independent of build options (and match the Java bindings ordinals).
  CHECK_EQ( (int)SpecUtils_Parser_Asc, 25 );
  CHECK_EQ( (int)SpecUtils_Parser_Uri, 26 );
  CHECK_EQ( (int)SpecUtils_Parser_Mpa, 27 );
  CHECK_EQ( (int)SpecUtils_Parser_Auto, 28 );
  CHECK_EQ( (int)SpecUtils_Parser_Root, 29 );
  CHECK_EQ( (int)SpecUtils_SaveAsAsc, 14 );
  CHECK_EQ( (int)SpecUtils_SaveAsHtmlD3, 15 );
  CHECK_EQ( (int)SpecUtils_SaveAsTemplate, 16 );
  CHECK_EQ( (int)SpecUtils_SaveAsUri, 17 );
  CHECK_EQ( (int)SpecUtils_SaveAsNumTypes, 18 );

  const std::string input_filename = find_test_spectrum_file();
  REQUIRE( !input_filename.empty() );

  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );

  CHECK( !SpecFile_load_file( specfile, NULL ) );
  CHECK( !SpecFile_load_file( NULL, input_filename.c_str() ) );
  CHECK( !SpecFile_load_file_from_format( specfile, input_filename.c_str(), (enum SpecUtils_ParserType)99 ) );
  CHECK( !SpecFile_load_file_from_format( specfile, input_filename.c_str(), (enum SpecUtils_ParserType)-1 ) );
  CHECK( !SpecFile_load_file_from_format( specfile, input_filename.c_str(), SpecUtils_Parser_Mpa ) );

  REQUIRE( SpecFile_load_file_from_format( specfile, input_filename.c_str(), SpecUtils_Parser_Auto ) );
  const uint32_t nmeas = SpecUtils_SpecFile_number_measurements( specfile );
  CHECK( nmeas >= 1 );

  // Write to a new file
  const std::string outname = SpecUtils::temp_file_name( "test_c_interface_out_%%%%-%%%%", SpecUtils::temp_dir() ) + ".n42";
  REQUIRE( !SpecUtils::is_file( outname ) );

  CHECK( !SpecUtils_write_to_file( specfile, outname.c_str(), SpecUtils_SaveAsNumTypes ) );
  CHECK( !SpecUtils_write_to_file( specfile, outname.c_str(), (enum SpecUtils_SaveSpectrumAsType)99 ) );
  CHECK( !SpecUtils::is_file( outname ) );

  REQUIRE( SpecUtils_write_to_file( specfile, outname.c_str(), SpecUtils_SaveAsN42_2012 ) );
  REQUIRE( SpecUtils::is_file( outname ) );
  const size_t orig_size = SpecUtils::file_size( outname );
  CHECK( orig_size > 0 );

  // Writing to an existing file fails, and leaves the existing file untouched.
  CHECK( !SpecUtils_write_to_file( specfile, outname.c_str(), SpecUtils_SaveAsCsv ) );
  CHECK( SpecUtils::is_file( outname ) );
  CHECK_EQ( SpecUtils::file_size( outname ), orig_size );

  // And the written file can be read back, with the specific format
  SpecUtils_SpecFile *readback = SpecUtils_SpecFile_create();
  CHECK( SpecFile_load_file_from_format( readback, outname.c_str(), SpecUtils_Parser_N42_2012 ) );
  CHECK_EQ( SpecUtils_SpecFile_number_measurements( readback ), nmeas );
  SpecUtils_SpecFile_destroy( readback );

  SpecUtils::remove_file( outname );

  CHECK( !set_energy_calibration_from_CALp_file( specfile, NULL ) );
  CHECK( !set_energy_calibration_from_CALp_file( specfile, "/no/such/file.CALp" ) );

  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperEnumsAndFileIO" )


TEST_CASE( "TestCWrapperMeasurementSetters" )
{
  SpecUtils_Measurement *m = SpecUtils_Measurement_create();
  REQUIRE( m );

  // Position time is distinct from start time
  const int64_t start_usec = 1000000000000000LL, pos_usec = 1500000000000000LL;
  SpecUtils_Measurement_set_start_time_usecs( m, start_usec );
  SpecUtils_Measurement_set_position( m, -121.758858, 37.675911, pos_usec );
  const SpecUtils_Measurement * const const_m = m;
  CHECK_EQ( SpecUtils_Measurement_start_time_usecs( const_m ), start_usec ); //takes a const pointer
  CHECK_EQ( SpecUtils_Measurement_position_time_microsec( m ), pos_usec );
  CHECK( SpecUtils_Measurement_has_gps_info( m ) );

  // A valid date string sets the start time; an invalid one clears it.
  CHECK( SpecUtils_Measurement_set_start_time_str( m, "2014-04-14T14:12:01.621543" ) );
  CHECK( SpecUtils_Measurement_start_time_usecs( m ) != 0 );
  CHECK( SpecUtils_Measurement_start_time_usecs( m ) != start_usec );
  CHECK( !SpecUtils_Measurement_set_start_time_str( m, "Invalid str" ) );
  CHECK_EQ( SpecUtils_Measurement_start_time_usecs( m ), 0 );
  CHECK( !SpecUtils_Measurement_set_start_time_str( m, NULL ) );
  CHECK_EQ( SpecUtils_Measurement_start_time_usecs( m ), 0 );

  // Clearing a non-existent description or source string doesnt add an empty remark
  CHECK_EQ( SpecUtils_Measurement_number_remarks( m ), 0 );
  SpecUtils_Measurement_set_description( m, "" );
  SpecUtils_Measurement_set_source_string( m, "" );
  SpecUtils_Measurement_set_description( m, NULL );
  CHECK_EQ( SpecUtils_Measurement_number_remarks( m ), 0 );
  SpecUtils_Measurement_set_description( m, "Some description" );
  SpecUtils_Measurement_set_source_string( m, "Cs137" );
  CHECK_EQ( SpecUtils_Measurement_number_remarks( m ), 2 );
  CHECK_EQ( std::string( SpecUtils_Measurement_description( m ) ), "Some description" );
  CHECK_EQ( std::string( SpecUtils_Measurement_source_string( m ) ), "Cs137" );
  SpecUtils_Measurement_set_description( m, "" );
  SpecUtils_Measurement_set_source_string( m, "" );
  CHECK_EQ( SpecUtils_Measurement_number_remarks( m ), 0 );

  // NULL title is allowed (and must not assert)
  SpecUtils_Measurement_set_title( m, NULL );
  CHECK_EQ( std::string( SpecUtils_Measurement_title( m ) ), "" );

  // Remarks: NULL entries are skipped, and (NULL,0) clears
  const char *remarks[] = { "first", NULL, "second" };
  SpecUtils_Measurement_set_remarks( m, remarks, 3 );
  REQUIRE_EQ( SpecUtils_Measurement_number_remarks( m ), 2 );
  CHECK_EQ( std::string( SpecUtils_Measurement_remark( m, 1 ) ), "second" );
  SpecUtils_Measurement_set_remarks( m, NULL, 0 );
  CHECK_EQ( SpecUtils_Measurement_number_remarks( m ), 0 );

  // A measurement with gamma counts but no energy calibration gets a parse warning when cleaned up in a
  //  file with a calibrated measurement from the same detector; check clone and set_equal keep the warnings.
  SpecUtils_SpecFile *specfile = SpecUtils_SpecFile_create();
  REQUIRE( specfile );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, make_simple_measurement( "Det1", 1, 128 ), false ) );
  const std::vector<float> counts( 128, 2.0f );
  SpecUtils_Measurement_set_gamma_counts( m, counts.data(), 128, 10.0f, 10.0f );
  SpecUtils_Measurement_set_detector_name( m, "Det1" );
  SpecUtils_Measurement_set_sample_number( m, 2 );
  REQUIRE( SpecUtils_SpecFile_add_measurement( specfile, m, true ) );
  const SpecUtils_Measurement * const file_meas = SpecUtils_SpecFile_get_measurement_by_sample_det( specfile, 2, "Det1" );
  REQUIRE( file_meas == m );
  const uint32_t nwarnings = SpecUtils_Measurement_number_parse_warnings( file_meas );
  CHECK( nwarnings > 0 );

  SpecUtils_Measurement *copy = SpecUtils_Measurement_clone( file_meas );
  REQUIRE( copy );
  CHECK_EQ( SpecUtils_Measurement_number_parse_warnings( copy ), nwarnings );

  SpecUtils_Measurement *assigned = SpecUtils_Measurement_create();
  SpecUtils_Measurement_set_equal( assigned, file_meas );
  CHECK_EQ( SpecUtils_Measurement_number_parse_warnings( assigned ), nwarnings );
  CHECK_EQ( SpecUtils_Measurement_gamma_count_sum( assigned ), SpecUtils_Measurement_gamma_count_sum( file_meas ) );

  // File-level remarks and parse warnings: NULL entries skipped, and (NULL,0) clears
  const char *file_remarks[] = { NULL, "a remark" };
  SpecUtils_SpecFile_set_remarks( specfile, file_remarks, 2 );
  REQUIRE_EQ( SpecUtils_SpecFile_number_remarks( specfile ), 1 );
  CHECK_EQ( std::string( SpecUtils_SpecFile_remark( specfile, 0 ) ), "a remark" );
  SpecUtils_SpecFile_set_remarks( specfile, NULL, 0 );
  CHECK_EQ( SpecUtils_SpecFile_number_remarks( specfile ), 0 );
  SpecUtils_SpecFile_set_parse_warnings( specfile, file_remarks, 2 );
  CHECK_EQ( SpecUtils_SpecFile_number_parse_warnings( specfile ), 1 );
  SpecUtils_SpecFile_set_parse_warnings( specfile, NULL, 0 );
  CHECK_EQ( SpecUtils_SpecFile_number_parse_warnings( specfile ), 0 );

  const char *meas_remarks[] = { "r1", NULL };
  CHECK( SpecUtils_SpecFile_set_measurement_remarks( specfile, meas_remarks, 2, file_meas ) );
  CHECK_EQ( SpecUtils_Measurement_number_remarks( file_meas ), 1 );

  // SpecFile setters on a measurement the file doesnt own fail
  CHECK( !SpecUtils_SpecFile_set_measurement_live_time( specfile, 5.0f, copy ) );
  CHECK( SpecUtils_SpecFile_set_measurement_live_time( specfile, 5.0f, file_meas ) );
  CHECK_EQ( SpecUtils_Measurement_live_time( file_meas ), 5.0f );

  SpecUtils_Measurement_destroy( copy );
  SpecUtils_Measurement_destroy( assigned );
  SpecUtils_SpecFile_destroy( specfile );
}//TEST_CASE( "TestCWrapperMeasurementSetters" )
