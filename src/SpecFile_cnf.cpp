/**
 SpecUtils: a library to parse, save, and manipulate gamma spectrum data files.
 Copyright (C) 2016 William Johnson
 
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

#include "SpecUtils_config.h"

#include <array>
#include <cmath>
#include <cctype>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <numeric>
#include <iostream>
#include <stdexcept>
#include <algorithm>
#include <functional>

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include <zlib.h>
#endif

#include "3rdparty/date/include/date/date.h"

#include "SpecUtils/CAMIO.h"
#include "SpecUtils/DateTime.h"
#include "SpecUtils/SpecFile.h"
#include "SpecUtils/ParseUtils.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/EnergyCalibration.h"
#include "SpecUtils/SpecFile_location.h"

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include "SpecUtils/UriSpectrum.h"
#endif

using namespace std;

namespace
{
  /** Genie 2000 is Windows-only, and stores text in the system code page; for Western European
   languages that is Windows-1252 (e.g., "configuraci\xF3n" from a Spanish system).  So text that
   isnt valid UTF-8 is converted from Windows-1252, and text that is (including ASCII) is unchanged.
   */
  string cnf_text_to_utf8( const string &text )
  {
    return SpecUtils::cp1252_to_utf8( text );
  }
}//namespace


namespace SpecUtils
{
bool SpecFile::load_cnf_file( const std::string &filename )
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  reset();
  
#ifdef _WIN32
  ifstream file( convert_from_utf8_to_utf16(filename).c_str(), ios_base::binary|ios_base::in );
#else
  ifstream file( filename.c_str(), ios_base::binary|ios_base::in );
#endif
  if( !file.is_open() )
    return false;
  const bool loaded = load_from_cnf( file );
  if( loaded )
    filename_ = filename;
  
  return loaded;
}//bool load_cnf_file( const std::string &filename );
  
  
void SpecFile::load_cnf_using_reader( CAMInputOutput::CAMIO &reader )
{
  // The Measurement we will place all information into.
  auto meas = std::make_shared<Measurement>();
  
  // get the sample ID
  try
  {
    const string sampleid = SpecUtils::trim_copy( cnf_text_to_utf8( reader.GetSampleTitle() ) );
    meas->title_ = sampleid;
    if( sampleid.size() )
      meas->remarks_.push_back( "Sample ID: " + sampleid );
  }catch( std::exception & )
  {
    // Will get here if no sample title
  }


  try
  {
    // Get the times - they are all in the same datablock, so if one throws, they will all throw.
    meas->start_time_ = reader.GetAquisitionTime();
    meas->real_time_ = reader.GetRealTime();
    meas->live_time_ = reader.GetLiveTime();
  }catch( std::exception &e )
  {
    // Will get here if no time block
  }

  meas->sample_number_ = 1;

  // set the energy calibration
  vector<float> cal_coefs = reader.GetEnergyCalibration();
  
  // get the spectrum
  std::vector<uint32_t> &spec = reader.GetSpectrum(); //Will throw exception if no data
  size_t num_chnanels = spec.size();

#if( PERFORM_DEVELOPER_CHECKS )
  // Cross-check channel count: GetSpectrum reads the uint16 channels allocated in the SPEC block
  //  header, trimmed to the authoritative uint32 count in the ACQP section (offset 0x89).  So
  //  they only disagree if ACQP says more than was allocated - e.g., a file with >32768 channels
  //  where the SPEC header overflowed, or a corrupt file.
  {
    const uint32_t acqp_nchan = reader.GetNumChannelsFromAcqp();
    if( acqp_nchan > 0 && acqp_nchan != static_cast<uint32_t>(num_chnanels) )
    {
      const string msg = "CNF channel count mismatch: SPEC header says "
        + to_string(num_chnanels) + ", ACQP says " + to_string(acqp_nchan);
      log_developer_error( __func__, msg.c_str() );
    }
  }
#endif
  
  // set the energy calibration
  try
  {
    auto newcal = make_shared<EnergyCalibration>();
    newcal->set_polynomial( num_chnanels, cal_coefs, {} );
    meas->energy_calibration_ = newcal;
  }catch( std::exception & )
  {
    size_t last_non_zero = 0;
    bool allZeros = true, valid_floats = true;
    for( size_t i = 0; i < cal_coefs.size(); ++i )
    {
      const float v = cal_coefs[i];
      allZeros = (allZeros && (v == 0.0f));
      valid_floats = (valid_floats && (v > -10000.0f) && (v < 1.0E9f));
      last_non_zero = (v == 0.0f) ? last_non_zero : i;
    }

    // We could check if this is a alpha spectra or not...

    if( !allZeros && !valid_floats )
      throw runtime_error( "Calibration parameters were invalid" );

    if( valid_floats )
    {
      std::string cal;
      for( size_t i = 0; i < (std::min)(last_non_zero + 1, cal_coefs.size()); ++i )
        cal += string(i ? ", " : "") + SpecUtils::printCompact(cal_coefs[i], 5);
      parse_warnings_.push_back( "Energy calibration given in the file is unreasonable: " + cal );
    }
  }//try /catch set calibration
  
  // Try to get the detector info
  string det_name;
  try
  {
    const CAMInputOutput::DetInfo &det_info = reader.GetDetectorInfo();

    if( det_info.MCAType.size() )
      remarks_.push_back( "MCA Type: " + SpecUtils::trim_copy( cnf_text_to_utf8(det_info.MCAType) ) );

    if( det_info.Type.size() )
      remarks_.push_back( "Detector Type: " + cnf_text_to_utf8(det_info.Type) );

    if( !det_info.SerialNo.empty() )
      instrument_id_ = SpecUtils::trim_copy( cnf_text_to_utf8(det_info.SerialNo) );

    det_name = SpecUtils::trim_copy( cnf_text_to_utf8(det_info.Name) );
    if( !det_name.empty() )
      meas->detector_name_ = det_name;
  }catch( std::exception & )
  {
    //Will get here if no detector info
  }//try/catch to get detector info

  // Try to get K-edge densitometry info (for HKED safeguards applications)
  try
  {
    const CAMInputOutput::KEdgeInfo kedge_info = reader.GetKEdgeInfo();
    if( kedge_info.hasInfo )
    {
      if( kedge_info.temperature != 0.0f )
        remarks_.push_back( "K-edge Sample Temperature: " + SpecUtils::printCompact(kedge_info.temperature, 4) + " deg C" );
      if( kedge_info.pathLength != 0.0f )
        remarks_.push_back( "K-edge Path Length: " + SpecUtils::printCompact(kedge_info.pathLength, 4) + " cm" );
      if( kedge_info.u235Enrichment != 0.0f )
        remarks_.push_back( "K-edge Declared U-235 Enrichment: " + SpecUtils::printCompact(kedge_info.u235Enrichment, 4) + " %" );
      if( kedge_info.puAtomicWeight != 0.0f )
        remarks_.push_back( "K-edge Declared Pu Atomic Weight: " + SpecUtils::printCompact(kedge_info.puAtomicWeight, 5) + " g/mol" );
    }
  }catch( std::exception & )
  {
    //Will get here if error reading K-edge info
  }//try/catch to get K-edge info

  // Try to read additional string fields from the SAMP block.
  try
  {
    string sample_id, sample_type, sample_units, sample_geometry, user_name, sample_desc;
    if( reader.GetSampleStrings( sample_id, sample_type, sample_units,
                                  sample_geometry, user_name, sample_desc ) )
    {
      for( string *str : {&sample_id, &sample_type, &sample_units, &sample_geometry, &user_name, &sample_desc} )
        *str = cnf_text_to_utf8( *str );

      if( !sample_id.empty() )
        meas->remarks_.push_back( "Sample Type: " + sample_id );
      if( !sample_type.empty() )
        meas->remarks_.push_back( "Sample Preparation: " + sample_type );
      if( !sample_units.empty() )
        meas->remarks_.push_back( "Sample Units: " + sample_units );
      if( !sample_geometry.empty() )
        meas->remarks_.push_back( "Sample Geometry: " + sample_geometry );
      if( !user_name.empty() )
        measurement_operator_ = user_name;
      if( !sample_desc.empty() )
        meas->remarks_.push_back( "Sample Description: " + sample_desc );
    }
  }catch( std::exception & )
  {
  }

  // convert the int32 counts to floats
  auto channel_data = make_shared<vector<float>>(num_chnanels);
  for( size_t i = 0; i < num_chnanels; ++i )
  {
    
    const float val = static_cast<float>( spec[i] );
    meas->gamma_count_sum_ += val;
    (*channel_data)[i] = val;
  }//set gamma channel data
  
  meas->gamma_counts_ = channel_data;
  
  // fill in any results if they exist
  try
  {
    const vector<CAMInputOutput::Nuclide> &cam_results = reader.GetNuclides();
    if( !cam_results.empty() )
    {
      auto new_det_ana = make_shared<DetectorAnalysis>();
      for (size_t i = 0; i < cam_results.size(); i++)
      {
        DetectorAnalysisResult result;
        float activity = cam_results[i].Activity * 37000; // convert from uCi the CNF default

        //skip over non-detects genie stores the hole nuclide library
        if (activity > 1e-6) 
        {
          result.activity_ = activity;
          result.nuclide_ = SpecUtils::trim_copy( cnf_text_to_utf8(cam_results[i].Name) );
          result.real_time_ = meas->real_time_;
          result.detector_ = det_name;

          new_det_ana->results_.push_back(result);
        }//for (size_t i = 0; i < cam_results.size(); i++)
      }//for (size_t i = 0; i < cam_results.size(); i++)

      detectors_analysis_ = new_det_ana;
    }//if( !cam_results.empty() )
  }catch( std::exception & )
  {

  }//try / catch to fill in any results if they exist

  // Try to read GPS data.
  // EXPERIMENTAL: The GPS field offsets have only been tested with files written by
  //  SpecUtils, and NOT validated against files from Canberra/Mirion Genie 2000.
  try
  {
    double latitude = 0, longitude = 0, gps_speed = 0;
    time_point_t pos_time{};
    if( reader.GetGPSData( latitude, longitude, gps_speed, pos_time ) )
    {
      meas->set_position( longitude, latitude, pos_time );

      if( gps_speed > 0 && meas->location_state() )
      {
        auto loc = make_shared<LocationState>( *meas->location_state() );
        loc->speed_ = static_cast<float>( gps_speed );
        meas->location_ = loc;
      }
    }
  }catch( std::exception & )
  {
  }

  measurements_.push_back( meas );
}//void load_cnf_using_reader( CAMInputOutput::CAMIO &reader )
  
  
bool SpecFile::load_from_cnf( std::istream &input )
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  reset();

  if( !input.good() )
    return false;

  istream::pos_type orig_pos;

  // read the file
  try
  {
    orig_pos = input.tellg();
    input.seekg( 0, ios::end );
    const istream::pos_type eof_pos = input.tellg();
    input.seekg( 0, ios::beg );
    
    const size_t size = static_cast<size_t>( 0 + eof_pos - orig_pos );
    if( size > 64*1024*1024 )
      throw runtime_error( "File too large to be a CNF file" );

    std::vector<byte_type> file_bits(size);
    input.read(reinterpret_cast<char*>(file_bits.data()), size);

    //create the camio object and send it the bits
    CAMInputOutput::CAMIO cam;
    cam.ReadFile(file_bits);

    load_cnf_using_reader( cam );

#if( SpecUtils_ENABLE_URI_SPECTRA )
    load_cnf_embedded_files( cam );
#endif

    cleanup_after_load();
  }catch ( std::exception &e )
  {
    cerr << "Failed CNF: " << e.what() << endl;
    input.clear();
    input.seekg( orig_pos, ios::beg );
    
    reset();
    return false;
  }//try / catch to read the file
  
  return true;
}//bool load_from_cnf( std::istream &input )


#if( SpecUtils_ENABLE_URI_SPECTRA )
void SpecFile::load_cnf_embedded_files( CAMInputOutput::CAMIO &reader )
{
  // Each embedded CNF can embed its own background, so we walk the chain with a loop, rather
  //  than recursion; the count limit guards against a ZIP that (maliciously) contains itself.
  // These limits bound the CPU and memory a crafted file (e.g., a chain of nested, highly
  //  compressed, files) can cause us to use.
  const size_t max_embedded_files = 64;  //Real files have been seen with more than a dozen embedded backgrounds
  const size_t max_embedded_size = 64*1024*1024;
  // Each embedded file is decompressed, parsed, and freed, one at a time, so this mostly bounds
  //  CPU time (real files have been seen with ~13 embedded files of a few MB each).
  const size_t max_total_embedded_size = 256*1024*1024;
  size_t total_embedded_size = 0;

  CAMInputOutput::CAMIO embedded_reader; //Owns the data of the CNF currently being looked at
  CAMInputOutput::CAMIO *current = &reader;
  CAMInputOutput::EmbeddedFile file;
  size_t num_read = 0;

  try
  {
    while( current->GetEmbeddedFile( file ) )
    {
      if( num_read >= max_embedded_files )
        throw runtime_error( "more than " + std::to_string(max_embedded_files) + " nested files" );

      if( file.uncompressedSize > max_embedded_size )
        throw runtime_error( "it is too large ("
                             + std::to_string(file.uncompressedSize) + " bytes)" );
      
      total_embedded_size += file.uncompressedSize;
      if( total_embedded_size > max_total_embedded_size )
        throw runtime_error( "total size of embedded files is too large" );

      vector<uint8_t> file_bits;
      if( file.compressionMethod == 8 )
        raw_deflate_decompress( file.compressedData.data(), file.compressedData.size(),
                                file_bits, max_embedded_size );
      else
        file_bits.swap( file.compressedData );

      if( file_bits.size() != file.uncompressedSize )
        throw runtime_error( "decompressed size didnt match expected" );

      // zlib was linked to give us DEFLATE, so we may as well also use its CRC-32
      const uLong crc = crc32( crc32(0L, Z_NULL, 0), file_bits.data(),
                               static_cast<uInt>(file_bits.size()) );
      if( crc != file.crc )
        throw runtime_error( "CRC check failed" );

      // Re-assigning a CAMIO resets all its cached data; `current` may point to `embedded_reader`,
      //  but `file` already holds everything we need from it.
      embedded_reader = CAMInputOutput::CAMIO();
      embedded_reader.ReadFile( file_bits );
      current = &embedded_reader;

      // We use a plain SpecFile to parse it, so we only get the Measurement; we dont want
      //  embedded files affecting file-level info, or the descendant classes CNF parsing.
      SpecFile embedded;
      embedded.SpecFile::load_cnf_using_reader( embedded_reader );
      if( embedded.measurements_.size() != 1 )
        throw runtime_error( "no spectrum found" );

      const shared_ptr<Measurement> meas = embedded.measurements_[0];

      // Put the embedded file's warnings on its Measurement, so they arent taken to be about this file
      meas->parse_warnings_.insert( end(meas->parse_warnings_),
                                    begin(embedded.parse_warnings_), end(embedded.parse_warnings_) );
      meas->source_type_ = SourceType::Background;
      meas->sample_number_ = static_cast<int>( measurements_.size() + 1 );

      const string &path = file.originalPath.empty() ? file.memberName : file.originalPath;
      meas->remarks_.push_back( "Embedded background file: " + cnf_text_to_utf8(path) );

      measurements_.push_back( meas );
      ++num_read;
    }//while( current->GetEmbeddedFile( file ) )
  }catch( std::exception &e )
  {
    // We keep any files we did successfully read
    parse_warnings_.push_back( "Failed to read embedded background file"
                               + (file.memberName.empty() ? string() : (" '" + cnf_text_to_utf8(file.memberName) + "'"))
                               + ": " + e.what() );
  }//try / catch
}//void load_cnf_embedded_files( CAMInputOutput::CAMIO &reader )
#endif //SpecUtils_ENABLE_URI_SPECTRA


bool SpecFile::write_cnf( std::ostream &output, std::set<int> sample_nums,
                          const std::set<int> &det_nums,
                          const CAMInputOutput::CnfGenieExtras *genie_extras ) const
{
  //First, lets take care of some boilerplate code.
  std::unique_lock<std::recursive_mutex> scoped_lock(mutex_);

  for( const auto sample : sample_nums )
  {
    if( !sample_numbers_.count(sample) )
      throw runtime_error( "write_cnf: invalid sample number (" + to_string(sample) + ")" );
  }
  
  if( sample_nums.empty() )
    sample_nums = sample_numbers_;
  
  vector<string> det_names;
  for( const int num : det_nums )
  {
    auto pos = std::find( begin(detector_numbers_), end(detector_numbers_), num );
    if( pos == end(detector_numbers_) )
      throw runtime_error( "write_cnf: invalid detector number (" + to_string(num) + ")" );
    det_names.push_back( detector_names_[pos-begin(detector_numbers_)] );
  }
  
  if( det_nums.empty() )
    det_names = detector_names_;
  
  try
  {
    std::shared_ptr<Measurement> summed = sum_measurements(sample_nums, det_names, nullptr);

    if( !summed || !summed->gamma_counts() || summed->gamma_counts()->empty() )
      return false;

    //call CAMIO here
    CAMInputOutput::CAMIO cam_obj;

    //At this point we have the one spectrum (called summed) that we will write
    //  to the CNF file.  If the input file only had a single spectrum, this is
    //  now held in 'summed', otherwise the specified samples and detectors have
    //  all been summed together/

    //Gamma information
    const float real_time = summed->real_time();
    const float live_time = summed->live_time();
    const vector<float> gamma_channel_counts = *summed->gamma_counts();

    //CNF files use polynomial energy calibration, so if the input didnt also
    //  use polynomial, we will convert to polynomial, or in the case of
    //  lower channel or invalid, just clear the coefficients.
    vector<float> energy_cal_coeffs = summed->calibration_coeffs();
    switch (summed->energy_calibration_model())
    {
      case EnergyCalType::Polynomial:
      case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
          //Energy calibration already polynomial, no need to do anything
      break;

      case EnergyCalType::FullRangeFraction:
        //Convert to polynomial
        energy_cal_coeffs = fullrangefraction_coef_to_polynomial(energy_cal_coeffs, gamma_channel_counts.size());
      break;

      case EnergyCalType::LowerChannelEdge:
      case EnergyCalType::InvalidEquationType:
        //No hope of converting energy calibration to the polynomial needed by CNF files.
        energy_cal_coeffs.clear();
      break;
    }//switch( energy cal type coefficients are in )

  
    /// \TODO: Check if neutron counts are supported in CNF files.
    //Neutron information:
    //const double sum_neutrons = summed->neutron_counts_sum();
        
    //With short measurements or handheld detectors we may not have had any
    //  neutron counts, but there was a detector, so lets check if the input
    //  file had information about neutrons.
    //const bool had_neutrons = summed->contained_neutron();


    //Measurement start time.
    //The start time may not be valid (e.g., if input file didnt have times),
    // but if we're here we time is valid, just the unix epoch
    const time_point_t start_time = SpecUtils::is_special(summed->start_time())
                                    ? time_point_t{}
                                    : summed->start_time();

    // Check if we have RIID analysis results we could write to the output file.
    // TODO: implement writing RIID analysis resukts to output file.
         
    //if (detectors_analysis_ && !detectors_analysis_->is_empty())
    //{
    //  // See DetectorAnalysis class for details; its a little iffy what
    //  //  information from the original file makes it into the DetectorAnalysis.

    //  const DetectorAnalysis& ana = *detectors_analysis_;
    //  //ana.algorithm_result_description_
    //  //ana.remarks_
    //  //...

    //  //Loop over individual results, usually different nuclides or sources.
    //  for (const DetectorAnalysisResult& nucres : ana.results_)
    //  {
    //      // This requires a lot of changes to camio and it really doesn't
    //      // buy a whole lot. 
    //      CAMInputOutput::Nuclide nuc;
    //      nuc.Name = nucres.nuclide_;
    //      nuc.Activity = nucres.activity_ * 1 / 37000; //convert to uCi
    //  
    //      cam_obj.AddNuclide(nuc);
    //  }//for( loop over nuclides identified )
    // 
    //}//if( we have riid results from input file )
    
      
    
        string title = summed->title(); //CTITLE
        if (!title.empty()) 
        {
            std::string expectsString(title.begin(), title.end());
            expectsString.resize( 0x20, '\0');
            //enter_CAM_value(expectsString, cnf_file, acqp_loc);
            cam_obj.AddSampleTitle(expectsString);
        }
        
        //shape calibration: use the real FWHM equation if one was supplied via genie_extras,
        //  otherwise fall back to the default values for NaI/Ge detectors, based on detector type.
        const string& detector_type = summed->detector_type();
        cam_obj.AddDetectorType(detector_type);
        if( genie_extras && genie_extras->shape_cal )
          cam_obj.AddShapeCalibration( genie_extras->shape_cal.first, genie_extras->shape_cal.second );

        if( genie_extras && genie_extras->low_tail_cal )
          cam_obj.AddLowTailCalibration( genie_extras->low_tail_cal.first,
                                         genie_extras->low_tail_cal.second );

        //energy calibration
        //  Note: the calibration can only be left out of a file that carries no spectrum; channel
        //  counts are not interpretable without it.  Call AddEnergyCalibration({}) rather than
        //  skipping the call, so the ACQP block still gets its "POLY"/"keV" strings and an
        //  ECALFLAGS of 2 ("shape calibration only") instead of 0 ("nothing calibrated"), which
        //  would also disclaim the shape calibration we just wrote.
        const bool omit_spectrum = (genie_extras && genie_extras->omit_spectrum);
        const bool omit_energy_cal = (omit_spectrum && genie_extras->omit_energy_calibration);

        if( omit_energy_cal )
          cam_obj.AddEnergyCalibration( {} );
        else
          cam_obj.AddEnergyCalibration( energy_cal_coeffs );

        // GENIE nuclide library and efficiency curve, if provided.
        if( genie_extras )
        {
          // AddLineAndNuclide(...) defers actually creating each nuclide's library record until
          // CreateCAMFile() runs (after all lines have been added), and Genie's key-line selection
          // (AssignKeyLines()) runs automatically at that point too - so this is the only safe,
          // well-exercised way to build up a nuclide library (see CAMIO::AddLine(...) for why
          // adding already-created nuclide records and lines separately is not safe).
          for( const CAMInputOutput::CnfGenieExtras::LibraryLine &ll : genie_extras->library_lines )
          {
            cam_obj.AddLineAndNuclide( ll.energy, ll.yield, ll.nuclide_name,
                                       ll.half_life_seconds, "S", ll.no_weight_mean,
                                       ll.energy_uncert, ll.yield_uncert, ll.half_life_uncert_seconds,
                                       ll.is_key_line );
          }

          if( genie_extras->eff_model != CAMInputOutput::CAMIO::EfficiencyModel::NotReadin )
            cam_obj.AddEfficiencyModel( genie_extras->eff_model );

          if( !genie_extras->eff_points.empty() )
            cam_obj.AddEfficiencyPoints( genie_extras->eff_points );

          if( !genie_extras->eff_fit_coeffs.empty() )
            cam_obj.AddEfficiencyFit( genie_extras->eff_fit_coeffs,
                                      genie_extras->eff_fit_reference_energy,
                                      genie_extras->eff_fit_chi_square,
                                      genie_extras->eff_detector_name );

          if( !genie_extras->peaks.empty() )
            cam_obj.AddPeaks( genie_extras->peaks );
        }//if( genie_extras )

        //times
        if (!SpecUtils::is_special(start_time)) {
            cam_obj.AddAcquitionTime(start_time);

        }
        cam_obj.AddLiveTime(live_time);
        cam_obj.AddRealTime(real_time);

        // add the gps info
        if (summed->has_gps_info()) 
        {
            if(!SpecUtils::is_special(summed->position_time()))
                cam_obj.AddGPSData(summed->latitude(), summed->longitude(), summed->speed(), summed->position_time());
            else
                cam_obj.AddGPSData(summed->latitude(), summed->longitude(), summed->speed()); // if there is no position time stamp
        }
        //enter the data - unless the caller asked for a library/calibration-only file, in which
        //  case no SPEC block is written, matching the shape of the `.nlb` files
        //  Genie's own Library Editor produces.
        if( !omit_spectrum )
          cam_obj.AddSpectrum(gamma_channel_counts);

        auto& cnf_file = cam_obj.CreateCAMFile();
        //write the file
         output.write((char* )cnf_file.data(), cnf_file.size());

        //A short write (full disk, bad stream) must not be reported as success.
        if( !output.good() )
          return false;
    }catch( std::exception &e )
    {
#if( PERFORM_DEVELOPER_CHECKS )
      //Print out why we failed for debug purposes.
      log_developer_error( __func__, ("Failed to write CNF file: " + string(e.what())).c_str() );
#endif
      return false;
    }//try / catch
  
    return true;
}//write_cnf

}//namespace SpecUtils



