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

#include <string>
#include <vector>
#include <cstring>
#include <float.h>
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <stdexcept>


#include "SpecUtils/SpecFile.h"
#include "SpecUtils/DateTime.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/ParseUtils.h"
#include "SpecUtils/EnergyCalibration.h"

using namespace std;

namespace
{
}//namespace


namespace SpecUtils
{
bool SpecFile::load_tka_file( const std::string &filename )
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  reset();
  
#ifdef _WIN32
  ifstream input( convert_from_utf8_to_utf16(filename).c_str(), ios_base::binary|ios_base::in );
#else
  ifstream input( filename.c_str(), ios_base::binary|ios_base::in );
#endif
  
  if( !input.is_open() )
    return false;
  
  const bool success = load_from_tka( input );
  
  if( success )
    filename_ = filename;
  
  return success;
}//bool load_tka_file( const std::string &filename )

  
bool SpecFile::load_from_tka( std::istream &input )
{
  /*
   Simple file with one number on each line with format:
   Live time
   Real time
   counts first channel
   .
   .
   .
   counts last channel
   
   This parser also reads files that are just a single column of channel counts (with no header),
   since these are hard to tell apart from TKA files: the CSV/TXT parser declines headerless
   single-column data, and leaves it for here.  See `is_tka` below for how they are distinguished.
   */
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  reset();

  if( !input.good() )
    return false;
  
  const istream::pos_type orig_pos = input.tellg();
  
  try
  {
    input.seekg( 0, ios::end );
    const istream::pos_type eof_pos = input.tellg();
    input.seekg( orig_pos, ios::beg );
    const size_t filesize = static_cast<size_t>( 0 + eof_pos - orig_pos );
    if( filesize > 512*1024 )
      throw runtime_error( "File to large to be TKA" );
    
    //ToDo: check UTF16 ByteOrderMarker [0xFF,0xFE] as first two bytes.
    
    // Georadis .spc files are TKA-like, but have a final line of four values with decimal commas,
    //  e.g. "6,39 0,000000 3,000000 0,000000", where the first and third values are the energy
    //  offset and gain (meaning of the second and fourth is unknown).  Times are in milliseconds for
    //  files exported by "Geoview" (e.g., from a RT-30 hand-held), but in microseconds for files
    //  exported by "LabCenter" (e.g., from a RT-50 laboratory spectrometer).
    string georadis_line;
    
    auto get_next_number = [&input,&georadis_line]( float &val ) -> int {
      const size_t max_len = 128;
      string line;
      if( !SpecUtils::safe_get_line( input, line, max_len ) )
        return -1;
      
      if( line.length() > 64 )
        throw runtime_error( "Invalid line length" );
      
      SpecUtils::trim(line);
      if( line.empty() )
        return 0;
      
      if( line.find_first_not_of("+-.0123456789Ee") != string::npos )
      {
        if( line.find_first_not_of("+-.,0123456789 \t") != string::npos )
          throw runtime_error( "Invalid char" );
        georadis_line = line;
        return 2;
      }
      
      if( line.length() > 32 )
        throw runtime_error( "Invalid line length" );
      
      if( !(stringstream(line) >> val) )
        throw runtime_error( "Failed to convert '" + line + "' into number" );
      
      return 1;
    };//get_next_number lambda
    
    int rval;
    float realtime, livetime, dummy;
    
    while( (rval = get_next_number(livetime)) != 1 )
    {
      if( rval != 0 )
        throw runtime_error( "unexpected end of file" );
    }
    
    while( (rval = get_next_number(realtime)) != 1 )
    {
      if( rval != 0 )
        throw runtime_error( "unexpected end of file" );
    }
    
    // There is a .JAC file format that is almost the same as .tka files, but the third line
    //  is a date time, like "2023-02-18 14:10:08".  So we'll check for this third line
    //  and if it isnt a date time, we'll go back to our current position.
    const istream::pos_type after_time_pos = input.tellg();
    SpecUtils::time_point_t start_time{};
    bool is_jac = false;
    try
    {
      string line;
      if( !SpecUtils::safe_get_line( input, line, 128 ) )
        throw std::exception();
      start_time = SpecUtils::time_from_string( line );
      if( SpecUtils::is_special(start_time) )
        throw std::exception();
      is_jac = true;
    }catch( std::exception & )
    {
      // We failed to read a date/time - not a JAC file
      input.seekg( after_time_pos, ios::beg );
    }//try / catch
    
    double countssum = 0.0;
    auto channel_counts = make_shared<vector<float>>();
    while( (rval = get_next_number(dummy)) >= 0 )
    {
      if( rval == 2 )
        break;
      
      if( rval == 1 )
      {
        countssum += dummy;
        channel_counts->push_back( dummy );
      }
    }
    
    // Decide if this is a TKA file (live time, real time, then channel counts), or just a plain list
    //  of channel counts.  The number of values doesnt help (TKA files replace the first two
    //  channels of a power-of-two spectrum with the times), so we go by whether the first two
    //  values are plausible times: a zero (or negative) live or real time, or one over 30 days, is
    //  not something an MCA writes into a TKA file - while a plain list commonly starts with
    //  zero-count channels.  JAC and Georadis files are always taken to have times (Georadis times
    //  are in milliseconds or microseconds, and are converted below).  A live time larger than the
    //  real time is taken as the two times being swapped (see below), not as a plain list.  A plain
    //  list whose first two channels are both non-zero (and not huge) can not be told apart from a
    //  TKA file, and is read as one.
    const bool is_georadis = (rval == 2);
    const bool plausible_times = (livetime > 0.0f) && (realtime > 0.0f)
                                 && (livetime <= 2592000.0f) && (realtime <= 2592000.0f);
    const bool is_tka = is_jac || is_georadis || plausible_times;
    
    if( !is_tka )
    {
      // A plain list of channel counts; the first two values are counts too.
      channel_counts->insert( begin(*channel_counts), { livetime, realtime } );
      countssum += livetime;
      countssum += realtime;
      livetime = realtime = 0.0f;
    }//if( !is_tka )
    
    if( channel_counts->size() < 16 )
      throw runtime_error( "Not enough counts" );
    
    // For Georadis, require exactly four calibration values to be the last non-empty line.
    vector<float> georadis_cal;
    vector<string> warnings;
    if( rval == 2 )
    {
      if( !SpecUtils::is_special( start_time ) )
        throw runtime_error( "Unexpected date in Georadis file" );
      
      SpecUtils::ireplace_all( georadis_line, ",", "." );
      SpecUtils::split_to_floats( georadis_line, georadis_cal );
      if( (georadis_cal.size() != 4) || (georadis_cal[2] <= 0.0f) )
        throw runtime_error( "Invalid Georadis calibration line" );
      
      while( (rval = get_next_number(dummy)) == 0 )
      {
      }
      if( rval != -1 )
        throw runtime_error( "Unexpected content after Georadis calibration line" );
      
      // There is no indication of which software wrote the file, so we'll take times that would be
      //  over 4 hours if milliseconds (implausible for a hand-held measurement) to be microseconds;
      //  this would only get LabCenter measurements shorter than ~14 seconds wrong.
      const bool microseconds = (std::max(livetime, realtime) > 4.0f*3600.0f*1000.0f);
      const float to_seconds = (microseconds ? 1.0E-6f : 1.0E-3f);
      livetime *= to_seconds;
      realtime *= to_seconds;
      if( microseconds )
        warnings.push_back( "The times were taken to be in microseconds (as for Georadis LabCenter"
                            " exports), since as milliseconds they would be implausibly long." );
    }//if( rval == 2 )
    
    if( livetime<0.0f || realtime<0.0f || livetime>2592000.0f || realtime>2592000.0f )
      throw runtime_error( "Livetime or realtime invalid" );
    
    // Live time cant exceed real time, so if the first value is larger, the times must be in the
    //  other order (e.g., the IAEA 1995 test spectrum "ADD1N100" has 2020 then 1995).
    const bool swapped_times = (livetime > (realtime + FLT_EPSILON));
    if( swapped_times )
      std::swap( livetime, realtime );
    
    auto meas = make_shared<Measurement>();
    
    meas->real_time_ = realtime;
    meas->live_time_ = livetime;
    meas->gamma_count_sum_ = countssum;
    meas->gamma_counts_ = channel_counts;
    meas->start_time_ = start_time;
    meas->parse_warnings_.insert( end(meas->parse_warnings_), begin(warnings), end(warnings) );
    if( swapped_times )
      meas->parse_warnings_.push_back( "The first time in the file was larger than the second, so"
                                       " it was taken as the real time, and the second as the live"
                                       " time (instead of live time, then real time)." );
    
    if( !georadis_cal.empty() )
    {
      manufacturer_ = "Georadis";
      try
      {
        auto cal = make_shared<EnergyCalibration>();
        cal->set_polynomial( channel_counts->size(), {georadis_cal[0], georadis_cal[2]}, {} );
        meas->energy_calibration_ = cal;
      }catch( std::exception &e )
      {
        meas->parse_warnings_.push_back( "Invalid energy calibration: " + string(e.what()) );
      }
      
      if( (georadis_cal[1] != 0.0f) || (georadis_cal[3] != 0.0f) )
        meas->parse_warnings_.push_back( "The second and fourth values of the calibration line"
                                         " were non-zero, but their meaning is unknown, so they"
                                         " were ignored." );
    }//if( !georadis_cal.empty() )

    measurements_.push_back( meas );
    
    cleanup_after_load();
    
    return true;
  }catch( std::exception & )
  {
    reset();
    input.clear();
    input.seekg( orig_pos, ios::beg );
  }//try / catch
  
  
  return false;
}//bool load_from_tka( std::istream &input );


bool SpecFile::write_tka( ostream &output, set<int> sample_nums, const set<int> &det_nums ) const
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  
  //Do a sanity check on samples and detectors, event though #sum_measurements would take care of it
  //  (but doing it here indicates source a little better)
  for( const auto sample : sample_nums )
  {
    if( !sample_numbers_.count(sample) )
      throw runtime_error( "write_tka: invalid sample number (" + to_string(sample) + ")" );
  }
  if( sample_nums.empty() )
    sample_nums = sample_numbers_;
  
  vector<string> det_names;
  for( const int num : det_nums )
  {
    auto pos = std::find( begin(detector_numbers_), end(detector_numbers_), num );
    if( pos == end(detector_numbers_) )
      throw runtime_error( "write_ascii_spc: invalid detector number (" + to_string(num) + ")" );
    det_names.push_back( detector_names_[pos-begin(detector_numbers_)] );
  }
  
  if( det_nums.empty() )
    det_names = detector_names_;
  
  shared_ptr<Measurement> summed = sum_measurements( sample_nums, det_names, nullptr );
  
  if( !summed || !summed->gamma_counts() || summed->gamma_counts()->empty() )
    return false;
  
  try
  {
    output << summed->live_time() << "\r\n"
           << summed->real_time() << "\r\n";
    for( const float f : *summed->gamma_counts() )
      output << f << "\r\n";
    output << "\r\n" << std::flush;
  }catch( std::exception & )
  {
    return false;
  }
  
  return true;
}//write_tka(...)

}//namespace SpecUtils





