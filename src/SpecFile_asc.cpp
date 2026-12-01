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

#include <map>
#include <set>
#include <array>
#include <cmath>
#include <string>
#include <vector>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <float.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <algorithm>

#include "SpecUtils/SpecFile.h"
#include "SpecUtils/DateTime.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/ParseUtils.h"
#include "SpecUtils/EnergyCalibration.h"

using namespace std;

/*
 The .asc/.ASC files are GADRAS-lineage ASCII exports, related to the PCF format.
 Three variants are handled:

 (A) "ECAL" header:  "<nchan> ECAL <c0> <c1> <c2> <c3> <c4>"  (5 full-range-fraction
     energy calibration coefficients), optionally followed by a PCF-style
     fixed-width metadata block (each line: value, then "! <FieldName>", with
     empty values NUL-padded), then one or more "! Record #" delimited records.

 (B) bare channel-count header: a single integer on the first line, then one or
     more "! Record #" delimited records (no file-level energy calibration).

 (C) plain single-column: first line "<nchan> <livetime> <realtime> <neutron>"
     (neutron < 0 means none), then exactly <nchan> counts, one per line.  No
     records, no calibration.

 A record (variants A & B) has the layout:
    ! Record # <n>            (marker; also "!\tRecord #<n>" or "! Record #: <n>")
    <title/description>        (e.g. "Background", "Foreground", "Background2 Det: 4")
    <0+ metadata/blank lines>  (e.g. "U1B_ID: 010, FilterID: 01, Temp(deg C): 20")
    <date/time>                (e.g. "28-Mar-2008 09:37:40")
    <livetime> <realtime> <nchannels>
    <10 parameter values>      (usually zeros)
    <nchannels gamma counts>   (integer or scientific, whitespace-separated, wrapped)

 GADRAS itself always writes exactly three lines between the title and date: the description,
 the source list, and a single "tag" character - the same fields as a PCF record.  The 10
 parameter values are the same as a PCF records: half-life, molecular weight, count multiplier,
 the 5 full range fraction energy calibration coefficients (offset, gain, quadratic, cubic,
 low-energy), occupancy (1 occupied, -1 not, 0 unknown), and neutron counts.

 Where this code differs from GADRAS is marked with "Differs from GADRAS" comments; in summary:
  - Reading: we accept more variants (Format C, blank lines between records, a variable number of
    lines between the title and timing line, fewer than 10 parameters), but require "! Record"
    marker lines (GADRAS only checks for a '!' in the first column) and exactly three values on
    the timing line; read the DNDO block by field name instead of position; use the ECAL header
    calibration for records without one; skip records with fewer than 7 channels; reject the
    whole file if any record cant be read (GADRAS keeps the records before it); keep a zero real
    time (GADRAS sets it to the live time); and dont expand detector names like "A1"
    to "Aa1", or limit the "Det=" search to the first 64 characters, as GADRAS does.
  - Writing: the ECAL header is single-space separated (GADRAS can't read its own fixed-width
    header when the DNDO block follows), the DNDO block is written whenever there is information for it,
    numbers get as many digits as needed to read back the same float (GADRAS uses two decimals for
    times, and four significant figures for parameters and non-integer counts), the source type
    and detector name are added to titles, records with fewer than 7 channels are skipped (their
    neutron counts are added to another record of the sample), and non-finite counts are zero.
*/

namespace
{
  using SpecUtils::trim;
  using SpecUtils::trim_copy;
  using SpecUtils::split;
  using SpecUtils::icontains;
  using SpecUtils::iequals_ascii;
  using SpecUtils::parse_int;
  using SpecUtils::parse_float;

  //Reasonable bounds on channel count so we neither reject real files nor try to
  //  allocate absurd amounts of memory from a corrupt/hostile file.
  const size_t sm_min_channels = 1;
  //Keep in sync with EnergyCalibration::sm_max_channels so a channel count that
  //  passes our bounds check can't later be rejected by set_full_range_fraction().
  const size_t sm_max_channels = 131072;

  //Max plausible live/real time.  GADRAS simulations use very long times (e.g.
  //  1e7 seconds), so this is generous while still rejecting obvious garbage.
  const float sm_max_time = 1.0e9f;


  /** Returns true if the (trimmed) line is a record delimiter.  Accepts the
   "! Record # 1", "!\tRecord #1", and "! Record #: 1" variants, as well as a
   bare "!" line (used by some files that put the title on the following line).

   Empty PCF-style metadata fields trim to "! <FieldName>" (e.g. "! UUID") once
   their NUL padding is stripped, so we must NOT treat every line beginning with
   '!' as a marker; a non-empty, non-"Record" remainder is a metadata field, not
   a record delimiter. */
  bool is_record_marker( const string &line )
  {
    string t = trim_copy( line );
    if( t.empty() || (t[0] != '!') )
      return false;
    string rest = t.substr( 1 );
    trim( rest );
    // A bare "!" (title on the following line) is a record marker; otherwise the
    //  remainder must actually be the "Record" token, so empty metadata fields
    //  like "! UUID" are not mistaken for delimiters.
    return rest.empty() || SpecUtils::istarts_with( rest, "Record" );
  }//is_record_marker(...)


  /** Detects a "<livetime> <realtime> <nchannels>" timing line.  Returns true and
   fills the outputs only when the line is exactly three whitespace separated
   tokens: two non-negative floats and a non-negative integer channel count in range (differs
   from GADRAS, which ignores anything after the third value).  GADRAS also accepts comma
   separated values here, so `allow_commas` does too; this is only used where the line position
   is known. */
  bool parse_timing_line( const string &line, float &livetime, float &realtime, size_t &nchan,
                          const bool allow_commas )
  {
    vector<string> tokens;
    split( tokens, line, (allow_commas ? " \t," : " \t") );
    if( tokens.size() != 3 )
      return false;

    float lt = 0.0f, rt = 0.0f;
    int nc = 0;
    if( !parse_float( tokens[0].c_str(), tokens[0].size(), lt )
       || !parse_float( tokens[1].c_str(), tokens[1].size(), rt )
       || !parse_int( tokens[2].c_str(), tokens[2].size(), nc ) )
      return false;

    //Allow nc == 0: some files have "analysis" records (e.g. "GTH: Pk/Avg=...")
    //  with a valid timing line but no spectrum; the caller skips those.
    if( nc < 0 || nc > static_cast<int>(sm_max_channels) )
      return false;
    if( !std::isfinite( lt ) || !std::isfinite( rt )
       || lt < 0.0f || rt < 0.0f || lt > sm_max_time || rt > sm_max_time )
      return false;

    //Reject when the "integer" token was actually a float (e.g. "3.000E+03"), so
    //  we don't mistake a parameter line for a timing line.
    if( tokens[2].find_first_of( ".eE" ) != string::npos )
      return false;

    livetime = lt;
    realtime = rt;
    nchan = static_cast<size_t>( nc );
    return true;
  }//parse_timing_line(...)


  /** Number of parameters GADRAS writes between a records timing line and its channel counts. */
  const size_t sm_num_record_params = 10;

  /** Records with fewer channels than this are analysis fragments, not spectra, and are skipped.
   (A linear 0-3000 keV default calibration needs at least 7 channels.) */
  const size_t sm_min_record_channels = 7;

  /** In the DNDO block GADRAS writes, the "! <FieldName>" annotation starts in column 40. */
  const size_t sm_dndo_value_width = 39;

  /** GADRAS reads at most 128 characters of the title, description, and source list lines. */
  const size_t sm_max_title_len = 128;


  /** Splits a record title line into the title, and the detector name given like "Det=Aa1" (the
   GADRAS convention), or "Det: 4"; e.g., "Background2 Det: 4"
   gives the title "Background2" and detector name "4". */
  void split_title_det_name( const string &line, string &title, string &det_name )
  {
    title = trim_copy( line );
    det_name.clear();

    const string lower = SpecUtils::to_lower_ascii_copy( title );
    size_t det_pos = lower.find( "det=" );
    if( det_pos == string::npos )
      det_pos = lower.find( "det:" );
    if( det_pos == string::npos )
      return;

    const size_t name_start = title.find_first_not_of( " \t", det_pos + 4 );
    const size_t name_end = (name_start == string::npos) ? string::npos
                                                         : title.find_first_of( " \t", name_start );
    if( name_start != string::npos )
      det_name = title.substr( name_start, name_end - name_start );

    const string after = (name_end == string::npos) ? string() : title.substr( name_end );
    title = trim_copy( trim_copy( title.substr( 0, det_pos ) ) + " " + trim_copy( after ) );
  }//split_title_det_name(...)


  /** The source type indicated by a record title; GADRAS titles use words like "Background". */
  SpecUtils::SourceType source_type_from_title( const string &title )
  {
    if( icontains( title, "Background" ) )
      return SpecUtils::SourceType::Background;
    if( icontains( title, "Calib" ) )
      return SpecUtils::SourceType::Calibration;
    if( icontains( title, "Foreground" ) )
      return SpecUtils::SourceType::Foreground;
    if( icontains( title, "Intrinsic" ) )
      return SpecUtils::SourceType::IntrinsicActivity;
    return SpecUtils::SourceType::Unknown;
  }//source_type_from_title(...)


  /** Returns the value of the first remark starting with `label` (case-insensitive), with any
   separating ':', '=', or whitespace removed; e.g., "CargoType: Test" gives "Test".  Returns an
   empty string if there is no such remark. */
  string remark_value( const vector<string> &remarks, const string &label )
  {
    for( const string &remark : remarks )
    {
      if( SpecUtils::istarts_with( remark, label ) )
      {
        const size_t pos = remark.find_first_not_of( " :=\t", label.size() );
        return (pos == string::npos) ? string() : trim_copy( remark.substr( pos ) );
      }
    }
    return "";
  }//remark_value(...)


  /** Makes `value` suitable to write as a single line: control characters become spaces, leading
   '!' are removed (a line starting with '!' is a record marker), and it is truncated to at most
   `max_bytes` bytes (on a UTF-8 character boundary). */
  string clean_line( string value, const size_t max_bytes )
  {
    for( char &c : value )
    {
      if( (c >= 0) && (c < ' ') )
        c = ' ';
    }
    trim( value );
    while( !value.empty() && (value.front() == '!') )
      value = trim_copy( value.substr( 1 ) );
    SpecUtils::utf8_limit_str_size( value, max_bytes );
    trim( value );
    return value;
  }//clean_line(...)


  /** Prints `value` in fixed point with at least `min_decimals` decimals, using more only when
   needed to read back the same float.

   Differs from GADRAS: it writes live and real times with two decimals, which loses precision
   for short measurements.
   */
  string print_fixed( float value, const int min_decimals )
  {
    if( !std::isfinite( value ) )
      value = 0.0f;

    char buffer[64] = { '\0' };
    for( int ndecimals = min_decimals; ndecimals <= 12; ++ndecimals )
    {
      snprintf( buffer, sizeof(buffer), "%.*f", ndecimals, value );
      const double parsed = std::strtod( buffer, nullptr );
      if( (std::fabs( parsed ) <= FLT_MAX) && (static_cast<float>( parsed ) == value) )
        break;
    }
    return buffer;
  }//print_fixed(...)


  /** Prints `value` in exponential notation, padded to at least `min_width` characters, like
   GADRAS does (e.g., "3.000E+03"), but with more digits when needed to read back the same float.

   Differs from GADRAS: it writes record parameters and non-integer channel counts with four
   significant figures, which degrades energy calibrations, and non-integer spectra.
   */
  string print_exponential( float value, const int min_width )
  {
    if( !std::isfinite( value ) )
      value = 0.0f;

    char buffer[64] = { '\0' };
    for( int precision = 3; precision <= 8; ++precision )
    {
      snprintf( buffer, sizeof(buffer), "%*.*E", min_width, precision, value );
      const double parsed = std::strtod( buffer, nullptr );
      if( (std::fabs( parsed ) <= FLT_MAX) && (static_cast<float>( parsed ) == value) )
        break;
    }
    return buffer;
  }//print_exponential(...)


  /** Prints a record parameter like GADRAS does: zero as "0", otherwise like "3.000E+03". */
  string print_param( const float value )
  {
    return ((value == 0.0f) || !std::isfinite( value )) ? string("0") : print_exponential( value, 0 );
  }//print_param(...)


  /** The five full range fraction coefficients (offset, gain, quadratic, cubic, low-energy) for
   a spectrum, or all zeros if it has no known calibration (GADRAS then uses its default). */
  array<float,5> frf_coefficients( const SpecUtils::Measurement &meas )
  {
    using SpecUtils::EnergyCalType;

    array<float,5> answer{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };
    const shared_ptr<const SpecUtils::EnergyCalibration> &cal = meas.energy_calibration();
    const size_t nchannel = meas.num_gamma_channels();
    if( !cal || !cal->valid() || (nchannel < 2) )
      return answer;

    vector<float> coefs;
    switch( cal->type() )
    {
      case EnergyCalType::FullRangeFraction:
        coefs = cal->coefficients();
        break;

      case EnergyCalType::Polynomial:
        coefs = SpecUtils::polynomial_coef_to_fullrangefraction( cal->coefficients(), nchannel );
        break;

      case EnergyCalType::LowerChannelEdge:
      {
        // ASC cant hold channel energies, so fit them with a cubic in the fraction of the full
        //  channel range - i.e., the first four full range fraction terms.  (Differs from GADRAS:
        //  it writes the PCF "Energy" record, which holds the channel energies, as a normal
        //  spectrum record.)
        const shared_ptr<const vector<float>> &energies = cal->channel_energies();
        vector<pair<float,float>> points;
        for( size_t i = 0; energies && (i < energies->size()); ++i )
          points.emplace_back( static_cast<float>( static_cast<double>(i) / nchannel ), (*energies)[i] );

        try
        {
          coefs = SpecUtils::fit_poly_energy_cal_from_points( points, std::min( points.size(), size_t(4) ) );
        }catch( std::exception & )
        {
          if( points.size() > 1 )
            coefs = { points.front().second, points.back().second - points.front().second };
        }
        break;
      }//case LowerChannelEdge

      case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
      case EnergyCalType::InvalidEquationType:
        break;
    }//switch( cal->type() )

    for( size_t i = 0; (i < coefs.size()) && (i < answer.size()); ++i )
      answer[i] = std::isfinite( coefs[i] ) ? coefs[i] : 0.0f;

    return answer;
  }//frf_coefficients(...)


  /** The title line to write for a record.  Since the source type and detector name are read
   back from the title (see `load_from_asc`), the source type is added if the title doesnt
   indicate it, and when `include_det_name` the detector name is added like "Det=Aa1".  Titles
   that indicate a different source type (e.g., "Recalibrated" for a foreground) are left as-is,
   so will be read back as that type.

   Differs from GADRAS: it writes the title as-is (it comes from the PCF record, which already
   follows GADRAS conventions); we also remove leading '!' and control characters, remove any
   existing "Det=" or "Det:" detector name (re-adding the measurements detector name when there are
   multiple detectors), and shorten titles to 128 characters, including the added words.
   */
  string record_title( const SpecUtils::Measurement &meas, const bool include_det_name )
  {
    string title, unused_det_name;
    split_title_det_name( clean_line( meas.title(), sm_max_title_len ), title, unused_det_name );

    // The detector name is read back as the single word after "Det="
    string det_field;
    if( include_det_name && !trim_copy( meas.detector_name() ).empty() )
    {
      det_field = "Det=" + clean_line( meas.detector_name(), sm_max_title_len/2 );
      std::replace( begin(det_field), end(det_field), ' ', '_' );
    }

    // Leave room for the detector name, then for the source type word if it is needed
    const size_t det_room = det_field.empty() ? size_t(0) : (det_field.size() + 1);
    SpecUtils::utf8_limit_str_size( title, sm_max_title_len - det_room );
    trim( title );

    if( source_type_from_title( title ) != meas.source_type() )
    {
      string type_word;
      switch( meas.source_type() )
      {
        case SpecUtils::SourceType::Background:        type_word = " Background";         break;
        case SpecUtils::SourceType::Calibration:       type_word = " Calibration";        break;
        case SpecUtils::SourceType::Foreground:        type_word = " Foreground";         break;
        case SpecUtils::SourceType::IntrinsicActivity: type_word = " Intrinsic Activity"; break;
        case SpecUtils::SourceType::Unknown:                                              break;
      }//switch( meas.source_type() )

      string with_type = title;
      SpecUtils::utf8_limit_str_size( with_type, sm_max_title_len - det_room - type_word.size() );
      with_type = trim_copy( with_type ) + type_word;
      if( source_type_from_title( with_type ) == meas.source_type() )
        title = trim_copy( with_type );
    }//if( title doesnt indicate the source type )

    if( det_field.empty() )
      return title;

    // GADRAS only looks for "Det=" in the first 64 characters, before any '<', so we put it first
    //  if it wouldnt otherwise be seen.
    const bool det_last_ok = ((title.size() + det_room) <= 60) && (title.find( '<' ) == string::npos);
    if( title.empty() )
      return det_field;
    return det_last_ok ? (title + " " + det_field) : (det_field + " " + title);
  }//record_title(...)
}//namespace


namespace SpecUtils
{
bool SpecFile::load_asc_file( const std::string &filename )
{
#ifdef _WIN32
  ifstream input( convert_from_utf8_to_utf16(filename).c_str(), ios_base::binary|ios_base::in );
#else
  ifstream input( filename.c_str(), ios_base::binary|ios_base::in );
#endif

  if( !input.is_open() )
    return false;

  const bool success = load_from_asc( input );

  if( success )
    filename_ = filename;

  return success;
}//bool load_asc_file( const std::string &filename )


bool SpecFile::load_from_asc( std::istream &input )
{
  if( !input.good() )
    return false;

  const istream::pos_type orig_pos = input.tellg();

  try
  {
    input.seekg( 0, ios::end );
    const istream::pos_type eof_pos = input.tellg();
    input.seekg( orig_pos, ios::beg );
    const size_t filesize = static_cast<size_t>( 0 + eof_pos - orig_pos );

    if( filesize < 8 )
      throw runtime_error( "File too small to be an ASC file" );
    if( filesize > 64*1024*1024 )
      throw runtime_error( "File too large to be an ASC file" );

    // Read all lines up front, stripping any NUL padding (used in the metadata
    //  block).  safe_get_line() already handles \r\n / \r / \n line endings.
    vector<string> lines;
    {
      string line;
      while( SpecUtils::safe_get_line( input, line, 65536 ) )
      {
        // Strip NUL padding (metadata block) and the legacy 0x1A DOS end-of-file
        //  marker that some files trail with.
        line.erase( std::remove_if( line.begin(), line.end(),
                     []( char c ){ return (c == '\0') || (c == '\x1a'); } ), line.end() );
        lines.push_back( line );
        if( lines.size() > (4u*1024u*1024u) )
          throw runtime_error( "Too many lines to be an ASC file" );
      }
    }

    if( lines.empty() )
      throw runtime_error( "Empty file" );

    // Classify the format from the first line.
    vector<string> hdr_tokens;
    split( hdr_tokens, lines[0], " \t" );
    if( hdr_tokens.empty() )
      throw runtime_error( "No header" );

    // Format A calibration header: "<nchan> ECAL ..." (some files use "E").
    const bool is_format_a = (hdr_tokens.size() >= 2)
                             && (iequals_ascii( hdr_tokens[1], "ECAL" )
                                 || iequals_ascii( hdr_tokens[1], "E" ));
    const bool is_format_c = !is_format_a && (hdr_tokens.size() == 4);

    // --- Format C: plain single-column spectrum -----------------------------
    //  Differs from GADRAS: it cant read this format (it would take the counts as DNDO fields).
    if( is_format_c )
    {
      int nchan_i = 0;
      float livetime = 0.0f, realtime = 0.0f, neutron = -1.0f;
      if( !parse_int( hdr_tokens[0].c_str(), hdr_tokens[0].size(), nchan_i )
         || !parse_float( hdr_tokens[1].c_str(), hdr_tokens[1].size(), livetime )
         || !parse_float( hdr_tokens[2].c_str(), hdr_tokens[2].size(), realtime )
         || !parse_float( hdr_tokens[3].c_str(), hdr_tokens[3].size(), neutron ) )
        throw runtime_error( "Not a Format-C ASC header" );

      if( nchan_i < static_cast<int>(sm_min_channels) || nchan_i > static_cast<int>(sm_max_channels) )
        throw runtime_error( "Invalid channel count" );
      if( livetime < 0.0f || realtime < 0.0f || livetime > sm_max_time || realtime > sm_max_time )
        throw runtime_error( "Invalid live/real time" );

      const size_t nchan = static_cast<size_t>( nchan_i );
      auto channel_counts = make_shared<vector<float>>();
      channel_counts->reserve( nchan );
      double countssum = 0.0;

      // Counts may be one-per-line or multiple whitespace-separated values per line.
      //  Require the file to contain EXACTLY nchan values (ignoring blank lines);
      //  otherwise a generic whitespace-separated numeric table whose first row
      //  merely looks like "<int> <float> <float> <float>" would be silently
      //  truncated to its first nchan values and mis-claimed as an ASC spectrum.
      for( size_t i = 1; i < lines.size(); ++i )
      {
        const string val = trim_copy( lines[i] );
        if( val.empty() )
          continue;
        vector<float> vals;
        if( !SpecUtils::split_to_floats( val, vals ) )
          throw runtime_error( "Invalid channel value in Format-C ASC file" );
        for( const float f : vals )
        {
          channel_counts->push_back( f );
          countssum += f;
        }
        if( channel_counts->size() > nchan )
          throw runtime_error( "Format-C ASC file contained more than the declared number of channels" );
      }//for( each data line )

      if( channel_counts->size() != nchan )
        throw runtime_error( "Format-C ASC file did not contain the declared number of channels" );

      auto meas = make_shared<Measurement>();
      meas->live_time_ = livetime;
      meas->real_time_ = realtime;
      meas->gamma_count_sum_ = countssum;
      meas->gamma_counts_ = channel_counts;
      if( neutron >= 0.0f )
      {
        meas->contained_neutron_ = true;
        meas->neutron_counts_.push_back( neutron );
        meas->neutron_counts_sum_ = neutron;
      }

      measurements_.push_back( meas );
      cleanup_after_load();
      return true;
    }//if( Format C )

    // --- Formats A & B: "! Record #" delimited records ----------------------

    // File level energy calibration coefficients (Format A only).
    vector<float> ecal_coeffs;
    size_t line_idx = 1;

    // File-level declared channel count (Formats A & B).  The per-record timing
    //  line is what actually drives parsing, but we keep this to cross-check each
    //  record and emit a parse warning if a record has more channels.
    int file_nchan = -1;

    if( is_format_a )
    {
      // Header: "<nchan> ECAL <c0> <c1> <c2> <c3> <c4>"
      int hdr_nchan = 0;
      if( !parse_int( hdr_tokens[0].c_str(), hdr_tokens[0].size(), hdr_nchan )
         || hdr_nchan < static_cast<int>(sm_min_channels)
         || hdr_nchan > static_cast<int>(sm_max_channels) )
        throw runtime_error( "Invalid ECAL header channel count" );
      file_nchan = hdr_nchan;

      for( size_t i = 2; i < hdr_tokens.size(); ++i )
      {
        float c = 0.0f;
        if( !parse_float( hdr_tokens[i].c_str(), hdr_tokens[i].size(), c ) )
          throw runtime_error( "Invalid ECAL coefficient" );
        ecal_coeffs.push_back( c );
      }

      // Optional PCF-style metadata block: every line between the ECAL header and
      //  the first record marker is of the form "<value>   ! <FieldName>".  We
      //  consume the whole block and best-effort map recognized fields (field
      //  names vary slightly between files, e.g. "DNDO.Inspection" vs
      //  "DNDOInspection", so we match leniently and ignore unknown fields).
      //  Differs from GADRAS: it reads the 14 lines by position, but only if
      //  every ECAL coefficient starts right after a single space (or there is no "ECAL"; we
      //  dont accept a DNDO block after a bare channel-count header).
      while( line_idx < lines.size() && !is_record_marker( lines[line_idx] ) )
      {
        const string &raw = lines[line_idx];
        const size_t ann_pos = raw.rfind( "! " );
        if( ann_pos == string::npos )
        {
          ++line_idx;  //not a recognizable metadata line - ignore it
          continue;
        }

        const string field = trim_copy( raw.substr( ann_pos + 2 ) );
        const string value = trim_copy( raw.substr( 0, ann_pos ) );
        if( !value.empty() )
        {
          if( iequals_ascii( field, "UUID" ) )
            uuid_ = value;
          else if( iequals_ascii( field, "Manufacturer" ) )
            manufacturer_ = value;
          else if( iequals_ascii( field, "InstrumentModel" ) )
            instrument_model_ = value;
          else if( iequals_ascii( field, "InstrumentID" ) )
            instrument_id_ = value;
          else if( iequals_ascii( field, "InstrumentType" ) )
            instrument_type_ = value;
          else if( iequals_ascii( field, "MeasurementLocationName" ) )
            measurement_location_name_ = value;
          else if( iequals_ascii( field, "MeasurementRemark" ) )
            remarks_.push_back( value );
          else if( iequals_ascii( field, "LaneNumber" ) )
          {
            // Like the PCF format, a lane number of zero means no lane number
            int lane = 0;
            if( parse_int( value.c_str(), value.size(), lane ) && (lane > 0) )
              lane_number_ = lane;
          }else if( icontains( field, "Inspection" ) )  // "DNDO%Inspection", or "DNDO.Inspection"
          {
            inspection_ = value;
          }else if( icontains( field, "Cargo" ) )       // "DNDOCargo"
          {
            remarks_.push_back( "CargoType: " + value );  //Same convention as PCF
          }else if( value != "0" )
          {
            remarks_.push_back( field + ": " + value );
          }
        }//if( !value.empty() )

        ++line_idx;
      }//while( metadata block )
    }else
    {
      // Format B: the first line must be a bare channel count, and the next
      //  non-blank line must be a record marker (keeps us from grabbing
      //  arbitrary text/CSV files).
      if( hdr_tokens.size() != 1 )
        throw runtime_error( "Not an ASC header" );
      int hdr_nchan = 0;
      if( !parse_int( hdr_tokens[0].c_str(), hdr_tokens[0].size(), hdr_nchan )
         || hdr_nchan < static_cast<int>(sm_min_channels)
         || hdr_nchan > static_cast<int>(sm_max_channels) )
        throw runtime_error( "Not an ASC channel-count header" );
      file_nchan = hdr_nchan;

      size_t peek = 1;
      while( peek < lines.size() && trim_copy(lines[peek]).empty() )
        ++peek;
      if( peek >= lines.size() || !is_record_marker( lines[peek] ) )
        throw runtime_error( "Bare-count ASC file not followed by a record marker" );
    }//if( Format A ) / else ( Format B )

    // Energy calibrations, by number of channels and coefficients, so records can share them.
    map<pair<size_t,vector<float>>,shared_ptr<EnergyCalibration>> energy_cals;

    // Parse each record.  Differs from GADRAS: any problem with a record makes the whole file
    //  fail to parse, whereas GADRAS keeps the records it read before the first one it cant read.
    while( line_idx < lines.size() )
    {
      // Advance to the next record marker (skipping any blank lines; GADRAS doesnt allow these).
      while( line_idx < lines.size() && !is_record_marker( lines[line_idx] ) )
      {
        if( !trim_copy( lines[line_idx] ).empty() )
          throw runtime_error( "Unexpected content between ASC records" );
        ++line_idx;
      }
      if( line_idx >= lines.size() )
        break;

      ++line_idx;  //consume the record marker
      if( line_idx >= lines.size() )
        throw runtime_error( "Record marker at end of file" );

      auto meas = make_shared<Measurement>();

      // Title line (with optional "Det=<name>" or "Det: <name>").  Differs from GADRAS: we dont
      //  recognize its convention of a detector name right after "Foreground" (etc), expand
      //  names like "A1" to "Aa1", or limit the search to the first 64 characters before any '<'.
      const size_t title_idx = line_idx;
      {
        string title, det_name;
        split_title_det_name( lines[title_idx], title, det_name );
        meas->title_ = title;
        meas->detector_name_ = det_name;
        meas->source_type_ = source_type_from_title( title );
      }//title block

      float livetime = 0.0f, realtime = 0.0f;
      size_t nchan = 0;

      // If the record has the layout GADRAS writes (title, description, source list, tag
      //  character, and date lines, then the timing line), we use the lines by position, like
      //  GADRAS reads them, with the same meaning as the corresponding PCF fields.  Otherwise we
      //  search for the timing line (differs from GADRAS, which only reads by position).
      //  Also differs from GADRAS: we trim the tag line, where GADRAS takes its first character.
      bool gadras_layout = ((title_idx + 5) < lines.size())
                           && (trim_copy( lines[title_idx + 3] ).size() <= 1);
      for( size_t i = title_idx; gadras_layout && (i < (title_idx + 5)); ++i )
        gadras_layout = !is_record_marker( lines[i] );
      gadras_layout = gadras_layout
                      && parse_timing_line( lines[title_idx + 5], livetime, realtime, nchan, true );

      if( gadras_layout )
      {
        const string description = trim_copy( lines[title_idx + 1] );
        const string source_list = trim_copy( lines[title_idx + 2] );
        const string tag = trim_copy( lines[title_idx + 3] );
        const string date = trim_copy( lines[title_idx + 4] );

        if( !description.empty() )
          meas->remarks_.push_back( "Description: " + description );
        if( !source_list.empty() )
          meas->remarks_.push_back( "Source: " + source_list );
        if( !tag.empty() )
          meas->pcf_tag_ = tag[0];
        if( !date.empty() )
        {
          meas->start_time_ = time_from_string( date );
          if( is_special( meas->start_time_ ) )
            meas->parse_warnings_.push_back( "Could not interpret start time '" + date + "'." );
        }

        line_idx = title_idx + 6;
      }else
      {
        // Read the preamble (date and metadata lines) until we reach the timing
        //  line.  In these formats the date/time is the line immediately before the
        //  timing line, so we buffer the (non-blank) preamble lines and only try to
        //  interpret the last one as a date - this avoids spurious date-parse
        //  attempts (and their log noise) on metadata lines.
        line_idx = title_idx + 1;
        bool found_timing = false;
        vector<string> preamble;
        const size_t max_preamble = 64;
        size_t scanned = 0;

        while( line_idx < lines.size() && (scanned++ < max_preamble) )
        {
          const string &line = lines[line_idx];

          if( is_record_marker( line ) )
            throw runtime_error( "Record missing its timing line" );

          if( parse_timing_line( line, livetime, realtime, nchan, false ) )
          {
            found_timing = true;
            ++line_idx;
            break;
          }

          const string trimmed = trim_copy( line );
          if( !trimmed.empty() )
            preamble.push_back( trimmed );
          ++line_idx;
        }//while( scanning preamble )

        if( !found_timing )
          throw runtime_error( "Could not find record timing line" );

        // The last preamble line is the date/time (if present and parseable).
        if( !preamble.empty() )
        {
          const time_point_t t = time_from_string( preamble.back() );
          if( !is_special(t) )
          {
            meas->start_time_ = t;
            preamble.pop_back();
          }
        }//if( !preamble.empty() )

        // Any remaining preamble lines become remarks; comma separated fields
        //  (e.g. "U1B_ID: 010, FilterID: 01, Temp(deg C): 20") become separate remarks.
        for( const string &pre : preamble )
        {
          if( pre.find(',') != string::npos )
          {
            vector<string> parts;
            split( parts, pre, "," );
            for( string &p : parts )
            {
              trim( p );
              if( !p.empty() )
                meas->remarks_.push_back( p );
            }
          }else
          {
            meas->remarks_.push_back( pre );
          }
        }//for( remaining preamble lines )
      }//if( gadras_layout ) / else

      // After the timing line comes the parameter array, followed by the <nchan> gamma counts,
      //  all whitespace separated and line-wrapped.  GADRAS reads exactly 10 parameters, then
      //  <nchan> counts, ignoring anything left on the last line.  For files with fewer values
      //  than that, we take the last <nchan> values as the spectrum, and ignore the parameters
      //  (differs from GADRAS, which would read on into the next record).
      vector<float> all_vals;
      all_vals.reserve( nchan + 16 );
      while( line_idx < lines.size() )
      {
        if( is_record_marker( lines[line_idx] ) )
          break;

        const string trimmed = trim_copy( lines[line_idx] );
        ++line_idx;
        if( trimmed.empty() )
          continue;

        vector<float> vals;
        if( !SpecUtils::split_to_floats( trimmed, vals ) )
          throw runtime_error( "Invalid channel data in ASC record" );
        all_vals.insert( all_vals.end(), vals.begin(), vals.end() );

        if( all_vals.size() > (nchan + 4096) )  //guard against runaway records
          throw runtime_error( "ASC record contained too many values" );
      }//while( reading parameter + channel data )

      if( all_vals.size() < nchan )
        throw runtime_error( "ASC record did not contain the declared number of channels" );

      // Skip records that are too small to be a real gamma spectrum: zero-channel
      //  analysis entries (e.g. "GTH: Pk/Avg=..."), and records with too few
      //  channels for SpecUtils to assign a sane default calibration (a linear
      //  0-3000 keV default needs >= 7 channels).  These are analysis fragments,
      //  not spectra.  Differs from GADRAS, which keeps them.
      if( nchan < sm_min_record_channels )
        continue;

      // The file-level channel count is the maximum for any record, so a record with more channels
      //  suggests a corrupt or unusual file, but we still keep the record (the timing-line count
      //  is authoritative).
      if( (file_nchan >= 0) && (nchan > static_cast<size_t>(file_nchan)) )
        meas->parse_warnings_.push_back( "Record channel count (" + std::to_string(nchan)
          + ") is larger than the file-level declared channel count ("
          + std::to_string(file_nchan) + ")." );

      const bool have_params = (all_vals.size() >= (nchan + sm_num_record_params));
      const vector<float>::const_iterator counts_begin
                          = have_params ? (begin(all_vals) + sm_num_record_params)
                                        : (end(all_vals) - static_cast<ptrdiff_t>(nchan));
      auto channel_counts = make_shared<vector<float>>( counts_begin, counts_begin + nchan );
      for( float &v : *channel_counts )
      {
        if( !std::isfinite( v ) )
          v = 0.0f;
      }

      if( all_vals.size() > (nchan + sm_num_record_params) )
        meas->parse_warnings_.push_back( "Ignored " + std::to_string(all_vals.size() - nchan - sm_num_record_params)
                                         + " values after the channel counts." );

      // The parameters GADRAS writes; see sm_num_record_params.
      vector<float> record_ecal;
      if( have_params )
      {
        // GADRAS scales the counts by any positive multiplier other than one
        const float multiplier = all_vals[2];
        if( (multiplier > 0.0f) && (multiplier != 1.0f) && std::isfinite( multiplier ) )
        {
          for( float &v : *channel_counts )
            v *= multiplier;
        }

        record_ecal.assign( begin(all_vals) + 3, begin(all_vals) + 8 );

        const float occupied = all_vals[8];
        if( occupied > 0.5f )
          meas->occupied_ = OccupancyStatus::Occupied;
        else if( occupied < -0.5f )
          meas->occupied_ = OccupancyStatus::NotOccupied;

        const float neutrons = all_vals[9];
        if( (neutrons > 0.0f) && std::isfinite( neutrons ) )
        {
          meas->contained_neutron_ = true;
          meas->neutron_counts_.assign( 1, neutrons );
          meas->neutron_counts_sum_ = neutrons;
        }
      }//if( record has the parameters GADRAS writes )

      double countssum = 0.0;
      for( const float v : *channel_counts )
        countssum += v;

      // Differs from GADRAS: it sets a zero real time to the live time; we leave it as zero
      //  (unknown).
      meas->live_time_ = livetime;
      meas->real_time_ = realtime;
      meas->gamma_count_sum_ = countssum;
      meas->gamma_counts_ = channel_counts;

      // Use the records energy calibration, like GADRAS does, or if it doesnt have one, the
      //  file-level ECAL calibration (Format A); a calibration is only useful if it has a
      //  non-zero term after the offset.  If neither, a default is assigned in cleanup_after_load.
      //  Differs from GADRAS: it ignores the ECAL header, and uses its default calibration.
      for( const vector<float> *cal_coeffs : { &record_ecal, &ecal_coeffs } )
      {
        vector<float> coeffs = *cal_coeffs;
        while( !coeffs.empty() && (coeffs.back() == 0.0f) )
          coeffs.pop_back();

        if( (coeffs.size() < 2)
           || std::any_of( begin(coeffs), end(coeffs), []( const float c ){ return !std::isfinite( c ); } ) )
          continue;

        shared_ptr<EnergyCalibration> &cal = energy_cals[make_pair( nchan, coeffs )];
        try
        {
          if( !cal )
          {
            auto newcal = make_shared<EnergyCalibration>();
            newcal->set_full_range_fraction( nchan, coeffs, {} );
            cal = newcal;
          }
          meas->energy_calibration_ = cal;
          break;
        }catch( std::exception & )
        {
          meas->parse_warnings_.push_back( "Failed to interpret ASC energy calibration." );
        }
      }//for( record, then file-level, calibration coefficients )

      measurements_.push_back( meas );
    }//while( parsing records )

    if( measurements_.empty() )
      throw runtime_error( "No spectra found in ASC file" );

    // Like the PCF format, if some records have neutron counts, we'll take all records as having
    //  a neutron detector.
    const bool any_neutrons = std::any_of( begin(measurements_), end(measurements_),
                    []( const shared_ptr<Measurement> &m ){ return m->contained_neutron_; } );
    for( size_t i = 0; any_neutrons && (i < measurements_.size()); ++i )
    {
      Measurement &m = *measurements_[i];
      if( !m.contained_neutron_ )
      {
        m.contained_neutron_ = true;
        m.neutron_counts_.assign( 1, 0.0f );
        m.neutron_counts_sum_ = 0.0;
      }
    }//for( loop over measurements )

    // Like PCF files, if all records with a detector name have the same name, records without one
    //  are taken to be from that detector (e.g., GADRAS inject output has titles like "Background"
    //  and "Survey 1 Det=Aa1 Foreground").
    set<string> det_names;
    for( const shared_ptr<Measurement> &m : measurements_ )
      det_names.insert( m->detector_name_ );

    if( (det_names.size() == 2) && det_names.count( "" ) )
    {
      const string det_name = *det_names.rbegin();  //The empty name sorts first
      for( const shared_ptr<Measurement> &m : measurements_ )
      {
        if( m->detector_name_.empty() )
          m->detector_name_ = det_name;
      }
      det_names.erase( "" );
    }//if( one named detector, and some records without a name )

    // Like PCF files, keep the records in file order (GADRAS refers to records by index), with a
    //  new sample each time a detector repeats.  Records without a detector name, in files with
    //  other names, are their own sample, so e.g. a background isnt summed with foregrounds.
    const bool mixed_names = (det_names.size() > 1) && det_names.count( "" );
    int sample_num = 1;
    set<string> detectors_seen;
    for( size_t i = 0; i < measurements_.size(); ++i )
    {
      const string &name = measurements_[i]->detector_name_;
      const bool unnamed_boundary = mixed_names && (i > 0)
                                    && (name.empty() || measurements_[i-1]->detector_name_.empty());
      if( detectors_seen.count( name ) || unnamed_boundary )
      {
        ++sample_num;
        detectors_seen.clear();
      }
      measurements_[i]->sample_number_ = sample_num;
      detectors_seen.insert( name );
    }//for( loop over measurements )

    // Order the records of each sample by detector, like other formats, and keep the sample
    //  numbers we assigned (a normal cleanup would renumber samples by time if the detectors of a
    //  sample have different start times).
    std::stable_sort( begin(measurements_), end(measurements_),
      []( const shared_ptr<Measurement> &lhs, const shared_ptr<Measurement> &rhs ) -> bool {
        if( lhs->sample_number_ != rhs->sample_number_ )
          return (lhs->sample_number_ < rhs->sample_number_);
        return (lhs->detector_name_ < rhs->detector_name_);
    } );

    cleanup_after_load( DontChangeOrReorderSamples );

    return true;
  }catch( std::exception & )
  {
    reset();
    input.clear();
    input.seekg( orig_pos, ios::beg );
  }//try / catch

  return false;
}//bool load_from_asc( std::istream &input )


bool SpecFile::write_asc( std::ostream &output ) const
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );

  // GADRAS is mostly used on Windows, so its files use DOS line endings (differs from GADRAS on
  //  other platforms, which uses the native line ending; GADRAS reads either).
  const char * const eol = "\r\n";

  try
  {
    // Records without enough gamma channels are skipped, as they wont be read back in (differs
    //  from GADRAS, which writes them); any neutron counts they have are added to the first record
    //  of the same sample.
    vector<shared_ptr<const Measurement>> meass;
    map<int,double> extra_neutrons;  //sample number to neutron counts of skipped records
    set<string> gamma_det_names;
    size_t max_nchannel = 0;
    for( const shared_ptr<Measurement> &m : measurements_ )
    {
      if( !m )
        continue;

      if( !m->gamma_counts_ || (m->gamma_counts_->size() < sm_min_record_channels) )
      {
        if( m->contained_neutron_ )
          extra_neutrons[m->sample_number_] += m->neutron_counts_sum_;
        continue;
      }

      meass.push_back( m );
      gamma_det_names.insert( m->detector_name_ );
      max_nchannel = std::max( max_nchannel, m->gamma_counts_->size() );
    }//for( const shared_ptr<Measurement> &m : measurements_ )

    if( meass.empty() )
      throw runtime_error( "No gamma spectra to write to ASC." );

    vector<array<float,5>> record_cals( meass.size() );
    for( size_t i = 0; i < meass.size(); ++i )
      record_cals[i] = frf_coefficients( *meass[i] );

    // Header line, like "  4096 ECAL 0.00 3000.00 0.00 0.00 0.00".
    //  Differs from GADRAS: it writes the coefficients as fixed-width columns, but then can't read
    //  its own files that have the DNDO block, as it requires each coefficient to start right
    //  after a single space, and be at most 10 characters.  Also, it writes values left over
    //  from no particular record; GADRAS ignores these values,
    //  using each records calibration, but readers (including older versions of this code) may
    //  use the header calibration for records without one, so we only give it if every record
    //  has one.
    const auto has_calibration = []( const array<float,5> &coefs ) -> bool {
      return std::any_of( begin(coefs) + 1, end(coefs), []( const float c ){ return (c != 0.0f); } );
    };
    const array<float,5> header_cal = std::all_of( begin(record_cals), end(record_cals), has_calibration )
                                      ? record_cals.front()
                                      : array<float,5>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };

    char buffer[64];
    snprintf( buffer, sizeof(buffer), "%6i ECAL", static_cast<int>(max_nchannel) );
    output << buffer;
    for( const float coef : header_cal )
    {
      snprintf( buffer, sizeof(buffer), "%.2f", coef );
      output << ' ' << ((strlen(buffer) <= 10) ? buffer : "0.00");
    }
    output << eol;

    // The DNDO block of file-level information, which is equivalent to the PCF "DHS" header.
    //  GADRAS reads these lines by position, truncating each value to its field length; like
    //  GADRAS, we write a number for the integer fields, even if zero.
    //  Differs from GADRAS: it only writes this block if the inspection field is set.
    // The measurement remark field holds the first remark that isnt for one of the other fields
    const char * const dndo_labels[] = { "ItemDescription", "CargoType", "ItemToDetectorDistance",
      "OccupancyNumber", "Occupancy number", "MeasurementCoordinates" };
    const vector<string>::const_iterator remark_pos = std::find_if( begin(remarks_), end(remarks_),
                                                                    [&dndo_labels]( const string &r ){
      return std::none_of( std::begin(dndo_labels), std::end(dndo_labels),
                          [&r]( const char *label ){ return SpecUtils::istarts_with( r, label ); } );
    } );
    const string remark = (remark_pos == end(remarks_)) ? string() : *remark_pos;

    string coordinates = remark_value( remarks_, "MeasurementCoordinates" );
    if( has_gps_info() )
    {
      // Same as PCF: as many decimals as fit in the 16 characters available
      for( int ndecimals = 7; ndecimals > 2; --ndecimals )
      {
        snprintf( buffer, sizeof(buffer), "%.*f,%.*f", ndecimals, mean_latitude(), ndecimals, mean_longitude() );
        coordinates = buffer;
        if( coordinates.size() <= 16 )
          break;
      }
    }//if( has_gps_info() )

    const auto int16_str = []( int value ) -> string {
      value = std::max( 0, std::min( value, 32767 ) );  //16-bit integers in GADRAS (and PCF files)
      return std::to_string( value );
    };

    const string item_dist_str = remark_value( remarks_, "ItemToDetectorDistance" );
    int item_dist = 0;
    SpecUtils::parse_int( item_dist_str.c_str(), item_dist_str.size(), item_dist );

    const vector<pair<string,const char *>> dndo_lines = {
      { clean_line( uuid_, 36 ),                                           "UUID" },
      { clean_line( inspection_, 16 ),                                     "DNDO%Inspection" },
      { int16_str( lane_number_ ),                                         "LaneNumber" },
      { clean_line( remark, 26 ),                                          "MeasurementRemark" },
      { clean_line( instrument_type_, 28 ),                                "InstrumentType" },
      { clean_line( manufacturer_, 28 ),                                   "Manufacturer" },
      { clean_line( instrument_model_, 18 ),                               "InstrumentModel" },
      { clean_line( instrument_id_, 18 ),                                  "InstrumentID" },
      { clean_line( remark_value( remarks_, "ItemDescription" ), 20 ),     "ItemDescription" },
      { clean_line( measurement_location_name_, 16 ),                      "MeasurementLocationName" },
      { clean_line( coordinates, 16 ),                                     "MeasurementCoordinates" },
      { int16_str( item_dist ),                                            "ItemToDetectorDistance" },
      { int16_str( occupancy_number_from_remarks() ),                      "OccupancyNumber" },
      { clean_line( remark_value( remarks_, "CargoType" ), 16 ),           "DNDOCargo" }
    };

    const bool have_dndo_info = std::any_of( begin(dndo_lines), end(dndo_lines),
      []( const pair<string,const char *> &field ){ return !field.first.empty() && (field.first != "0"); } );

    for( size_t i = 0; have_dndo_info && (i < dndo_lines.size()); ++i )
    {
      string line = dndo_lines[i].first;
      line.resize( sm_dndo_value_width, ' ' );
      output << line << "! " << dndo_lines[i].second << eol;
    }

    // GADRAS writes empty title, description, and source lines, as well as the tag, as a space
    const auto line_or_space = []( const string &line ) -> string {
      return line.empty() ? string(" ") : line;
    };

    // Live and real times must be valid for the record to be read back in
    const auto valid_time = []( const float t ) -> float {
      return (std::isfinite( t ) && (t > 0.0f)) ? std::min( t, sm_max_time ) : 0.0f;
    };

    // The records
    for( size_t index = 0; index < meass.size(); ++index )
    {
      const Measurement &meas = *meass[index];

      output << "! Record # " << (index + 1) << eol;
      output << line_or_space( record_title( meas, (gamma_det_names.size() > 1) ) ) << eol;
      output << line_or_space( clean_line( remark_value( meas.remarks_, "Description:" ), sm_max_title_len ) ) << eol;
      output << line_or_space( clean_line( remark_value( meas.remarks_, "Source:" ), sm_max_title_len ) ) << eol;

      // Differs from GADRAS: we also replace a '!' tag, which would be read as a record marker.
      const char tag = meas.pcf_tag_;
      output << (((tag > ' ') && (tag <= '~') && (tag != '!')) ? tag : ' ') << eol;

      // Differs from GADRAS: an unknown start time is an empty line, instead of 23 spaces.
      if( !is_special( meas.start_time_ ) )
        output << SpecUtils::to_vax_string( meas.start_time_ );
      output << eol;

      const vector<float> &counts = *meas.gamma_counts_;
      output << print_fixed( valid_time( meas.live_time_ ), 2 ) << ' '
             << print_fixed( valid_time( meas.real_time_ ), 2 ) << ' ' << counts.size() << eol;

      // Half-life, molecular weight, multiplier, energy calibration, occupancy, and neutron counts.
      //  Differs from GADRAS: values are single space separated, instead of fixed width.
      const array<float,5> &ecal = record_cals[index];
      float occupancy = 0.0f;
      switch( meas.occupied_ )
      {
        case OccupancyStatus::Occupied:    occupancy = 1.0f;  break;
        case OccupancyStatus::NotOccupied: occupancy = -1.0f; break;
        case OccupancyStatus::Unknown:     occupancy = 0.0f;  break;
      }
      double neutron_sum = meas.contained_neutron_ ? meas.neutron_counts_sum_ : 0.0;
      const map<int,double>::iterator extra_pos = extra_neutrons.find( meas.sample_number_ );
      if( extra_pos != end(extra_neutrons) )
      {
        neutron_sum += extra_pos->second;
        extra_neutrons.erase( extra_pos );
      }
      const float neutrons = static_cast<float>( neutron_sum );

      const float params[sm_num_record_params] = { 0.0f, 0.0f, 0.0f,
        ecal[0], ecal[1], ecal[2], ecal[3], ecal[4], occupancy, neutrons };
      for( size_t i = 0; i < sm_num_record_params; ++i )
        output << (i ? " " : "") << print_param( params[i] );
      output << eol;

      // Like GADRAS, counts that are all integers are written as integers, wrapping lines after
      //  76 characters, and otherwise in exponential notation with the width GADRAS uses (10
      //  characters, or 11 if any are negative), eight per line when they fit in that width.
      //  Differs from GADRAS: it truncates each value, and treats them all as integers if each is
      //  at most 0.001 above its truncation (so 4.9999 makes it write the whole spectrum in
      //  exponential notation), and writes non-integer values with only four significant figures.
      bool integral = true, any_negative = false;
      for( const float y : counts )
      {
        integral = integral && std::isfinite( y ) && (std::fabs( y ) <= 1.0E8f) && (y == std::round( y ));
        any_negative = any_negative || (y < 0.0f);
      }
      const int exponential_width = any_negative ? 11 : 10;

      size_t line_len = 0;
      for( size_t i = 0; i < counts.size(); ++i )
      {
        // Keep values in a range that reads back in as a float, after rounding for printing, and
        //  write non-finite values as zero (differs from GADRAS, which writes them as-is).
        const float y = std::isfinite( counts[i] ) ? std::max( -3.0E38f, std::min( counts[i], 3.0E38f ) ) : 0.0f;
        const bool last = ((i + 1) == counts.size());

        if( integral )
        {
          const string value = std::to_string( static_cast<long long>( std::round( y ) ) );
          output << value;
          line_len += value.size() + 1;
          if( last || (line_len > 76) )
          {
            output << eol;
            line_len = 0;
          }else
          {
            output << ' ';
          }
        }else
        {
          // A leading space separates values, even when they need more digits than fit the width
          const string value = " " + print_exponential( y, exponential_width - 1 );
          output << value;
          line_len += value.size();
          if( last || (line_len >= 80) )
          {
            output << eol;
            line_len = 0;
          }
        }//if( integral ) / else
      }//for( loop over channels )
    }//for( loop over records )

    return !output.bad();
  }catch( std::exception & )
  {
  }

  return false;
}//bool write_asc( std::ostream &output ) const

}//namespace SpecUtils
