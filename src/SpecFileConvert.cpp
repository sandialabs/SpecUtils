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

#include "SpecUtils_config.h"

#include <map>
#include <set>
#include <cctype>
#include <cstdio>
#include <tuple>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>

#include "SpecUtils/DateTime.h"
#include "SpecUtils/SpecFile.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/Filesystem.h"
#include "SpecUtils/SpecFileConvert.h"
#include "SpecUtils/EnergyCalibration.h"

#ifndef _WIN32
#include <sys/stat.h>
#endif

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include "SpecUtils/UriSpectrum.h"
#endif

#if( SpecUtils_ENABLE_D3_CHART )
#include "SpecUtils/D3SpectrumExport.h"
#if( !SpecUtils_D3_SUPPORT_FILE_STATIC )
#include "D3SpectrumExportResources.h"
#endif
#endif

using namespace std;

namespace
{
using namespace SpecUtils;
using namespace SpecUtils::Convert;

typedef shared_ptr<const Measurement> MeasPtr;


/** Forwards messages to the users handler, if there is one. */
class Messenger
{
public:
  explicit Messenger( const MessageHandler &handler ) : m_handler( handler ) {}

  void info( const string &msg ) const { send( MessageLevel::Info, msg ); }
  void warn( const string &msg ) const { send( MessageLevel::Warning, msg ); }
  void error( const string &msg ) const { send( MessageLevel::Error, msg ); }

private:
  void send( const MessageLevel level, const string &msg ) const
  {
    if( m_handler )
      m_handler( level, msg );
  }

  const MessageHandler &m_handler;
};//class Messenger


struct FormatName
{
  const char *name;
  Format format;
};//struct FormatName

const FormatName ns_format_names[] = {
  { "2006n42",  Format::N42_2006 },
  { "2012n42",  Format::N42_2012 },
  { "asc",      Format::Asc },
  { "asciispc", Format::SpcAscii },
  { "calp",     Format::CALp },
  { "chn",      Format::Chn },
  { "cnf",      Format::Cnf },
  { "css",      Format::Html },
  { "csv",      Format::Csv },
  { "dat",      Format::ExploraniumDat },
  { "fltspc",   Format::SpcBinaryFloat },
  { "gr130",    Format::ExploraniumGr130v0 },
  { "gr135",    Format::ExploraniumGr135v2 },
  { "html",     Format::Html },
  { "intspc",   Format::SpcBinaryInt },
  { "js",       Format::Html },
  { "json",     Format::Json },
  { "n42",      Format::N42_2012 },
  { "pcf",      Format::Pcf },
  { "spc",      Format::Spc },
  { "spe",      Format::SpeIaea },
  { "tka",      Format::Tka },
  { "txt",      Format::Txt },
  { "uri",      Format::Uri },
  { "xml",      Format::N42_2006 }
};//ns_format_names


struct ModelName
{
  const char *name;
  InstrumentModel model;
};//struct ModelName

const ModelName ns_model_names[] = {
  { "DetectiveEX",       InstrumentModel::DetectiveEX },
  { "DetectiveDX",       InstrumentModel::DetectiveDX },
  { "uDetective",        InstrumentModel::MicroDetective },
  { "DetectiveEX100",    InstrumentModel::DetectiveEX100 },
  { "DetectiveDX100",    InstrumentModel::DetectiveDX100 },
  { "GR130",             InstrumentModel::GR130 },
  { "GR135",             InstrumentModel::GR135 },
  { "identiFINDER1",     InstrumentModel::IdentiFinder1 },
  { "identiFINDERNG",    InstrumentModel::IdentiFinderNG },
  { "identiFINDERLaBr3", InstrumentModel::IdentiFinderLaBr3 }
};//ns_model_names


/** Extensions of files we can read; when naming output files after the input, these get removed. */
const char * const ns_spectrum_extensions[] = {
  "txt", "csv", "pcf", "xml", "n42", "chn", "spc", "dat", "cnf", "spe", "js", "json", "html", "css",
  "phd", "lzs", "lis", "mca", "gam", "mps", "spm", "icd", "tka", "rco", "uri", "asc", "mpa", "gxml",
  "jac", "spex", "spef", "sps", "iec", "icd1", "root"
};


/** The file extension, without the leading dot, or empty if there isnt one.
 Leading dots (e.g., ".profile") are not considered to start an extension.
 */
string extension( const string &path )
{
  const string::size_type pos = path.find_last_of( '.' );
  if( (pos == string::npos) || (pos == 0) || ((pos + 1) >= path.size()) )
    return "";
  return path.substr( pos + 1 );
}//string extension( const string & )


/** Gives the last part of a path, or empty if there isnt one; e.g., for "..", or "some_dir/".

 SpecUtils::filename(...) gives "..", and "some_dir", for these on Windows, but not on other operating systems.
 */
string leaf_name( const string &path )
{
#ifdef _WIN32
  const bool ends_in_separator = (!path.empty() && ((path.back() == '/') || (path.back() == '\\')));
#else
  const bool ends_in_separator = (!path.empty() && (path.back() == '/'));
#endif

  const string name = ends_in_separator ? string() : filename( path );
  return ((name == ".") || (name == "..")) ? string() : name;
}//string leaf_name( const string &path )


unique_ptr<ifstream> open_input( const string &path )
{
#ifdef _WIN32
  return make_unique<ifstream>( convert_from_utf8_to_utf16(path).c_str(), ios_base::binary | ios_base::in );
#else
  return make_unique<ifstream>( path.c_str(), ios_base::binary | ios_base::in );
#endif
}//open_input(...)


shared_ptr<ostream> open_output_file( const string &path )
{
#ifdef _WIN32
  return make_shared<ofstream>( convert_from_utf8_to_utf16(path).c_str(), ios_base::binary | ios_base::out );
#else
  return make_shared<ofstream>( path.c_str(), ios_base::binary | ios_base::out );
#endif
}//open_output_file(...)


/** Returns if both paths are for the same existing file, even if the paths are written differently. */
bool is_same_file( const string &lhs, const string &rhs )
{
#ifdef _WIN32
  string lhs_path = lhs, rhs_path = rhs;
  return is_file( lhs ) && is_file( rhs )
         && make_canonical_path( lhs_path ) && make_canonical_path( rhs_path )
         && iequals_ascii( lhs_path, rhs_path );
#else
  struct stat lhs_stat, rhs_stat;
  return (stat( lhs.c_str(), &lhs_stat ) == 0) && (stat( rhs.c_str(), &rhs_stat ) == 0)
         && (lhs_stat.st_dev == rhs_stat.st_dev) && (lhs_stat.st_ino == rhs_stat.st_ino);
#endif
}//bool is_same_file( const string &lhs, const string &rhs )


/** Needs to be called after changing which measurements are in the file. */
void cleanup( SpecFile &spec, const unsigned int flags = SpecFile::CleanupAfterLoadFlags::StandardCleanup )
{
  spec.set_uuid( "" );
  spec.cleanup_after_load( flags );
}


void sum_to_single_record( SpecFile &spec )
{
  const shared_ptr<Measurement> summed
            = spec.sum_measurements( spec.sample_numbers(), spec.detector_names(), nullptr );

  spec.remove_measurements( spec.measurements() );
  spec.add_measurement( summed, true );
  cleanup( spec );
}//void sum_to_single_record( SpecFile &spec )


/** Replaces all measurements in the file. */
void replace_measurements( SpecFile &spec, const vector<shared_ptr<Measurement>> &replacements )
{
  spec.remove_measurements( spec.measurements() );
  for( const shared_ptr<Measurement> &m : replacements )
    spec.add_measurement( m, false );
  cleanup( spec, SpecFile::CleanupAfterLoadFlags::DontChangeOrReorderSamples );
}//void replace_measurements(...)


void sum_detectors_per_sample( SpecFile &spec, const Messenger &msg )
{
  const vector<string> detectors = spec.detector_names();

  vector<shared_ptr<Measurement>> summed;
  for( const int sample : spec.sample_numbers() )
  {
    const vector<MeasPtr> sample_meass = spec.sample_measurements( sample );
    if( sample_meass.empty() )
      continue;

    if( sample_meass.size() == 1 )
    {
      auto m = make_shared<Measurement>( *sample_meass[0] );
      m->set_detector_name( "summed" );
      summed.push_back( m );
      continue;
    }//if( only a single detector for this sample )

    // TODO: summing will fail if we dont have any Measurements with gamma spectra that have valid
    //       energy calibrations (e.g., all Measurements are neutrons) - we should handle this case
    shared_ptr<Measurement> m;
    try
    {
      m = spec.sum_measurements( {sample}, detectors, nullptr );
    }catch( std::exception & )
    {
    }

    if( !m )
    {
      msg.error( "Error summing records for sample " + to_string(sample) + " - omitting the "
                 + to_string(sample_meass.size()) + " records for this sample number." );
      continue;
    }

    set<string> titles;
    bool all_background = true;
    for( const MeasPtr &orig : sample_meass )
    {
      if( !orig->title().empty() )
        titles.insert( orig->title() );

      all_background &= (icontains( orig->title(), "Background")
                         || (orig->source_type() == SourceType::Background)
                         || (spec.passthrough() && (orig->occupied() == OccupancyStatus::NotOccupied)));
    }//for( const MeasPtr &orig : sample_meass )

    m->set_detector_name( "summed" );
    m->set_sample_number( sample );
    m->set_title( (titles.size() == 1) ? *begin(titles) : string(all_background ? "Background" : "") );
    summed.push_back( m );
  }//for( const int sample : spec.sample_numbers() )

  replace_measurements( spec, summed );
}//void sum_detectors_per_sample(...)


void sum_samples_per_detector( SpecFile &spec, const Messenger &msg )
{
  const set<int> samples = spec.sample_numbers();

  vector<shared_ptr<Measurement>> summed;
  for( const string &detector : spec.detector_names() )
  {
    vector<MeasPtr> det_meass;
    for( const int sample : samples )
    {
      const MeasPtr m = spec.measurement( sample, detector );
      if( m )
        det_meass.push_back( m );
    }

    if( det_meass.empty() )
      continue;

    // TODO: summing will fail if we dont have any Measurements with gamma spectra that have valid
    //       energy calibrations (e.g., this is a neutron detector) - we should handle this case
    shared_ptr<Measurement> m;
    try
    {
      if( det_meass.size() == 1 )
        m = make_shared<Measurement>( *det_meass.front() );
      else
        m = spec.sum_measurements( samples, {detector}, nullptr );
    }catch( std::exception & )
    {
    }

    if( !m )
    {
      msg.error( "Error summing records for detector '" + detector + "' - omitting the "
                 + to_string(det_meass.size()) + " records for this detector." );
      continue;
    }

    m->set_detector_name( detector );
    m->set_sample_number( 1 );
    summed.push_back( m );
  }//for( const string &detector : spec.detector_names() )

  replace_measurements( spec, summed );
}//void sum_samples_per_detector(...)


/** If the same data is given with multiple energy calibrations, tries to keep only the best one.

 Calibrations that have been seen include:
   - "CmpEnCal", and "LinEnCal"
   - "2.5MeV" vs "9MeV"
   - "EnergyCalibration", "LowEnergyCalibration", vs "FullEnergyCalibration"
 */
void keep_preferred_energy_cal( SpecFile &spec, const Messenger &msg )
{
  const set<string> variants = spec.energy_cal_variants();
  if( variants.size() < 2 )
    return;

  string preferred;
  for( const string &variant : variants )
  {
    if( icontains( variant, "Lin" ) )
      preferred = variant;
  }

  if( preferred.empty() )
  {
    // Returns the number right before "MeV", or negative if there isnt one.
    auto variant_mev = []( string str ) -> double {
      to_lower_ascii( str );
      const size_t pos = str.find( "mev" );
      if( pos == string::npos )
        return -999.9;

      str = str.substr( 0, pos );
      trim( str );

      size_t start = str.size();
      while( start && (isdigit( static_cast<unsigned char>(str[start-1]) )
                       || (str[start-1] == '.') || (str[start-1] == ',')) )
        --start;

      double val;
      return (stringstream(str.substr(start)) >> val) ? val : -999.9;
    };//variant_mev lambda

    double max_energy = 0.0;
    for( const string &variant : variants )
    {
      const double energy = variant_mev( variant );
      if( energy > max_energy )
      {
        max_energy = energy;
        preferred = variant;
      }
    }//for( const string &variant : variants )
  }//if( preferred.empty() )

  if( !preferred.empty() )
  {
    spec.keep_energy_cal_variants( {preferred} );
    return;
  }

  string names;
  for( const string &variant : variants )
    names += (names.empty() ? "" : ", ") + variant;
  msg.warn( "Couldn't identify a preferred energy variant out of {" + names
            + "} - so including all energy calibrations" );
}//void keep_preferred_energy_cal(...)


void filter_detectors( SpecFile &spec, const TransformOptions &options,
                       const string &name, const Messenger &msg )
{
  if( options.exclude_detectors.empty() && options.include_detectors.empty() )
    return;

  auto warn_no_detector = [&]( const string &detector ){
    msg.warn( "Warning: input file '" + name + "', does not contain a detector named '" + detector
              + "' - ignoring." );
  };

  vector<string> keep = spec.detector_names();

  for( const string &detector : options.exclude_detectors )
  {
    const auto pos = std::find( begin(keep), end(keep), detector );
    if( pos == end(keep) )
      warn_no_detector( detector );
    else
      keep.erase( pos );
  }//for( const string &detector : options.exclude_detectors )

  if( !options.include_detectors.empty() )
  {
    vector<string> included;
    for( const string &detector : options.include_detectors )
    {
      if( std::find( begin(keep), end(keep), detector ) == end(keep) )
        warn_no_detector( detector );
      else
        included.push_back( detector );
    }
    keep.swap( included );
  }//if( !options.include_detectors.empty() )

  if( keep.empty() )
    throw ConvertError( ExitCode::WriteFailed, "There were no detectors left, after filtering for"
                        " input file '" + name + "' - skipping file." );

  vector<MeasPtr> to_remove;
  for( const MeasPtr &m : spec.measurements() )
  {
    if( std::find( begin(keep), end(keep), m->detector_name() ) == end(keep) )
      to_remove.push_back( m );
  }

  spec.remove_measurements( to_remove );
  cleanup( spec );
}//void filter_detectors(...)


/** Removes all measurements the passed in function returns true for. */
template<class Fcn>
void remove_measurements_if( SpecFile &spec, const Fcn &should_remove )
{
  vector<MeasPtr> to_remove;
  for( const MeasPtr &m : spec.measurements() )
  {
    if( should_remove( *m ) )
      to_remove.push_back( m );
  }

  if( to_remove.empty() )
    return;

  spec.remove_measurements( to_remove );
  cleanup( spec );
}//void remove_measurements_if(...)


/** Renames detectors all at once, so names can be swapped, or reused, no matter the order given.
 @returns the renames that there wasnt a detector for.
 */
vector<pair<string,string>> rename_detectors( SpecFile &spec, const vector<pair<string,string>> &renames,
                                              const Messenger &msg )
{
  const vector<string> orig_names = spec.detector_names();

  vector<pair<string,string>> not_found, to_do;
  for( const auto &from_to : renames )
  {
    const bool exists = std::count( begin(orig_names), end(orig_names), from_to.first );
    const bool repeated = std::any_of( begin(to_do), end(to_do), [&from_to]( const pair<string,string> &other ){
      return (other.first == from_to.first);
    } );
    ((exists && !repeated) ? to_do : not_found).push_back( from_to );
  }

  // Remove any renames that would give two detectors the same name; removing one can cause a conflict
  //  with another one, so we need to start over after each one.
  for( size_t i = 0; i < to_do.size(); )
  {
    set<string> taken( begin(orig_names), end(orig_names) );
    for( const auto &from_to : to_do )
      taken.erase( from_to.first );

    for( i = 0; (i < to_do.size()) && taken.insert(to_do[i].second).second; )
      ++i;

    if( i < to_do.size() )
    {
      msg.warn( "Warning: not renaming detector '" + to_do[i].first + "' to '" + to_do[i].second
                + "', since there is another detector with that name" );
      to_do.erase( begin(to_do) + i );
      i = 0;
    }
  }//for( loop until there are no conflicts )

  auto temporary_name = []( const size_t i ){ return "\x01 temporary name " + to_string(i); };

  for( size_t i = 0; i < to_do.size(); ++i )
    spec.change_detector_name( to_do[i].first, temporary_name(i) );
  for( size_t i = 0; i < to_do.size(); ++i )
    spec.change_detector_name( temporary_name(i), to_do[i].second );

  return not_found;
}//rename_detectors(...)


/** Checks if the starting 3 or 4 letters are consistent with N42 naming scheme.

 Doesnt check letters after this in case we have already prepended the name with the N42 name, or
 energy cal info got appended to name.  Not case sensitive (e.g, "ba3" is acceptable).
 */
bool is_n42_name( const string &name )
{
  if( name.size() < 3 )
    return false;

  const char column = static_cast<char>( toupper( static_cast<unsigned char>(name[0]) ) );
  const char panel = static_cast<char>( toupper( static_cast<unsigned char>(name[1]) ) );

  return (column >= 'A') && (column <= 'D')
         && (panel >= 'A') && (panel <= 'H')
         && (name[2] >= '1') && (name[2] <= '8')
         && ((name.size() < 4) || (name[3] == 'n') || (name[3] == 'N') || (name[3] == ' ') || (name[3] == '_'));
}//bool is_n42_name( const string &name )


/** Returns the N42 name that a detectors existing name implies, or empty if it doesnt imply one. */
string implied_n42_name( const string &name )
{
  auto is_digit = []( const char c ){ return (c >= '0') && (c <= '9'); };

  // A few RPMs name their detectors as "A1", "A2", "B1", "B2", which are actually valid according to
  //  N42-2006, but it seems the convention has moved so that programs expect "Aa1", "Aa2", "Ba1".
  if( name.size() == 2 )
  {
    const char column = static_cast<char>( toupper( static_cast<unsigned char>(name[0]) ) );
    if( (column >= 'A') && (column <= 'H') && (name[1] >= '1') && (name[1] <= '8') )
      return string(1,column) + "a" + name[1];
  }//if( name.size() == 2 )

  // Names like "DetectorInfoPan1DetG2"
  if( (name.size() == 21) && istarts_with( name, "DetectorInfoPan" )
      && iequals_ascii( name.substr(16,4), "DetG" ) && is_digit( name[15] ) && is_digit( name[20] ) )
  {
    return string( 1, static_cast<char>('A' + (name[15] - '1')) ) + "a" + name[20];
  }

  return "";
}//string implied_n42_name( const string &name )


/** Prepends a N42 name to spectroscopic detectors (and their neutron detector - e.g., if "VD1" and
 "VD1N" exist, both are changed) whose names dont already start with one.

 This is primarily useful for applications that rely on detector names.
 This function is really a hack at the moment; there is room for much improvement.
 */
void normalize_detector_names( SpecFile &spec, const TransformOptions &options, const Messenger &msg )
{
  set<string> dont_change;
  for( const auto &from_to : options.rename_detectors )
    dont_change.insert( from_to.second );

  set<string> to_change_set, not_changed, n42_names;
  for( const MeasPtr &m : spec.measurements() )
  {
    const string &name = m->detector_name();
    const bool is_spectroscopic = (m->gamma_counts() && (m->gamma_counts()->size() > 6));

    if( is_n42_name(name) && (is_spectroscopic || dont_change.count(name)) )
      n42_names.insert( name );
    else if( is_spectroscopic && !dont_change.count(name) )
      to_change_set.insert( name );
    else
      not_changed.insert( name );
  }//for( const MeasPtr &m : spec.measurements() )

  // Some samples for a valid spectroscopic gamma detector may not have gamma data
  for( const string &name : to_change_set )
    not_changed.erase( name );

  vector<string> to_change( begin(to_change_set), end(to_change_set) );
  std::sort( begin(to_change), end(to_change), []( const string &lhs, const string &rhs ) -> bool {
    return to_lower_ascii_copy(lhs) < to_lower_ascii_copy(rhs);
  } );

  auto is_taken = [&n42_names]( const string &prefix ) -> bool {
    return std::any_of( begin(n42_names), end(n42_names), [&prefix]( const string &name ){
      return iequals_ascii( name.substr(0,3), prefix );
    } );
  };//is_taken lambda

  // Basing the N42 naming order off of what is used to create PCF files:
  //  loop over MCAs, then panels, then columns; i.e., prefer to assign new panels, instead of new
  //  MCAs within panels.
  // Usually RPMs only have two columns, so only use names beginning with C/D if there are a lot of
  //  detectors.
  // TODO: This heuristic of when to increment column vs panel vs MCA should probably be improved on by
  //       looking at all the available example portals and making this consistent
  const int num_col = (to_change.size() > 16) ? 4 : 2;
  const int num_panel = (to_change.size() > 8) ? 8 : 4;
  const int num_mca = (to_change.size() > 32) ? 8 : 1;

  auto first_available = [&]() -> string {
    for( int mca = 0; mca < num_mca; ++mca )
    {
      for( int panel = 0; panel < num_panel; ++panel )
      {
        for( int col = 0; col < num_col; ++col )
        {
          const string candidate{ static_cast<char>('A' + col), static_cast<char>('a' + panel),
                                  static_cast<char>('1' + mca) };
          if( !is_taken(candidate) )
            return candidate;
        }//for( loop over columns )
      }//for( loop over panels )
    }//for( loop over MCAs )

    return "";
  };//first_available lambda

  for( const string &name : to_change )
  {
    string prefix = implied_n42_name( name );
    if( prefix.empty() || is_taken(prefix) )
      prefix = first_available();

    if( prefix.empty() )
    {
      msg.warn( "Warning: there was not an available N42 name for detector '" + name + "' - not renaming it." );
      continue;
    }

    auto rename = [&]( const string &from, const string &to ){
      try
      {
        spec.change_detector_name( from, to );
      }catch( std::exception &e )
      {
        msg.warn( "Warning: Unexpected error changing detector name from '" + from + "' to '" + to + "'"
                  " - results may be suspect (" + string(e.what()) + ")" );
      }
    };//rename lambda

    const string new_name = prefix + (name.empty() ? string() : (" " + name));
    rename( name, new_name );
    n42_names.insert( new_name );

    for( const char *neutron_suffix : { "N", "n" } )
    {
      if( not_changed.count( name + neutron_suffix ) )
      {
        rename( name + neutron_suffix, prefix + "N " + name );
        not_changed.erase( name + neutron_suffix );
        break;
      }
    }//for( const char *neutron_suffix : { "N", "n" } )
  }//for( const string &name : to_change )
}//void normalize_detector_names(...)


void apply_calp_file( SpecFile &spec, const string &calp_file, const string &name )
{
  try
  {
    const unique_ptr<ifstream> input = open_input( calp_file );
    if( !input->is_open() )
      throw runtime_error( "could not open file" );
    spec.set_energy_calibration_from_CALp_file( *input );
  }catch( std::exception &e )
  {
    throw ConvertError( ExitCode::CalpNotApplicable, "Error applying CALp file ('" + calp_file
                        + "') to '" + name + "': " + e.what() );
  }
}//void apply_calp_file(...)


void combine_channels( SpecFile &spec, const size_t num_to_combine, const Messenger &msg )
{
  if( num_to_combine < 2 )
    return;

  set<size_t> nchannels;
  for( const MeasPtr &m : spec.measurements() )
    nchannels.insert( m->num_gamma_channels() );

  for( const size_t nchannel : nchannels )
  {
    if( nchannel < 2 )
      continue;

    if( (nchannel % num_to_combine) != 0 )
      msg.warn( "Not rebinning spectra with " + to_string(nchannel) + " channels, as this is not divisible by"
                " the " + to_string(num_to_combine) + " channels being combined." );
    else
      spec.combine_gamma_channels( num_to_combine, nchannel );
  }//for( const size_t nchannel : nchannels )
}//void combine_channels(...)


void linearize( SpecFile &spec, const float lower_energy, const float upper_energy )
{
  // We'll share energy calibrations between measurements that have the same number of channels
  map<size_t,shared_ptr<EnergyCalibration>> energy_cals;

  const vector<MeasPtr> meass = spec.measurements();
  for( const MeasPtr &m : meass )
  {
    const size_t nchannel = m->num_gamma_channels();
    if( (nchannel < EnergyCalibration::sm_min_channels)
       || !m->energy_calibration() || !m->energy_calibration()->valid() )
      continue;

    shared_ptr<EnergyCalibration> &cal = energy_cals[nchannel];
    if( !cal )
    {
      cal = make_shared<EnergyCalibration>();
      cal->set_full_range_fraction( nchannel, { lower_energy, upper_energy - lower_energy }, {} );
    }

    spec.rebin_measurement( cal, m );
  }//for( const MeasPtr &m : meass )
}//void linearize(...)


void set_contained_neutrons( SpecFile &spec, const bool contained )
{
  const vector<MeasPtr> meass = spec.measurements();
  for( const MeasPtr &m : meass )
  {
    // Dont overwrite actual neutron counts
    if( !contained || !m->contained_neutron() )
      spec.set_contained_neutrons( contained, 0.0f, m, -1.0f );
  }
}//void set_contained_neutrons(...)


/** Changes the meta-information to make the file look like it came from the specified model. */
void set_model_info( SpecFile &spec, const InstrumentModel model )
{
  auto set_info = [&spec]( const DetectorType type, const char *manufacturer, const char *model_name,
                           const char *instrument_id ){
    if( instrument_id )
      spec.set_instrument_id( instrument_id );
    spec.set_manufacturer( manufacturer );
    spec.set_instrument_model( model_name );
    spec.set_instrument_type( "RadionuclideIdentifier" );
    spec.set_detector_type( type );
  };//set_info lambda

  bool has_neutron = false;
  for( const MeasPtr &m : spec.measurements() )
    has_neutron |= m->contained_neutron();

  switch( model )
  {
    case InstrumentModel::DetectiveEX:
      set_contained_neutrons( spec, true );
      if( spec.detector_type() != DetectorType::DetectiveEx )
        set_info( DetectorType::DetectiveEx, "ORTEC", "DetectiveEX", "240 Detective-EX" );
      break;

    case InstrumentModel::DetectiveDX:
      set_contained_neutrons( spec, false );
      if( spec.detector_type() != DetectorType::DetectiveEx )
        set_info( DetectorType::DetectiveEx, "ORTEC", "DetectiveDX", "240 Detective-DX" );
      break;

    case InstrumentModel::MicroDetective:
      if( spec.detector_type() != DetectorType::MicroDetective )
        set_info( DetectorType::DetectiveEx, "ORTEC", "MicroDetective", "7258 MicroDetective" );
      break;

    case InstrumentModel::DetectiveEX100:
      set_contained_neutrons( spec, true );
      if( spec.detector_type() != DetectorType::DetectiveEx100 )
        set_info( DetectorType::DetectiveEx100, "ORTEC", "DetectiveEX100", "7000 Detective-EX100" );
      break;

    case InstrumentModel::DetectiveDX100:
      set_contained_neutrons( spec, false );
      if( spec.detector_type() != DetectorType::DetectiveEx100 )
        set_info( DetectorType::DetectiveEx100, "ORTEC", "DetectiveDX100", "7000 Detective-DX100" );
      break;

    case InstrumentModel::GR130:
    case InstrumentModel::GR135:
      // Only affects which output format gets chosen
      break;

    case InstrumentModel::IdentiFinder1:
      set_info( DetectorType::IdentiFinder, "FLIR", "identiFINDER", nullptr );
      break;

    case InstrumentModel::IdentiFinderNG:
      set_info( DetectorType::IdentiFinderNG, "FLIR",
                (has_neutron ? "identiFINDER 2 NGH" : "identiFINDER 2 NG"), nullptr );
      break;

    case InstrumentModel::IdentiFinderLaBr3:
      set_info( DetectorType::IdentiFinderLaBr3, "FLIR",
                (has_neutron ? "identiFINDER 2 LGH" : "identiFINDER 2 LG"), nullptr );
      break;
  }//switch( model )
}//void set_model_info(...)


/** Resolves generic formats (e.g., Format::Spc) to the specific one to write. */
Format specific_format( const Options &options, const Format format )
{
  if( !options.output.template_file.empty() )
    return Format::Template;

  const optional<InstrumentModel> &model = options.transform.instrument_model;

  switch( format )
  {
    case Format::Spc:
      if( (model == InstrumentModel::IdentiFinder1) || (model == InstrumentModel::IdentiFinderNG)
         || (model == InstrumentModel::IdentiFinderLaBr3) )
        return Format::SpcAscii;
      return Format::SpcBinaryInt;

    case Format::ExploraniumDat:
      return (model == InstrumentModel::GR130) ? Format::ExploraniumGr130v0 : Format::ExploraniumGr135v2;

    default:
      break;
  }//switch( format )

  return format;
}//Format specific_format(...)


/** The file extension, without the leading dot, for the output. */
string output_extension( const Format format, const OutputOptions &options )
{
  switch( format )
  {
    case Format::FromOutputName:     break;
    case Format::Txt:                return "txt";
    case Format::Csv:                return "csv";
    case Format::Pcf:                return "pcf";
    case Format::N42_2006:           return "n42";
    case Format::N42_2012:           return "n42";
    case Format::Chn:                return "chn";
    case Format::Spc:                return "spc";
    case Format::SpcBinaryInt:       return "spc";
    case Format::SpcBinaryFloat:     return "spc";
    case Format::SpcAscii:           return "spc";
    case Format::ExploraniumDat:     return "dat";
    case Format::ExploraniumGr130v0: return "dat";
    case Format::ExploraniumGr135v2: return "dat";
    case Format::SpeIaea:            return "spe";
    case Format::Cnf:                return "cnf";
    case Format::Tka:                return "tka";
    case Format::Asc:                return "asc";
    case Format::Json:               return "json";
    case Format::Uri:                return "uri";
    case Format::CALp:               return "CALp";

    case Format::Template:
    {
      const string ext = to_lower_ascii_copy( extension(options.template_file) );
      return ext.empty() ? string("tmplt") : ext;
    }

    case Format::Html:
      switch( options.html_content )
      {
        case HtmlContent::All:  return "html";
        case HtmlContent::Json: return "json";
        case HtmlContent::Css:  return "css";
        case HtmlContent::Js:   return "js";
        case HtmlContent::D3:   return "js";
      }
      break;
  }//switch( format )

  return "";
}//string output_extension(...)


/** If only a single spectrum can be written to a file of the specified format. */
bool is_single_record_format( const Format format )
{
  switch( format )
  {
    case Format::Chn:
    case Format::Spc:
    case Format::SpcBinaryInt:
    case Format::SpcBinaryFloat:
    case Format::SpcAscii:
    case Format::SpeIaea:
    case Format::Cnf:
    case Format::Tka:
      return true;

    default:
      break;
  }//switch( format )

  return false;
}//bool is_single_record_format( const Format format )


bool write_single_record( const SpecFile &spec, ostream &output, const Format format,
                          const set<int> &samples, const set<int> &detectors )
{
  switch( format )
  {
    case Format::Chn:
      return spec.write_integer_chn( output, samples, detectors );
    case Format::Spc:
    case Format::SpcBinaryInt:
      return spec.write_binary_spc( output, SpecFile::IntegerSpcType, samples, detectors );
    case Format::SpcBinaryFloat:
      return spec.write_binary_spc( output, SpecFile::FloatSpcType, samples, detectors );
    case Format::SpcAscii:
      return spec.write_ascii_spc( output, samples, detectors );
    case Format::SpeIaea:
      return spec.write_iaea_spe( output, samples, detectors );
    case Format::Cnf:
      return spec.write_cnf( output, samples, detectors );
    case Format::Tka:
      return spec.write_tka( output, samples, detectors );
    default:
      break;
  }//switch( format )

  return false;
}//bool write_single_record(...)


#if( SpecUtils_ENABLE_D3_CHART )
#if( SpecUtils_D3_SUPPORT_FILE_STATIC )
#define D3_RESOURCE( options, name ) D3SpectrumExport::name()
#define D3_CSS( options ) D3SpectrumExport::spectrum_char_d3_css()
#else
string d3_resource_dir( const OutputOptions &options )
{
  return options.d3_resource_directory.empty() ? string(D3_SCRIPT_RUNTIME_DIR) : options.d3_resource_directory;
}

string read_d3_resource( const OutputOptions &options, const char *filename )
{
  const string path = append_path( d3_resource_dir(options), filename );
  vector<char> data;
  load_file_data( path.c_str(), data ); //throws exception on error; null terminates data
  return data.data();
}
#define D3_RESOURCE( options, name ) read_d3_resource( options, D3SpectrumExport::name##_filename() )
#define D3_CSS( options ) D3_RESOURCE( options, spectrum_chart_d3_css )
#endif


bool write_chart_json( const SpecFile &spec, ostream &output )
{
  D3SpectrumExport::D3SpectrumOptions options;
  options.line_color = "black";
  options.display_scale_factor = 1.0;

  bool success = true;
  const vector<MeasPtr> meass = spec.measurements();

  output << "[\n\t";
  for( size_t i = 0; i < meass.size(); ++i )
  {
    output << (i ? ",\n\t" : "");
    success &= D3SpectrumExport::write_spectrum_data_js( output, *meass[i], options, 0, -1 );
  }
  output << "\n]" << endl;

  return success && output.good();
}//bool write_chart_json(...)


/** Writes a web-page with a chart for each measurement. */
bool write_chart_page( const SpecFile &spec, ostream &output, [[maybe_unused]] const OutputOptions &options,
                       const string &input_name )
{
  using namespace D3SpectrumExport;

  D3SpectrumOptions spectrum_options;
  spectrum_options.line_color = "black";
  spectrum_options.display_scale_factor = 1.0;

  D3SpectrumChartOptions chart_options;
  chart_options.m_title = filename( input_name );
  chart_options.m_useLogYAxis = true;
  chart_options.m_showVerticalGridLines = false;
  chart_options.m_showHorizontalGridLines = false;
  chart_options.m_legendEnabled = true;
  chart_options.m_compactXAxis = false;
  chart_options.m_showPeakUserLabels = false;
  chart_options.m_showPeakEnergyLabels = false;
  chart_options.m_showPeakNuclideLabels = false;
  chart_options.m_showPeakNuclideEnergyLabels = false;
  chart_options.m_showEscapePeakMarker = false;
  chart_options.m_showComptonPeakMarker = false;
  chart_options.m_showComptonEdgeMarker = false;
  chart_options.m_showSumPeakMarker = false;

  const char * const endline = "\r\n";

#if( SpecUtils_D3_SUPPORT_FILE_STATIC )
  write_html_page_header( output, chart_options.m_title );
#else
  write_html_page_header( output, chart_options.m_title, d3_resource_dir(options) );
#endif

  output << "<body>" << endline;

  const vector<MeasPtr> meass = spec.measurements();
  for( size_t i = 0; i < meass.size(); ++i )
  {
    const MeasPtr &m = meass[i];
    const string div_id = "chart" + to_string(i);

    chart_options.m_dataTitle = m->title();
    if( chart_options.m_dataTitle.empty() )
    {
      if( !m->detector_name().empty() )
        chart_options.m_dataTitle = "Det " + m->detector_name() + " ";
      chart_options.m_dataTitle += "Sample " + to_string( m->sample_number() );
    }

    output << "<div id=\"" << div_id << "\" class=\"chart\" oncontextmenu=\"return false;\";></div>" << endline;
    output << "<script>" << endline;
    write_js_for_chart( output, div_id, chart_options.m_dataTitle, chart_options.m_xAxisTitle,
                        chart_options.m_yAxisTitle );
    write_and_set_data_for_chart( output, div_id, { {m.get(), spectrum_options} } );

    output <<
      "const resizeChart_" << div_id << " = function(){\n"
      "  let height = window.innerHeight;\n"
      "  let width = window.innerWidth; \n"
      "  let el = spec_chart_" << div_id << ".chart;\n"
      "  el.style.width = (width - 40) + \"px\";\n"
      "  el.style.height = Math.max(250, Math.min(0.4*width,height-175)) + \"px\";\n"
      "  el.style.marginLeft = \"20px\";\n"
      "  el.style.marginRight = \"20px\";\n"
      "  spec_chart_" << div_id << ".handleResize();\n"
      "};\n"
      "resizeChart_" << div_id << "();\n"
      "window.addEventListener('resize', resizeChart_" << div_id << ");\n";

    write_set_options_for_chart( output, div_id, chart_options );
    output << "</script>" << endline;

    write_html_display_options_for_chart( output, div_id, chart_options );
  }//for( size_t i = 0; i < meass.size(); ++i )

  output << "</body>" << endline;
  output << "</html>" << endline;

  return output.good();
}//bool write_chart_page(...)
#endif //#if( SpecUtils_ENABLE_D3_CHART )


/** Writes the energy calibration of each detector, taken from its first sample that has one. */
bool write_calp( const SpecFile &spec, ostream &output, const Messenger &msg )
{
  const vector<string> detectors = spec.detector_names();
  const vector<string> neutron_detectors = spec.neutron_detector_names();
  const size_t num_gamma_detectors = spec.gamma_detector_names().size();

  bool wrote_any = false;
  set<string> done;

  for( const int sample : spec.sample_numbers() )
  {
    for( const string &detector : detectors )
    {
      if( done.count(detector) )
        continue;

      const MeasPtr m = spec.measurement( sample, detector );
      const shared_ptr<const EnergyCalibration> cal = m ? m->energy_calibration() : nullptr;

      if( !cal || !cal->valid() || (cal->num_channels() < 3) )
      {
        // We'll assume that a detector that only has neutrons, will always only have neutrons...
        //  TODO: this may not actually be that good of an assumption; re-evaluate later.
        if( std::count( begin(neutron_detectors), end(neutron_detectors), detector ) )
          done.insert( detector );
        continue;
      }//if( energy cal is not valid )

      // Dont write the detector name if its unambiguous
      if( write_CALp_file( output, cal, ((num_gamma_detectors == 1) ? string() : detector) ) )
      {
        wrote_any = true;
        done.insert( detector );
      }else
      {
        msg.error( "Error writing CALp for detector '" + detector + "'" );
      }
    }//for( const string &detector : detectors )

    if( done.size() == detectors.size() )
      break;
  }//for( const int sample : spec.sample_numbers() )

  output << endl;

  return wrote_any && output.good();
}//bool write_calp(...)


/** Writes all measurements to the stream; returns if successful. */
bool write_all_records( const SpecFile &spec, ostream &output, const Format format,
                        const OutputOptions &options, const string &input_name, const Messenger &msg )
{
  if( is_single_record_format(format) )
  {
    const vector<int> detectors = spec.detector_numbers();
    return write_single_record( spec, output, format, spec.sample_numbers(),
                                set<int>( begin(detectors), end(detectors) ) );
  }

  switch( format )
  {
    case Format::Txt:                return spec.write_txt( output );
    case Format::Csv:                return spec.write_csv( output );
    case Format::Pcf:                return spec.write_pcf( output );
    case Format::N42_2006:           return spec.write_2006_N42( output );
    case Format::N42_2012:           return spec.write_2012_N42( output );
    case Format::ExploraniumGr130v0: return spec.write_binary_exploranium_gr130v0( output );
    case Format::ExploraniumDat:
    case Format::ExploraniumGr135v2: return spec.write_binary_exploranium_gr135v2( output );
    case Format::Asc:                return spec.write_asc( output );
    case Format::CALp:               return write_calp( spec, output, msg );

#if( SpecUtils_ENABLE_D3_CHART )
    case Format::Json:
      return write_chart_json( spec, output );

    case Format::Html:
      switch( options.html_content )
      {
        case HtmlContent::All:  return write_chart_page( spec, output, options, input_name );
        case HtmlContent::Json: return write_chart_json( spec, output );
        case HtmlContent::Css:  output << D3_CSS( options ) << endl; break;
        case HtmlContent::Js:   output << D3_RESOURCE( options, spectrum_chart_d3_js ) << endl;  break;
        case HtmlContent::D3:   output << D3_RESOURCE( options, d3_js ) << endl;                 break;
      }//switch( options.html_content )
      return output.good();
#endif //#if( SpecUtils_ENABLE_D3_CHART )

#if( SpecUtils_INJA_TEMPLATES )
    case Format::Template:
      return spec.write_template( output, options.template_file, options.strip_template_blocks );
#endif

#if( SpecUtils_ENABLE_URI_SPECTRA )
    case Format::Uri:
      // TODO: account for neutron records being separate from gammas
      if( (options.num_uris > 1) && (spec.num_measurements() > 1) )
        throw runtime_error( "there are " + to_string( spec.num_measurements() ) + " measurements, but you"
                             " specified to write to " + to_string( options.num_uris ) + " URIs.  Multiple"
                             " measurements may only be written to a single URI." );
      return spec.write_uri( output, options.num_uris, options.uri_encode_options ) && output.good();
#endif

    default:
      break;
  }//switch( format )

  return false;
}//bool write_all_records(...)


enum class WriteOutcome{ Written, AlreadyExisted, Failed };


/** Accumulates the outcome of converting files. */
struct Progress
{
  bool output_existed = false;
  bool parse_failed = false;
  bool write_failed = false;
  vector<string> files_written;
  set<string> names_written;
};//struct Progress


/** Calls the function to create the contents of a file, saves them, and records how it went.

 @param input_path The file on disk the output is from, if there is one; it will not be written over.
 */
WriteOutcome write_to_path( const string &path, const string &input_path, const OutputOptions &options,
                            Progress &progress, const Messenger &msg,
                            const function<bool(ostream &)> &write )
{
  const bool to_disk = !options.open_output;

  if( to_disk && is_same_file( path, input_path ) )
  {
    msg.error( "Output file '" + path + "' is the same file as the input, not saving file" );
    progress.output_existed = true;
    return WriteOutcome::AlreadyExisted;
  }//if( to_disk && is_same_file( path, input_path ) )

  if( to_disk && !options.overwrite && is_file(path) )
  {
    msg.error( "Output file '" + path + "' existed, and --force not specified, not saving file" );
    progress.output_existed = true;
    return WriteOutcome::AlreadyExisted;
  }//if( file already exists )

  // Create the contents before opening the file, so if this fails we wont leave behind a file that isnt
  //  valid, or lose the contents of the file being overwritten.
  stringstream contents( ios_base::in | ios_base::out | ios_base::binary );
  try
  {
    if( !write( contents ) || !contents.good() )
      throw runtime_error( "could not represent the data in this format" );
  }catch( std::exception &e )
  {
    msg.error( "Failed to create '" + path + "': " + e.what() );
    progress.write_failed = true;
    return WriteOutcome::Failed;
  }

  shared_ptr<ostream> output = to_disk ? open_output_file( path ) : options.open_output( path );
  if( !output || !output->good() )
  {
    msg.error( "Failed to open output file " + path );
    progress.write_failed = true;
    return WriteOutcome::Failed;
  }

  if( contents.tellp() > 0 ) //inserting an empty buffer is an error
    (*output) << contents.rdbuf();
  output->flush(); //So we will see errors from writing the last of the data to disk

  const bool wrote = output->good();
  output.reset(); //closes the file, if we are writing to disk

  if( !wrote )
  {
    msg.error( "Failed writing to '" + path + "'" + string(to_disk ? " - removing it" : "") );
    if( to_disk )
      remove_file( path );
    progress.write_failed = true;
    return WriteOutcome::Failed;
  }

  if( !progress.names_written.insert( path ).second )
    msg.warn( "Warning: '" + path + "' was already written from another input, and has been replaced" );

  msg.info( "Saved '" + path + "'" );
  progress.files_written.push_back( path );
  return WriteOutcome::Written;
}//WriteOutcome write_to_path(...)


/** Writes to one, or more, files.

 @param spec The information to write; may be modified by summing options.
 */
void write_output( SpecFile &spec, const Format format, const OutputOptions &options, const string &path,
                   const Source &source, Progress &progress, const Messenger &msg )
{
  const string &input_name = source.display_name();

  if( options.sum_detectors_per_sample )
    sum_detectors_per_sample( spec, msg );

  if( options.sum_samples_per_detector )
    sum_samples_per_detector( spec, msg );

  if( spec.measurements().empty() )
    throw ConvertError( ExitCode::WriteFailed, "After summing, '" + input_name + "' had no spectra left to write." );

  if( !is_single_record_format(format) || options.sum_if_single_record_format || (spec.num_measurements() < 2) )
  {
    write_to_path( path, source.path, options, progress, msg, [&]( ostream &output ) -> bool {
      return write_all_records( spec, output, format, options, input_name, msg );
    } );
    return;
  }//if( only writing one file )

  // Write each measurement to its own file
  const string::size_type dot_pos = path.find_last_of( '.' );
  const string base = path.substr( 0, dot_pos );
  const string ending = (dot_pos == string::npos) ? string() : path.substr( dot_pos );

  int file_number = 0;
  for( const int sample : spec.sample_numbers() )
  {
    for( const int detector : spec.detector_numbers() )
    {
      if( !spec.measurement( sample, detector ) )
        continue;

      char number_str[32];
      snprintf( number_str, sizeof(number_str), "_%04d", file_number );

      const WriteOutcome outcome = write_to_path( base + number_str + ending, source.path, options, progress, msg,
        [&]( ostream &output ) -> bool {
          return write_single_record( spec, output, format, {sample}, {detector} );
        } );

      // If a record cant be written, the others should still get the same number they normally would.  But if
      //  there are files from a previous run, stop so we wont end up with a mix of old and new files.
      if( outcome == WriteOutcome::AlreadyExisted )
        return;
      file_number += 1;
    }//for( const int detector : spec.detector_numbers() )
  }//for( const int sample : spec.sample_numbers() )
}//void write_output(...)


/** Options after checking validity, and filling in anything that was left to be inferred. */
struct Plan
{
  vector<Source> input_files;
  Format format = Format::FromOutputName;
  string output_extension;

  /** Directory to write to; may be empty for current directory. */
  string output_directory;

  /** Name of the output file, or empty if it should be determined from the input name. */
  string output_name;

  /** The file to write when combining files; otherwise empty, and output_path(...) should be used. */
  string combined_path;
};//struct Plan


void check_transform_options( const TransformOptions &options )
{
  if( options.remove_derived && options.remove_non_derived )
    throw ConvertError( ExitCode::ConflictingDerivedFilters,
                        "You can not specify both 'derived-only' and 'no-derived' to be true." );

  if( !options.calp_file.empty() && !is_file(options.calp_file) )
    throw ConvertError( ExitCode::CalpNotAFile, "Specified CALp file is not a file." );

  if( options.linearize_energy_range )
  {
    if( !(options.linearize_energy_range->second > options.linearize_energy_range->first) )
      throw ConvertError( ExitCode::LinearizeEnergiesReversed,
              "The lower linearization energy must be less than the upper linearization energy." );

    if( !(options.linearize_energy_range->second > 0.0f) )
      throw ConvertError( ExitCode::LinearizeEnergyNotPositive,
              "The upper linearization energy must be greater than 0 keV." );
  }//if( options.linearize_energy_range )
}//void check_transform_options(...)


/** Checks options that depend on the format being written. */
void check_format_options( const Options &options, const Plan &plan )
{
  const OutputOptions &output = options.output;

  if( plan.format == Format::CALp )
  {
    if( !options.transform.calp_file.empty() )
      throw ConvertError( ExitCode::CalpInputAndOutput, "You can not specify to output a CALp file"
                " (--format option), and specify an input CALp file (--CALp-file option)." );

    // We could relax this and let users make multiple CALp files at once, but I think the chance of
    //  confusion is too great, so we'll keep this option restricted.
    if( plan.input_files.size() != 1 )
      throw ConvertError( ExitCode::CalpMultipleInputs,
                "When creating a CALp file, you can only specify a single input file." );

    if( output.combine != Combine::No )
      throw ConvertError( ExitCode::CalpWithCombine,
                "The '--combine-input-files' option can not be used when creating CALp file." );
  }//if( plan.format == Format::CALp )

  if( plan.format != Format::Uri )
  {
    if( output.uri_encode_options )
      throw ConvertError( ExitCode::UriOptionsWithoutUriFormat,
                "You can not specify any 'uri-option' options unless output format is URI." );

    if( output.num_uris != 1 )
      throw ConvertError( ExitCode::NumUriWithoutUriFormat,
                "You can not specify the 'num-uri' option unless output format is URI." );
  }else
  {
#if( SpecUtils_ENABLE_URI_SPECTRA )
    if( (output.uri_encode_options & EncodeOptions::UseUrlSafeBase64)
       && (output.uri_encode_options & EncodeOptions::NoBaseXEncoding) )
      throw ConvertError( ExitCode::ConflictingUriOptions, "You can not specify 'uri-option' options"
                " 'UseUrlSafeBase64' and 'NoBaseXEncoding' together." );
#endif

    if( (output.num_uris < 1) || (output.num_uris > 9) )
      throw ConvertError( ExitCode::InvalidUriOption, "The number of URIs must be 1 through 9." );
  }//if( plan.format != Format::Uri ) / else

  if( output.sum_detectors_per_sample && output.sum_samples_per_detector )
    throw ConvertError( ExitCode::ConflictingSums,
                "You can not specify both 'sum-det-per-sample' and 'sum-samples-per-det'." );
}//void check_format_options(...)


/** Checks options, and determines what needs to be done; throws ConvertError if there is a problem. */
Plan make_plan( const Options &options )
{
  const InputOptions &input = options.input;
  const OutputOptions &output = options.output;
  const bool combining = (output.combine != Combine::No);
  const bool to_disk = !output.open_output;

  Plan plan;
  string out_path = output.path;

  if( input.directory.empty() )
  {
    plan.input_files = input.files;
  }else
  {
    if( !input.files.empty() )
      throw ConvertError( ExitCode::InputDirectoryAndFiles,
                          "You can not specify an input directory and separate input files." );

    if( out_path.empty() && (to_disk || combining) )
      throw ConvertError( ExitCode::InputDirectoryWithoutOutput,
                          "If you specify an input directory (e.g., '--inputdir'), you must specify an output "
                          + string(combining ? "file" : "directory") + " (e.g., '--output', or '-o')" );

    if( !is_directory(input.directory) )
      throw ConvertError( ExitCode::InputDirectoryInvalid,
                          "Input directory '" + input.directory + "' is not a valid directory" );

    if( to_disk && !combining && !is_directory(out_path) )
      throw ConvertError( ExitCode::OutputDirectoryInvalid,
                          "Output directory '" + out_path + "' is not a valid directory" );

    const vector<string> paths = input.recursive ? recursive_ls( input.directory )
                                                 : ls_files_in_directory( input.directory );
    plan.input_files.assign( begin(paths), end(paths) );
  }//if( input.directory.empty() ) / else

  if( plan.input_files.empty() || plan.input_files[0].display_name().empty() )
    throw ConvertError( ExitCode::NoInput, "No input files specified." );

  const bool single_output = (combining || (plan.input_files.size() == 1));

  if( combining && out_path.empty() )
    throw ConvertError( ExitCode::CombineWithoutOutput,
                        "When combining input files, you must specify the output filename." );

  if( to_disk && combining && is_directory(out_path) )
    throw ConvertError( ExitCode::CombineToDirectory, "Output '" + out_path + "' is a directory, but"
                        " when combining spectrum files you must specify an output file name." );

  const bool format_specified = ((output.format != Format::FromOutputName) || !output.template_file.empty());

  if( out_path.empty() && to_disk )
  {
    // If the input isnt just a path, then it isnt clear where the user would want the output
    const Source &source = plan.input_files[0];
    if( !single_output || !format_specified || source.open || !source.name.empty() )
      throw ConvertError( ExitCode::NoOutput, "No output file/directory specified" );

    out_path = source.path;
    const string::size_type pos = out_path.find_last_of( '.' );
    if( pos && (pos != string::npos) )
      out_path = out_path.substr( 0, pos );
  }//if( out_path.empty() && to_disk )

  if( to_disk && !single_output && !is_directory(out_path) )
    throw ConvertError( ExitCode::NoOutput, "You must specify an existing output directory when there"
                        " are multiple input files; '" + out_path + "' is not a directory." );

  if( to_disk && !output.overwrite && is_file(out_path) )
    throw ConvertError( ExitCode::OutputExists, "Output file ('" + out_path + "') already exists; you"
                        " can force overwriting it by using the --force option." );

  plan.format = output.format;
  if( !format_specified )
  {
    if( !single_output )
      throw ConvertError( ExitCode::UnknownFormat, "When multiple input files are specified, you must"
                          " also specify the output format using the --format option" );

    const string::size_type dot_pos = out_path.find_last_of( '.' );
    const string ext = (dot_pos == string::npos) ? string() : out_path.substr( dot_pos + 1 );
    const optional<Format> guess = format_from_name( ext );
    if( !guess )
    {
      string msg = ext.empty() ? string("Output format desired couldnt be guessed, use the --format flag to specify.")
                               : ("Output format type specified ('" + ext + "'), is invalid.");
      msg += "  Valid values are:\n\t";
      for( const string &name : format_names() )
        msg += name + ", ";
      throw ConvertError( ExitCode::UnknownFormat, msg );
    }//if( !guess )

    plan.format = *guess;
  }//if( !format_specified )

  plan.format = specific_format( options, plan.format );
  if( !format_supported(plan.format) )
    throw ConvertError( ExitCode::UnknownFormat, "The requested output format is not supported by this build." );

  plan.output_extension = output_extension( plan.format, output );

  check_transform_options( options.transform );

  if( (plan.format == Format::Template) && !is_file(output.template_file) )
    throw ConvertError( ExitCode::WriteFailed, "Template file '" + output.template_file
                                               + "' doesnt exist, or cant be accessed." );

  for( const Source &source : plan.input_files )
  {
    if( leaf_name( source.display_name() ).empty() || (!source.open && !is_file(source.path)) )
      throw ConvertError( ExitCode::InputMissing, "Input file '" + source.display_name()
                                                  + "' doesnt exist, or cant be accessed." );
  }//for( const Source &source : plan.input_files )

  check_format_options( options, plan );

  if( combining )
  {
    if( input.recursive )
      throw ConvertError( ExitCode::CombineRecursive, "The 'recursive' option can not be combined with"
                          " the 'combine-input-files' option." );

    if( plan.input_files.size() < 2 )
      throw ConvertError( ExitCode::CombineTooFewInputs, "You must specify more than one input file with"
                          " the 'combine-input-files' option." );
  }//if( combining )

  const bool out_path_is_dir = to_disk ? is_directory( out_path )
                    : (out_path.empty() || !single_output || (!combining && !input.directory.empty()));
  if( out_path_is_dir )
  {
    plan.output_directory = out_path;
  }else
  {
    plan.output_name = filename( out_path );
    plan.output_directory = parent_path( out_path );
  }

  if( combining )
  {
    plan.combined_path = out_path;
    if( !iequals_ascii( file_extension(out_path), "." + plan.output_extension ) )
      plan.combined_path += "." + plan.output_extension;

    // If the output is one of the files in a directory, then it is almost certainly from a previous run, and
    //  will just not be used as input.  But if the user explicitly listed it, we cant tell if they want its
    //  contents (ex. they are adding to it), or not (ex. "*.n42" was used on the command line), so dont do
    //  something that would either lose or duplicate data.
    for( const Source &source : plan.input_files )
    {
      if( to_disk && input.directory.empty() && is_same_file( plan.combined_path, source.path ) )
        throw ConvertError( ExitCode::OutputExists, "Output file '" + plan.combined_path + "' is also one of the"
                            " input files; not combining files, since this would write over it.  Please either"
                            " remove it from the input, or use a different output name." );
    }//for( const Source &source : plan.input_files )
  }//if( combining )

  return plan;
}//Plan make_plan( const Options &options )


/** Gives the sub-directory of output_dir, that corresponds to where input_file is within input_dir.
 @param create If the directory should be created, if it doesnt exist.
 */
string output_subdirectory( const string &output_dir, const string &input_dir, const string &input_file,
                            const bool create )
{
#ifdef _WIN32
  const char * const separators = "/\\";
#else
  const char * const separators = "/";
#endif

  vector<string> leafs;
  split( leafs, fs_relative( input_dir, parent_path(input_file) ), separators );

  string path = output_dir;
  for( const string &leaf : leafs )
  {
    if( leaf.empty() || (leaf == ".") )
      continue;

    path = append_path( path, leaf );
    if( create && !is_directory(path) )
      create_directory( path );
  }//for( const string &leaf : leafs )

  return path;
}//string output_subdirectory(...)


/** The path to write to, when not combining files. */
string output_path( const Options &options, const Plan &plan, const Source &source )
{
  string name = plan.output_name;

  if( name.empty() )
  {
    name = leaf_name( source.display_name() );
    const string ext = to_lower_ascii_copy( extension(name) );
    if( std::count( begin(ns_spectrum_extensions), end(ns_spectrum_extensions), ext ) )
      name = name.substr( 0, name.size() - ext.size() - 1 );
  }//if( name.empty() )

  if( !iequals_ascii( extension(name), plan.output_extension ) )
    name += "." + plan.output_extension;

  string directory = plan.output_directory;
  if( !options.input.directory.empty() && options.input.recursive )
    directory = output_subdirectory( directory, options.input.directory, source.path, false );

  return append_path( directory, name );
}//string output_path(...)


void add_name_to_titles( SpecFile &spec, const string &name )
{
  const vector<MeasPtr> meass = spec.measurements();
  for( const MeasPtr &m : meass )
    spec.set_title( (m->title().empty() ? name : (name + " - " + m->title())), m );
}//void add_name_to_titles( SpecFile &spec, const string &name )


/** For each file, gives the original, and new, sample numbers, so that no two files have the same ones, and
 the samples of each file come after those of the previous file.

 The sample numbers of the first file, and of files that already have larger numbers than the previous file,
 are not changed.
 */
vector<vector<pair<int,int>>> sample_numbers_by_file( const vector<SpecFile *> &files )
{
  vector<vector<pair<int,int>>> answer( files.size() );

  int last = 0;
  for( size_t i = 0; i < files.size(); ++i )
  {
    const set<int> samples = files[i]->sample_numbers();
    if( samples.empty() )
      continue;

    if( (i == 0) || (*begin(samples) > last) )
    {
      last = *samples.rbegin();
      continue;
    }

    for( const int sample : samples )
      answer[i].emplace_back( sample, ++last );
  }//for( size_t i = 0; i < files.size(); ++i )

  return answer;
}//sample_numbers_by_file(...)


/** Similar to #sample_numbers_by_file, but numbers samples, starting from one, by their start times.

 The samples of each file must already be in the order of their start times.
 */
vector<vector<pair<int,int>>> sample_numbers_by_time( const vector<SpecFile *> &files )
{
  // Like SpecFile does when ordering by time, put derived data last, and samples without a time first.
  //  If times are the same, then the files will be in the order given.
  typedef tuple<bool,bool,time_point_t,size_t> Key; //{is derived, has time, start time, index of file}

  auto sample_key = [&files]( const size_t file, const int sample ) -> Key {
    bool derived = true, has_time = false;
    time_point_t start{};
    for( const MeasPtr &m : files[file]->sample_measurements( sample ) )
    {
      derived = (derived && m->derived_data_properties());
      if( !is_special( m->start_time() ) && (!has_time || (m->start_time() < start)) )
      {
        has_time = true;
        start = m->start_time();
      }
    }//for( loop over measurements of this sample )
    return Key( derived, has_time, start, file );
  };//sample_key lambda

  // Repeatedly take the earliest of the next sample of each file; this way the samples of a file will always
  //  stay in the same order relative to each other.
  vector<set<int>> samples;
  for( const SpecFile *file : files )
    samples.push_back( file->sample_numbers() );

  set<Key> next_samples;
  vector<set<int>::const_iterator> positions;
  for( size_t i = 0; i < files.size(); ++i )
  {
    positions.push_back( begin(samples[i]) );
    if( !samples[i].empty() )
      next_samples.insert( sample_key( i, *positions[i] ) );
  }

  int new_sample = 0;
  vector<vector<pair<int,int>>> answer( files.size() );
  while( !next_samples.empty() )
  {
    const size_t i = get<3>( *begin(next_samples) );
    next_samples.erase( begin(next_samples) );

    answer[i].emplace_back( *positions[i], ++new_sample );
    if( (++positions[i]) != end(samples[i]) )
      next_samples.insert( sample_key( i, *positions[i] ) );
  }//while( !next_samples.empty() )

  return answer;
}//sample_numbers_by_time(...)


void write_combined( const vector<shared_ptr<SpecFile>> &files, const Options &options, const Plan &plan,
                     Progress &progress, const Messenger &msg )
{
  if( files.empty() )
    throw ConvertError( ExitCode::CombineNothingRead, "No files are available to combine." );

  if( files.size() < 2 )
    throw ConvertError( ExitCode::CombineOnlyOneRead, "Only one file was read in - not creating output"
                        " since there is nothing to combine." );

  try
  {
    const vector<shared_ptr<const SpecFile>> others( begin(files) + 1, end(files) );
    combine_files( *files.front(), others, options.output.combine );
  }catch( std::exception &e )
  {
    throw ConvertError( ExitCode::CombineCleanupFailed,
                        string("Error organizing combined file contents: ") + e.what() );
  }

  SpecFile &combined = *files.front();

  if( options.transform.sum_all )
  {
    try
    {
      sum_to_single_record( combined );
    }catch( std::exception &e )
    {
      throw ConvertError( ExitCode::CombineSumFailed,
                          string("Error summing all spectra from summed files: ") + e.what() );
    }
  }//if( options.transform.sum_all )

  Source source;
  source.name = "combination";
  write_output( combined, plan.format, options.output, plan.combined_path, source, progress, msg );
}//void write_combined(...)


/** Reads in a file; throws ConvertError if it cant be. */
shared_ptr<SpecFile> read_input( const Source &source, const Options &options )
{
  shared_ptr<SpecFile> spec;

  if( source.open )
  {
    try
    {
      spec = source.open();
    }catch( std::exception &e )
    {
      throw ConvertError( ExitCode::ParseFailed, "Failed to open '" + source.display_name() + "': " + e.what() );
    }catch( ... )
    {
      throw ConvertError( ExitCode::ParseFailed, "Failed to open '" + source.display_name() + "'" );
    }
  }else
  {
    spec = options.create_spec_file ? options.create_spec_file() : make_shared<SpecFile>();
    if( !spec )
      throw runtime_error( "create_spec_file did not return an object" );

    if( !spec->load_file( source.path, ParserType::Auto, source.display_name() ) )
      spec.reset();
    else if( !source.name.empty() )
      spec->set_filename( source.name );
  }//if( source.open ) / else

  if( !spec )
    throw ConvertError( ExitCode::ParseFailed, "Failed to parse '" + source.display_name() + "'" );

  return spec;
}//shared_ptr<SpecFile> read_input(...)
}//namespace


namespace SpecUtils
{
namespace Convert
{

bool format_supported( const Format format )
{
  switch( format )
  {
    case Format::Html:
    case Format::Json:
      return SpecUtils_ENABLE_D3_CHART;

    case Format::Template:
      return SpecUtils_INJA_TEMPLATES;

    case Format::Uri:
      return SpecUtils_ENABLE_URI_SPECTRA;

    default:
      break;
  }//switch( format )

  return true;
}//bool format_supported( const Format format )


std::optional<Format> format_from_name( const std::string &name )
{
  const string trimmed = trim_copy( name );
  for( const FormatName &val : ns_format_names )
  {
    if( iequals_ascii( trimmed, val.name ) && format_supported(val.format) )
      return val.format;
  }
  return std::nullopt;
}//format_from_name(...)


Format format_from_save_type( const SaveSpectrumAsType type )
{
  switch( type )
  {
    case SaveSpectrumAsType::Txt:                return Format::Txt;
    case SaveSpectrumAsType::Csv:                return Format::Csv;
    case SaveSpectrumAsType::Pcf:                return Format::Pcf;
    case SaveSpectrumAsType::N42_2006:           return Format::N42_2006;
    case SaveSpectrumAsType::N42_2012:           return Format::N42_2012;
    case SaveSpectrumAsType::Chn:                return Format::Chn;
    case SaveSpectrumAsType::SpcBinaryInt:       return Format::SpcBinaryInt;
    case SaveSpectrumAsType::SpcBinaryFloat:     return Format::SpcBinaryFloat;
    case SaveSpectrumAsType::SpcAscii:           return Format::SpcAscii;
    case SaveSpectrumAsType::ExploraniumGr130v0: return Format::ExploraniumGr130v0;
    case SaveSpectrumAsType::ExploraniumGr135v2: return Format::ExploraniumGr135v2;
    case SaveSpectrumAsType::SpeIaea:            return Format::SpeIaea;
    case SaveSpectrumAsType::Cnf:                return Format::Cnf;
    case SaveSpectrumAsType::Tka:                return Format::Tka;
    case SaveSpectrumAsType::Asc:                return Format::Asc;
#if( SpecUtils_ENABLE_D3_CHART )
    case SaveSpectrumAsType::HtmlD3:             return Format::Html;
#endif
#if( SpecUtils_INJA_TEMPLATES )
    case SaveSpectrumAsType::Template:           return Format::Template;
#endif
#if( SpecUtils_ENABLE_URI_SPECTRA )
    case SaveSpectrumAsType::Uri:                return Format::Uri;
#endif
    case SaveSpectrumAsType::NumTypes:           break;
  }//switch( type )

  return Format::FromOutputName;
}//Format format_from_save_type( const SaveSpectrumAsType type )


std::vector<std::string> format_names()
{
  vector<string> names;
  for( const FormatName &val : ns_format_names )
  {
    if( format_supported(val.format) )
      names.push_back( val.name );
  }
  return names;
}//format_names()


std::optional<InstrumentModel> instrument_model_from_name( const std::string &name )
{
  for( const ModelName &val : ns_model_names )
  {
    if( iequals_ascii( name, val.name ) )
      return val.model;
  }
  return std::nullopt;
}//instrument_model_from_name(...)


std::vector<std::string> instrument_model_names()
{
  vector<string> names;
  for( const ModelName &val : ns_model_names )
    names.push_back( val.name );
  return names;
}//instrument_model_names()


void apply_transforms( SpecFile &spec, const TransformOptions &options, const std::string &name,
                       const MessageHandler &handler )
{
  const Messenger msg( handler );

  check_transform_options( options );

  if( !options.keep_all_energy_cal_variants )
    keep_preferred_energy_cal( spec, msg );

  filter_detectors( spec, options, name, msg );

  const bool single_sample = (spec.sample_numbers().size() == 1);
  for( const SourceType type : { SourceType::Background, SourceType::Foreground,
                                 SourceType::IntrinsicActivity, SourceType::Calibration, SourceType::Unknown } )
  {
    if( !options.remove_source_types.count(type) )
      continue;

    remove_measurements_if( spec, [=]( const Measurement &m ) -> bool {
      if( single_sample && (m.source_type() == SourceType::Unknown) )
        return (type == SourceType::Foreground);
      return (m.source_type() == type);
    } );
  }//for( loop over source types )

  if( options.remove_non_derived )
    remove_measurements_if( spec, []( const Measurement &m ){ return !m.derived_data_properties(); } );

  if( options.remove_derived )
    remove_measurements_if( spec, []( const Measurement &m ){ return !!m.derived_data_properties(); } );

  if( spec.measurements().empty() )
    throw ConvertError( ExitCode::WriteFailed,
                        "After filtering, '" + name + "' had no spectra left to write - skipping." );

  vector<pair<string,string>> not_renamed = rename_detectors( spec, options.rename_detectors, msg );

  if( options.normalize_detector_names )
    normalize_detector_names( spec, options, msg );

  if( !options.calp_file.empty() )
    apply_calp_file( spec, options.calp_file, name );

  if( options.sum_all )
  {
    sum_to_single_record( spec );

    if( spec.measurements().empty() )
      throw ConvertError( ExitCode::WriteFailed, "Could not sum the spectra of '" + name + "' - skipping." );

    // The summed record may have a new detector name (ex. "Summed")
    not_renamed = rename_detectors( spec, not_renamed, msg );
    if( options.normalize_detector_names )
      normalize_detector_names( spec, options, msg );
  }//if( options.sum_all )

  for( const auto &from_to : not_renamed )
    msg.warn( "Warning: no detector named '" + from_to.first + "' to rename to '" + from_to.second + "'" );

  combine_channels( spec, options.num_channels_to_combine, msg );

  if( options.linearize_energy_range )
    linearize( spec, options.linearize_energy_range->first, options.linearize_energy_range->second );

  if( options.instrument_model )
    set_model_info( spec, *options.instrument_model );

  if( options.serial_number )
    spec.set_instrument_id( *options.serial_number );
}//void apply_transforms(...)


void combine_files( SpecFile &spec, const std::vector<std::shared_ptr<const SpecFile>> &others,
                    const Combine order )
{
  if( order == Combine::No )
    throw ConvertError( ExitCode::CombineInvalidSort, "The order to combine files in must be specified." );

  auto add_missing = []( const vector<string> &from, vector<string> &to ) -> bool {
    const size_t orig_size = to.size();
    for( const string &val : from )
    {
      if( std::find( begin(to), end(to), val ) == end(to) )
        to.push_back( val );
    }
    return (to.size() != orig_size);
  };//add_missing lambda

  // Work with copies of the other files, so we can change their sample numbers
  vector<shared_ptr<SpecFile>> copies;
  vector<SpecFile *> files{ &spec };
  for( const shared_ptr<const SpecFile> &other : others )
  {
    if( !other )
      throw ConvertError( ExitCode::CombineNothingRead, "One of the files to combine is not valid." );
    copies.push_back( make_shared<SpecFile>( *other ) );
    files.push_back( copies.back().get() );
  }//for( const shared_ptr<const SpecFile> &other : others )

  // The files are probably unrelated to each other, so we dont want records of different files to have the same
  //  sample number (ex., if they have different detector names), as they could then get summed together.
  vector<vector<pair<int,int>>> sample_numbers;
  if( order == Combine::TimeOrder )
  {
    for( SpecFile *file : files )
      cleanup( *file, SpecFile::CleanupAfterLoadFlags::ReorderSamplesByTime );
    sample_numbers = sample_numbers_by_time( files );
  }else
  {
    sample_numbers = sample_numbers_by_file( files );
  }

  for( size_t i = 0; i < files.size(); ++i )
    files[i]->change_sample_numbers( sample_numbers[i] );

  // We will just leave the model number and all that from the first file.
  //  TODO: improve this, or add warnings to the user?
  for( const shared_ptr<SpecFile> &file : copies )
  {
    for( const MeasPtr &m : file->measurements() )
      spec.add_measurement( make_shared<Measurement>( *m ), false );

    vector<string> remarks = spec.remarks();
    if( add_missing( file->remarks(), remarks ) )
      spec.set_remarks( remarks );

    vector<string> warnings = spec.parse_warnings();
    if( add_missing( file->parse_warnings(), warnings ) )
      spec.set_parse_warnings( warnings );
  }//for( const shared_ptr<SpecFile> &file : copies )

  cleanup( spec, SpecFile::CleanupAfterLoadFlags::DontChangeOrReorderSamples );
}//void combine_files(...)


Result convert( const Options &options, const MessageHandler &handler )
{
  const Messenger msg( handler );
  const bool to_disk = !options.output.open_output;
  const bool combining = (options.output.combine != Combine::No);

  Result result;
  Progress progress;

  try
  {
    const Plan plan = make_plan( options );
    vector<shared_ptr<SpecFile>> to_combine;

    for( const Source &source : plan.input_files )
    {
      const string &name = source.display_name();

      try
      {
        const string save_path = combining ? plan.combined_path : output_path( options, plan, source );
        if( to_disk && is_same_file( save_path, source.path ) )
        {
          // make_plan(...) makes sure that when combining, this is only the case for files in a directory
          if( combining )
          {
            msg.warn( "Warning: not including '" + name + "' in the combined file, as it is the output"
                      " file, probably from a previous run" );
          }else
          {
            msg.error( "Output file '" + save_path + "' is the same file as the input, not saving file" );
            progress.output_existed = true;
          }
          continue;
        }//if( to_disk && is_same_file( save_path, source.path ) )

        const shared_ptr<SpecFile> spec = read_input( source, options );
        apply_transforms( *spec, options.transform, name, handler );

        if( combining )
        {
          if( options.output.sum_if_single_record_format && (spec->num_measurements() > 1) )
            sum_to_single_record( *spec );
          if( options.output.combine_adds_name_to_title )
            add_name_to_titles( *spec, filename(name) );
          to_combine.push_back( spec );
          continue;
        }//if( combining )

        if( to_disk && !options.input.directory.empty() && options.input.recursive )
          output_subdirectory( plan.output_directory, options.input.directory, source.path, true );

        write_output( *spec, plan.format, options.output, save_path, source, progress, msg );
      }catch( ConvertError &e )
      {
        if( e.code() == ExitCode::CalpNotApplicable )
          throw;

        msg.error( e.what() );
        ((e.code() == ExitCode::ParseFailed) ? progress.parse_failed : progress.write_failed) = true;
      }catch( std::exception &e )
      {
        msg.error( "Error with input file '" + name + "': " + e.what() );
        progress.write_failed = true;
      }catch( ... )
      {
        msg.error( "Unknown error with input file '" + name + "'" );
        progress.write_failed = true;
      }//try / catch
    }//for( const Source &source : plan.input_files )

    if( combining )
      write_combined( to_combine, options, plan, progress, msg );

    if( progress.output_existed )
      result.code = ExitCode::OutputExists;
    else if( progress.parse_failed )
      result.code = ExitCode::ParseFailed;
    else if( progress.write_failed )
      result.code = ExitCode::WriteFailed;
  }catch( ConvertError &e )
  {
    msg.error( e.what() );
    result.code = e.code();
  }catch( std::exception &e )
  {
    msg.error( string("Unexpected error: ") + e.what() );
    result.code = ExitCode::WriteFailed;
  }catch( ... )
  {
    msg.error( "Unknown error" );
    result.code = ExitCode::WriteFailed;
  }//try / catch

  result.files_written = progress.files_written;

  return result;
}//Result convert(...)

}//namespace Convert
}//namespace SpecUtils
