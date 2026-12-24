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
#include <limits>
#include <locale>
#include <string>
#include <vector>
#include <fstream>
#include <ostream>
#include <sstream>
#include <optional>
#include <algorithm>
#include <functional>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#include <sys/ioctl.h>
#endif

#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/SpecFileConvert.h"
#include "SpecUtils/SpecFileConvertCli.h"

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include "SpecUtils/UriSpectrum.h"
#endif

using namespace std;

namespace
{
using namespace SpecUtils;
using namespace SpecUtils::Convert;

/** What has been read from the command line and INI file so far. */
struct State
{
  CommandLine cl;

  bool show_help = false, show_about = false, show_version = false;
  string ini_file;

  string format, html_content, model;
  optional<bool> no_background, no_foreground, no_intrinsic, no_calibration, no_unknown;
  bool background_only = false, foreground_only = false, intrinsic_only = false, calibration_only = false;
  optional<bool> combine;
  string combine_sort;
  optional<float> linearize_lower, linearize_upper;
};//struct State


enum class ArgType
{
  /** Never takes a value. */
  None,
  /** Value of true/false, that is optional. */
  Flag,
  /** Requires a value, and can only be given once. */
  Value,
  /** Requires a value, and can be given multiple times. */
  List
};//enum class ArgType


struct Option
{
  const char *section;    //Heading to put the option under in the help; empty for not listed
  const char *name;
  char short_name;        //'\0' if there isnt one
  ArgType type;
  function<void( State &, const string & )> set;
  string help;
};//struct Option


[[noreturn]] void throw_bad_argument( const string &msg )
{
  throw ConvertError( ExitCode::BadArguments, msg );
}


optional<bool> to_bool( const string &value )
{
  for( const char *str : { "true", "yes", "on", "1" } )
  {
    if( iequals_ascii( value, str ) )
      return true;
  }

  for( const char *str : { "false", "no", "off", "0" } )
  {
    if( iequals_ascii( value, str ) )
      return false;
  }

  return nullopt;
}//optional<bool> to_bool( const string &value )


template<class T>
T to_number( const string &value )
{
  T result;
  istringstream strm( value );
  strm.imbue( locale::classic() );

  // istream will accept, and wrap-around, negative numbers for unsigned types
  const bool bad_sign = (!numeric_limits<T>::is_signed && (value.find('-') != string::npos));

  if( bad_sign || !(strm >> result) || !(strm >> ws).eof() )
    throw runtime_error( "not a valid number" );

  return result;
}//T to_number( const string &value )


/** Make functions to set the variable the passed in function returns a reference to. */
template<class Fcn>
function<void(State &, const string &)> set_flag( const Fcn &variable )
{
  return [variable]( State &state, const string &value ){
    const optional<bool> val = to_bool( value );
    if( !val )
      throw runtime_error( "must be true or false" );
    variable( state ) = *val;
  };
}//set_flag(...)

template<class Fcn>
function<void(State &, const string &)> set_string( const Fcn &variable )
{
  return [variable]( State &state, const string &value ){ variable( state ) = value; };
}//set_string(...)

template<class Fcn>
function<void(State &, const string &)> add_string( const Fcn &variable )
{
  return [variable]( State &state, const string &value ){ variable( state ).push_back( value ); };
}//add_string(...)


void add_rename( State &state, const string &value )
{
  const string::size_type pos = value.find( '=' );
  if( pos == string::npos )
    throw ConvertError( ExitCode::BadDetectorOption, "'rename-det' argument must be of the form"
                        " \"OldName=NewName\" with the '=' characters required (for arg '" + value + "')." );

  const string from = trim_copy( value.substr( 0, pos ) );
  const string to = trim_copy( value.substr( pos + 1 ) );

  vector<pair<string,string>> &renames = state.cl.options.transform.rename_detectors;
  for( pair<string,string> &from_to : renames )
  {
    if( from_to.first == from )
    {
      from_to.second = to;
      return;
    }
  }//for( pair<string,string> &from_to : renames )

  renames.emplace_back( from, to );
}//void add_rename( State &state, const string &value )


void set_rebin_factor( State &state, const string &value )
{
  // 1 is no change, 2 combines two channels, 3 combines four, and so on.  Everything over about 17 is more
  //  channels than there can be, so just make sure we dont shift by too much.
  const unsigned int factor = to_number<unsigned int>( value );
  const unsigned int num_doublings = std::min( ((factor > 0) ? (factor - 1) : 0u), 31u );
  state.cl.options.transform.num_channels_to_combine = (size_t(1) << num_doublings);
}//void set_rebin_factor( State &state, const string &value )


#if( SpecUtils_ENABLE_URI_SPECTRA )
const pair<const char *,uint8_t> ns_uri_options[] = {
  { "NoDeflate",            EncodeOptions::NoDeflate },
  { "NoBaseXEncoding",      EncodeOptions::NoBaseXEncoding },
  { "CsvChannelData",       EncodeOptions::CsvChannelData },
  { "NoZeroCompressCounts", EncodeOptions::NoZeroCompressCounts },
  { "UseUrlSafeBase64",     EncodeOptions::UseUrlSafeBase64 },
  { "AsMailToUri",          EncodeOptions::AsMailToUri }
};//ns_uri_options

void add_uri_option( State &state, const string &value )
{
  string valid;
  for( const auto &name_value : ns_uri_options )
  {
    if( iequals_ascii( value, name_value.first ) )
    {
      state.cl.options.output.uri_encode_options |= name_value.second;
      return;
    }
    valid += (valid.empty() ? "'" : ", '") + string(name_value.first) + "'";
  }//for( const auto &name_value : ns_uri_options )

  throw ConvertError( ExitCode::InvalidUriOption, "An invalid 'uri-option' option, '" + value
                      + "' was specified.  Valid options are: " + valid );
}//void add_uri_option( State &state, const string &value )
#endif //#if( SpecUtils_ENABLE_URI_SPECTRA )


string join( const vector<string> &values )
{
  string answer;
  for( const string &val : values )
    answer += (answer.empty() ? "" : ", ") + val;
  return answer;
}//string join( const vector<string> &values )


#define STATE_VAR( var ) []( State &s ) -> auto & { return s.var; }
#define INPUT_VAR( var ) STATE_VAR( cl.options.input.var )
#define TRANSFORM_VAR( var ) STATE_VAR( cl.options.transform.var )
#define OUTPUT_VAR( var ) STATE_VAR( cl.options.output.var )

/** All options; this is the only place that needs to be changed to add an option. */
vector<Option> make_options()
{
  const char * const general = "General";
  const char * const files = "Input and output";
  const char * const filter = "Choosing what to include";
  const char * const sum = "Summing and combining";
  const char * const change = "Changing the data";
  const char * const specific = "Options for specific output formats";

  vector<Option> opts{
    { general, "help", 'h', ArgType::None, []( State &s, const string & ){ s.show_help = true; },
      "Print this help message." },
    { general, "about", 'a', ArgType::None, []( State &s, const string & ){ s.show_about = true; },
      "Print contact and license information." },
    { general, "version", 'v', ArgType::None, []( State &s, const string & ){ s.show_version = true; },
      "Print version information." },
    { general, "ini", '\0', ArgType::Value, set_string( STATE_VAR(ini_file) ),
      "INI file that gives some, or all, of the options, one per line, like \"format = pcf\"."
      " Options that can only be given once will be taken from the command line, if given there." },

    // Programs that do more than just convert files may use this to indicate to convert files.
    { "", "convert", 'c', ArgType::None, []( State &, const string & ){}, "" },

    { files, "input", 'i', ArgType::List, add_string( INPUT_VAR(files) ),
      "Input spectrum file.  You can specify this option multiple times." },
    { files, "output", 'o', ArgType::Value, set_string( OUTPUT_VAR(path) ),
      "Output file or directory; if there are multiple input files, this must be an existing directory." },
    { files, "format", 'f', ArgType::Value, set_string( STATE_VAR(format) ),
      "Format of the output.  Required if there are multiple input files; otherwise defaults to using"
      " the output files extension.\n"
      "Possible values: " + join( format_names() ) + ".\n"
      "Where: n42 is the same as 2012n42; xml is the same as 2006n42; chn is the integer variant; spc is"
      " the same as intspc, unless 'set-model' indicates otherwise; spe is the IAEA format; asc is the"
      " GADRAS ASCII format; gr130 is a 256 channel binary format; calp is only the energy calibration"
#if( SpecUtils_ENABLE_D3_CHART )
      "; html is a web-page with interactive charts; json is the data for those charts"
#endif
#if( SpecUtils_ENABLE_URI_SPECTRA )
      "; uri is, for example, for making QR-codes"
#endif
      "." },
    { files, "force", '\0', ArgType::Flag, set_flag( OUTPUT_VAR(overwrite) ),
      "Overwrite output files that already exist." },
    { files, "inputdir", '\0', ArgType::Value, set_string( INPUT_VAR(directory) ),
      "Try to convert all files in this directory.  The 'output' option must be an existing directory, and"
      " the 'format' option is required.  Can not be used with the 'input' option." },
    { files, "recursive", '\0', ArgType::Flag, set_flag( INPUT_VAR(recursive) ),
      "Also convert files in all sub-directories of 'inputdir'.  The output directory structure will mirror"
      " that of the input." },

    { filter, "det-to-include", '\0', ArgType::List, add_string( TRANSFORM_VAR(include_detectors) ),
      "Only include the detector with this name (case-sensitive).  You can specify this option multiple"
      " times.  Applied before renaming detectors." },
    { filter, "det-to-exclude", '\0', ArgType::List, add_string( TRANSFORM_VAR(exclude_detectors) ),
      "Remove the detector with this name (case-sensitive).  You can specify this option multiple times."
      "  Applied before renaming detectors." },
    { filter, "background-only", '\0', ArgType::Flag, set_flag( STATE_VAR(background_only) ),
      "Remove all spectra not marked as background." },
    { filter, "foreground-only", '\0', ArgType::Flag, set_flag( STATE_VAR(foreground_only) ),
      "Remove all spectra not marked as foreground.  If a file has a single sample that is not marked as"
      " anything, it is taken to be foreground." },
    { filter, "calibration-only", '\0', ArgType::Flag, set_flag( STATE_VAR(calibration_only) ),
      "Remove all spectra not marked as calibration." },
    { filter, "intrinsic-only", '\0', ArgType::Flag, set_flag( STATE_VAR(intrinsic_only) ),
      "Remove all spectra not marked as intrinsic." },
    { filter, "no-background-spec", '\0', ArgType::Flag, set_flag( STATE_VAR(no_background) ),
      "Remove all spectra marked, or inferred from the file format, as background." },
    { filter, "no-foreground-spec", '\0', ArgType::Flag, set_flag( STATE_VAR(no_foreground) ),
      "Remove all spectra marked, or inferred from the file format, as foreground.  If a file has a single"
      " sample that is not marked as anything, it is taken to be foreground." },
    { filter, "no-intrinsic-spec", '\0', ArgType::Flag, set_flag( STATE_VAR(no_intrinsic) ),
      "Remove all spectra marked, or inferred from the file format, as the detectors intrinsic radiation." },
    { filter, "no-calibration-spec", '\0', ArgType::Flag, set_flag( STATE_VAR(no_calibration) ),
      "Remove all spectra marked, or inferred from the file format, as calibration." },
    { filter, "no-unknown-spec", '\0', ArgType::Flag, set_flag( STATE_VAR(no_unknown) ),
      "Remove all spectra whose type is not marked, and can not be inferred from the file format." },
    { filter, "derived-only", '\0', ArgType::Flag, set_flag( TRANSFORM_VAR(remove_non_derived) ),
      "Remove all non-derived data.  Derived data has been summed, background subtracted, or otherwise"
      " manipulated by the detection system." },
    { filter, "no-derived", '\0', ArgType::Flag, set_flag( TRANSFORM_VAR(remove_derived) ),
      "Remove all derived data." },
    { filter, "all-calibrations", '\0', ArgType::Flag, set_flag( TRANSFORM_VAR(keep_all_energy_cal_variants) ),
      "Some files give the same spectra multiple times, but with different energy calibrations or binnings."
      "  By default only the one that makes the most sense is included (ex., linear over compressed, or"
      " larger energy range over smaller); this option will include all of them." },

    { sum, "sum-all-spectra", '\0', ArgType::Flag, set_flag( TRANSFORM_VAR(sum_all) ),
      "Sum all spectra in each input file, that pass any filters, to a single spectrum.  If used with"
      " 'combine-input-files', the output will be a single spectrum." },
    { sum, "sum-det-per-sample", '\0', ArgType::Flag, set_flag( OUTPUT_VAR(sum_detectors_per_sample) ),
      "For each sample number, sum all detectors together; i.e., output one spectrum per sample." },
    { sum, "sum-samples-per-det", '\0', ArgType::Flag, set_flag( OUTPUT_VAR(sum_samples_per_detector) ),
      "For each detector, sum all samples together; i.e., output one spectrum per detector." },
    { sum, "combine-multi", '\0', ArgType::Flag, set_flag( OUTPUT_VAR(sum_if_single_record_format) ),
      "When saving to a format that can only have a single spectrum, sum all spectra from the input file; by"
      " default a separate file is written for each spectrum.  Does not affect formats that can have"
      " multiple spectra.  If used with 'combine-input-files', each input file will be summed to a single"
      " record, before being added to the output, no matter the format." },
    { sum, "combine-input-files", '\0', ArgType::Flag, set_flag( STATE_VAR(combine) ),
      "Combine all input files to a single output file.  An output file name must be specified.  Records from"
      " different files will be given different sample numbers." },
    { sum, "combine-input-files-sort", '\0', ArgType::Value, set_string( STATE_VAR(combine_sort) ),
      "How to order records when using 'combine-input-files'.  The only possible value is 'time'; if not"
      " specified, records will be in the order of the input files." },

    { change, "rename-det", '\0', ArgType::List, add_rename,
      "Rename a detector, with the argument like \"OldName=NewName\" (case-sensitive).  You can specify this"
      " option multiple times; all names are changed at once, so names can be swapped." },
    { change, "normalize-det-names", '\0', ArgType::Flag, set_flag( TRANSFORM_VAR(normalize_detector_names) ),
      "Prepend N42 style names (ex. \"Aa1\", \"Bc2\") to detector names that do not start with one, and"
      " have not been renamed.  Names are assigned alphabetically; ex., \"VD1\", \"VD2\", \"VD3\" become"
      " \"Aa1 VD1\", \"Ba1 VD2\", \"Ab1 VD3\"." },
    { change, "CALp-file", '\0', ArgType::Value, set_string( TRANSFORM_VAR(calp_file) ),
      "Apply the energy calibration from this CALp file.  Applied after filtering and renaming detectors,"
      " but before any summing." },
    { change, "rebin-factor", '\0', ArgType::Value,
      set_rebin_factor,
      "Reduce the number of channels: 1 is no change, 2 is half as many channels, 3 is one fourth, 4 is one"
      " eighth, and so on.  Spectra whose number of channels can not be evenly divided are not changed." },
    { change, "linearize-lower-energy", '\0', ArgType::Value,
      []( State &s, const string &v ){ s.linearize_lower = to_number<float>( v ); },
      "Re-bin spectra to have equal width channels, starting at this energy, in keV.  Must be used with"
      " 'linearize-upper-energy'." },
    { change, "linearize-upper-energy", '\0', ArgType::Value,
      []( State &s, const string &v ){ s.linearize_upper = to_number<float>( v ); },
      "The upper energy, in keV, to use with 'linearize-lower-energy'." },
    { change, "set-model", '\0', ArgType::Value, set_string( STATE_VAR(model) ),
      "Alter some of the meta-information to be similar to what a file from this model would have.  This is"
      " only a hint, so you should test the output works for your use.\n"
      "Possible values: " + join( instrument_model_names() ) + "." },
    { change, "set-serial-number", '\0', ArgType::Value,
      []( State &s, const string &v ){ s.cl.options.transform.serial_number = v; },
      "Set the detectors serial number." }
  };//opts

#if( SpecUtils_ENABLE_D3_CHART )
  opts.push_back( { specific, "html-output", '\0', ArgType::Value, set_string( STATE_VAR(html_content) ),
      "What to write for the html format: 'all' for a self-contained web-page; 'json' for only the spectra;"
      " 'css' for the chart styling; 'js' for the SpectrumChartD3 library; 'd3' for the D3.js library." } );
#endif

#if( SpecUtils_INJA_TEMPLATES )
  opts.push_back( { specific, "template-file", '\0', ArgType::Value, set_string( OUTPUT_VAR(template_file) ),
      "Use this template to create the output; overrides the 'format' option." } );
  opts.push_back( { specific, "strip-template-blocks", '\0', ArgType::Flag,
      set_flag( OUTPUT_VAR(strip_template_blocks) ),
      "Strip whitespace around template blocks." } );
#endif

#if( SpecUtils_ENABLE_URI_SPECTRA )
  opts.push_back( { specific, "uri-option", '\0', ArgType::List, add_uri_option,
      "For the uri format, one of: NoDeflate, NoBaseXEncoding, CsvChannelData, NoZeroCompressCounts,"
      " UseUrlSafeBase64, or AsMailToUri.  You can specify this option multiple times." } );
  opts.push_back( { specific, "num-uri", '\0', ArgType::Value,
      []( State &s, const string &v ){ s.cl.options.output.num_uris = to_number<unsigned int>( v ); },
      "For the uri format, the number of URIs, from 1 to 9, to split the spectrum into.  Must be 1 if"
      " writing multiple spectra." } );
#endif

  return opts;
}//vector<Option> make_options()


class Parser
{
public:
  explicit Parser( const Options &defaults )
    : m_options( make_options() )
  {
    m_state.cl.options = defaults;
  }

  CommandLine parse( const vector<string> &args )
  {
    read_arguments( args );

    if( !m_state.ini_file.empty() )
      read_ini( m_state.ini_file );

    if( m_state.show_about )
      m_state.cl.action = CommandLine::Action::ShowAbout;
    else if( m_state.show_version )
      m_state.cl.action = CommandLine::Action::ShowVersion;
    else if( m_state.show_help )
      m_state.cl.action = CommandLine::Action::ShowHelp;
    else
      finish();

    return m_state.cl;
  }//CommandLine parse( const vector<string> &args )

private:
  const vector<Option> m_options;
  State m_state;

  /** The options that have been given, and their (last) value. */
  map<string,string> m_given;


  const Option *find_short( const char name ) const
  {
    for( const Option &opt : m_options )
    {
      if( opt.short_name && (opt.short_name == name) )
        return &opt;
    }
    return nullptr;
  }//find_short(...)


  /** Finds exact matches, or else a unique option starting with name; nullptr if no match. */
  const Option *find_long( const string &name ) const
  {
    vector<const Option *> matches;
    for( const Option &opt : m_options )
    {
      if( name == opt.name )
        return &opt;

      if( !name.empty() && *opt.section && starts_with( opt.name, name.c_str() ) )
        matches.push_back( &opt );
    }//for( const Option &opt : m_options )

    if( matches.size() > 1 )
    {
      vector<string> names;
      for( const Option *opt : matches )
        names.push_back( string("'--") + opt->name + "'" );
      throw_bad_argument( "option '--" + name + "' is ambiguous and matches " + join(names) );
    }//if( matches.size() > 1 )

    return matches.empty() ? nullptr : matches.front();
  }//find_long(...)


  /** Whether an argument that comes after an option that needs a value, is actually another option.
   Only exact matches are, so values like "-20", or "-file.pcf" can be used.
   */
  bool is_option( const string &arg ) const
  {
    if( (arg.size() < 2) || (arg[0] != '-') )
      return false;

    if( arg[1] != '-' )
      return (arg.size() == 2) && find_short( arg[1] );

    const string name = arg.substr( 2, arg.find('=') - 2 );
    return name.empty() || std::any_of( begin(m_options), end(m_options), [&name]( const Option &opt ) -> bool {
      return (name == opt.name);
    } );
  }//bool is_option( const string &arg ) const


  void set( const Option &opt, const string &value )
  {
    const auto previous = m_given.find( opt.name );
    if( previous != end(m_given) )
    {
      // It is common for scripts to append something like "--force", even if it may already be there
      const bool same_flag = ((opt.type == ArgType::Flag) && (to_bool(previous->second) == to_bool(value)));

      if( (opt.type == ArgType::Value) || ((opt.type == ArgType::Flag) && !same_flag) )
        throw_bad_argument( string("option '--") + opt.name + "' cannot be specified more than once" );
    }//if( previous != end(m_given) )

    m_given[opt.name] = value;

    try
    {
      opt.set( m_state, value );
    }catch( ConvertError & )
    {
      throw;
    }catch( std::exception &e )
    {
      throw_bad_argument( "the argument ('" + value + "') for option '--" + string(opt.name)
                          + "' is invalid: " + e.what() );
    }
  }//void set( const Option &opt, const string &value )


  void read_arguments( const vector<string> &args )
  {
    vector<Source> &input_files = m_state.cl.options.input.files;

    for( size_t i = 0; i < args.size(); ++i )
    {
      // The check for if a GUI program should instead act as a command line program allows "-convert"
      const string arg = (args[i] == "-convert") ? string("--convert") : args[i];

      if( arg == "--" )
      {
        input_files.insert( end(input_files), begin(args) + i + 1, end(args) );
        break;
      }

      if( (arg.size() < 2) || (arg[0] != '-') )
      {
        input_files.push_back( arg );
        continue;
      }

      // Uses the next argument for the value of an option that requires one.
      auto next_value = [&]( const Option &opt ) -> string {
        if( ((i + 1) >= args.size()) || is_option(args[i+1]) )
          throw_bad_argument( string("the required argument for option '--") + opt.name + "' is missing" );
        i += 1;
        return args[i];
      };//next_value lambda

      // The next argument may be a value for a yes/no option, but only use it if it looks like one, so
      //  things like `--force input.n42` work.
      auto next_flag_value = [&]() -> string {
        if( ((i + 1) >= args.size()) || !(args[i+1].empty() || to_bool(args[i+1])) )
          return "true";
        i += 1;
        return args[i].empty() ? string("true") : args[i]; //ex., an empty, but quoted, variable in a script
      };//next_flag_value lambda

      if( arg[1] == '-' )
      {
        const string::size_type equal_pos = arg.find( '=' );
        const string name = arg.substr( 2, (equal_pos == string::npos) ? equal_pos : (equal_pos - 2) );
        const Option * const opt = find_long( name );
        if( !opt )
          throw_bad_argument( "unrecognized option '--" + name + "'" );

        if( equal_pos != string::npos )
        {
          if( opt->type == ArgType::None )
            throw_bad_argument( string("option '--") + opt->name + "' does not take any arguments" );

          // Probably a mistake (ex., an unset variable in a script), so dont silently ignore
          if( (equal_pos + 1) == arg.size() )
            throw_bad_argument( string("the argument for option '--") + opt->name
                                + "' should follow immediately after the equal sign" );
          set( *opt, arg.substr(equal_pos + 1) );
        }else
        {
          switch( opt->type )
          {
            case ArgType::None:  set( *opt, "" );                 break;
            case ArgType::Flag:  set( *opt, next_flag_value() );  break;
            case ArgType::Value:
            case ArgType::List:  set( *opt, next_value( *opt ) ); break;
          }//switch( opt->type )
        }//if( equal_pos != string::npos ) / else

        continue;
      }//if( a long option )

      // One or more short options; the value may be in the same argument, ex. "-fpcf"
      for( size_t pos = 1; pos < arg.size(); ++pos )
      {
        const Option * const opt = find_short( arg[pos] );
        if( !opt )
          throw_bad_argument( "unrecognized option '-" + arg.substr(pos) + "'" );

        if( opt->type == ArgType::None )
        {
          set( *opt, "" );
          continue;
        }

        set( *opt, ((pos + 1) < arg.size()) ? arg.substr(pos + 1) : next_value(*opt) );
        break;
      }//for( size_t pos = 1; pos < arg.size(); ++pos )
    }//for( size_t i = 0; i < args.size(); ++i )

    if( !input_files.empty() )
      m_given["input"] = "";
  }//void read_arguments( const vector<string> &args )


  void read_ini( const string &path )
  {
    try
    {
#ifdef _WIN32
      ifstream input( convert_from_utf8_to_utf16(path).c_str() );
#else
      ifstream input( path.c_str() );
#endif
      if( !input )
        throw runtime_error( "Could not open file." );

      // Options that can be given multiple times, but that shouldnt be added to by the INI file.
      const bool have_inputs = !!m_given.count( "input" );

      const map<string,string> on_command_line = m_given;
      m_given.clear();

      string line;
      while( std::getline( input, line ) )
      {
        line = trim_copy( line.substr( 0, line.find('#') ) );
        if( line.empty() )
          continue;

        const string::size_type pos = line.find( '=' );
        const string name = trim_copy( line.substr( 0, pos ) );
        const string value = (pos == string::npos) ? string() : trim_copy( line.substr( pos + 1 ) );

        const auto opt = std::find_if( begin(m_options), end(m_options), [&name]( const Option &o ){
          return (name == o.name);
        } );

        if( opt == end(m_options) )
          throw runtime_error( "unrecognized option '" + name + "'" );

        if( pos == string::npos )
          throw runtime_error( "option '" + name + "' must be followed by '=', and a value" );

        if( name == "ini" ) //INI files can not include other INI files
          continue;

        if( (opt->type == ArgType::List) ? (have_inputs && (name == "input")) : !!on_command_line.count(name) )
          continue;

        // An option with nothing after the '=' is the same as giving it without a value
        set( *opt, ((opt->type == ArgType::Flag) && value.empty()) ? string("true") : value );
      }//while( std::getline( input, line ) )
    }catch( ConvertError &e )
    {
      const ExitCode code = (e.code() == ExitCode::BadArguments) ? ExitCode::BadIniOrHtmlOption : e.code();
      throw ConvertError( code, "Error parsing INI configuration file '" + path + "': " + e.what() );
    }catch( std::exception &e )
    {
      throw ConvertError( ExitCode::BadIniOrHtmlOption,
                          "Error parsing INI configuration file '" + path + "': " + e.what() );
    }//try / catch
  }//void read_ini( const string &path )


  /** Fills in the options that depend on multiple arguments, or need to be converted from text. */
  void finish()
  {
    Options &options = m_state.cl.options;

    if( m_state.combine && !*m_state.combine )
      options.output.combine = Combine::No;
    const bool combining = m_state.combine.value_or( options.output.combine != Combine::No );
    if( options.output.path.empty() && options.input.directory.empty()
       && !combining && (options.input.files.size() > 1) )
    {
      options.output.path = options.input.files.back().path;
      if( options.output.path.empty() ) //ex., an empty, but quoted, variable in a script
        options.output.path = ".";
      options.input.files.pop_back();
    }

    const string format = trim_copy( m_state.format );
    if( !format.empty() )
    {
      const optional<Format> parsed = format_from_name( format );
      if( !parsed )
        throw ConvertError( ExitCode::UnknownFormat, "Output format type specified ('" + format
                            + "'), is invalid.  Valid values are:\n\t" + join( format_names() ) );
      options.output.format = *parsed;
    }//if( !format.empty() )

    const string model = trim_copy( m_state.model );
    if( !model.empty() )
    {
      options.transform.instrument_model = instrument_model_from_name( model );
      if( !options.transform.instrument_model )
        throw ConvertError( ExitCode::BadDetectorOption, "Detector model '" + model + "' is invalid;"
                            " valid models are: " + join( instrument_model_names() ) );
    }//if( !model.empty() )

    set_source_types();

    const string sort = to_lower_ascii_copy( trim_copy( m_state.combine_sort ) );
    if( !sort.empty() && (sort != "time") )
      throw ConvertError( ExitCode::CombineInvalidSort,
                          "The 'combine-input-files-sort' option, if specified, can only be 'time'." );
    if( !sort.empty() && !combining )
      throw ConvertError( ExitCode::CombineSortWithoutCombine, "The 'combine-input-files-sort' option can"
                          " only be specified along with the 'combine-input-files' option." );
    if( m_state.combine.value_or(false) || !sort.empty() )
      options.output.combine = sort.empty() ? Combine::InputOrder : Combine::TimeOrder;

    if( m_state.linearize_lower.has_value() != m_state.linearize_upper.has_value() )
      throw ConvertError( ExitCode::LinearizeNeedsBothEnergies, "If you specify 'linearize-lower-energy' or"
                          " 'linearize-upper-energy', you must specify both of them." );
    if( m_state.linearize_lower )
      options.transform.linearize_energy_range = make_pair( *m_state.linearize_lower, *m_state.linearize_upper );

    set_html_content();
  }//void finish()


  void set_source_types()
  {
    std::set<SourceType> &remove = m_state.cl.options.transform.remove_source_types;

    const pair<optional<bool>,SourceType> removals[] = {
      { m_state.no_background,  SourceType::Background },
      { m_state.no_foreground,  SourceType::Foreground },
      { m_state.no_intrinsic,   SourceType::IntrinsicActivity },
      { m_state.no_calibration, SourceType::Calibration },
      { m_state.no_unknown,     SourceType::Unknown }
    };//removals

    const pair<bool,SourceType> only[] = {
      { m_state.background_only,  SourceType::Background },
      { m_state.foreground_only,  SourceType::Foreground },
      { m_state.intrinsic_only,   SourceType::IntrinsicActivity },
      { m_state.calibration_only, SourceType::Calibration }
    };//only

    for( const auto &val : removals )
    {
      if( val.first && *val.first )
        remove.insert( val.second );
      else if( val.first )
        remove.erase( val.second ); //explicitly given as false, so override the default

      for( const auto &only_val : only )
      {
        if( only_val.first && (only_val.second != val.second) )
          remove.insert( val.second );
      }
    }//for( const auto &val : removals )
  }//void set_source_types()


  void set_html_content()
  {
    const string content = to_lower_ascii_copy( trim_copy( m_state.html_content ) );
    if( content.empty() )
      return;

    // This option is ignored for other formats, even if it isnt valid
    const OutputOptions &output = m_state.cl.options.output;
    optional<Format> format = output.format;
    if( output.format == Format::FromOutputName )
    {
      const string::size_type pos = output.path.find_last_of( '.' );
      format = format_from_name( (pos == string::npos) ? string() : output.path.substr(pos + 1) );
    }

    if( (format != Format::Html) || !output.template_file.empty() )
      return;

    const map<string,HtmlContent> values{
      { "all", HtmlContent::All }, { "json", HtmlContent::Json }, { "css", HtmlContent::Css },
      { "js", HtmlContent::Js }, { "d3", HtmlContent::D3 }
    };//values

    if( content == "controls" )
      throw ConvertError( ExitCode::HtmlControlsNotSupported, "Writing controls HTML is not supported yet - sorry" );

    const auto pos = values.find( content );
    if( pos == end(values) )
      throw ConvertError( ExitCode::BadIniOrHtmlOption, "The 'html-output' option must specify exactly one"
                          " of the following: all, json, css, js, d3.  You specified '" + content + "'" );

    m_state.cl.options.output.html_content = pos->second;
  }//void set_html_content()
};//class Parser


unsigned int terminal_width()
{
#if defined(_WIN32)
  CONSOLE_SCREEN_BUFFER_INFO info;
  const HANDLE handle = GetStdHandle( STD_OUTPUT_HANDLE );
  if( (handle != INVALID_HANDLE_VALUE) && GetConsoleScreenBufferInfo(handle, &info) )
    return static_cast<unsigned int>( info.srWindow.Right - info.srWindow.Left );
#elif defined(TIOCGWINSZ)
  winsize ws = {};
  if( (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != -1) && ws.ws_col )
    return ws.ws_col;
#endif

  return 80;
}//unsigned int terminal_width()


/** Splits text into lines at spaces, so each is no wider than specified, unless a single word is. */
vector<string> wrap_text( const string &text, const size_t width )
{
  vector<string> lines;

  istringstream paragraphs( text );
  string paragraph;
  while( std::getline( paragraphs, paragraph ) )
  {
    string line, word;
    istringstream words( paragraph );
    while( words >> word )
    {
      if( !line.empty() && ((line.size() + 1 + word.size()) > width) )
      {
        lines.push_back( line );
        line.clear();
      }
      line += (line.empty() ? "" : " ") + word;
    }//while( words >> word )
    lines.push_back( line );
  }//while( std::getline( paragraphs, paragraph ) )

  return lines;
}//vector<string> wrap_text( const string &text, const size_t width )
}//namespace


namespace SpecUtils
{
namespace Convert
{

CommandLine parse_command_line( const std::vector<std::string> &args, const Options &defaults )
{
  return Parser( defaults ).parse( args );
}//CommandLine parse_command_line(...)


std::string command_line_help( const ProgramInfo &info )
{
  const size_t width = std::max( 40u, (info.help_width ? info.help_width : terminal_width()) );
  const size_t indent = std::min( size_t(34), width/2 );

  stringstream help;
  help << "Usage: " << info.command << " [options] input_file output_file\n"
       << "       " << info.command << " [options] input_file_1 input_file_2 ... output_directory\n"
       << "\nOptions without an argument can also be given like '--force=true', or '--force=false'.\n";

  string section;
  for( const Option &opt : make_options() )
  {
    if( !*opt.section )
      continue;

    if( section != opt.section )
    {
      section = opt.section;
      help << "\n" << section << ":\n";
    }

    string name = "  ";
    if( opt.short_name )
      name += string("-") + opt.short_name + ", ";
    name += string("--") + opt.name;
    if( (opt.type == ArgType::Value) || (opt.type == ArgType::List) )
      name += " arg";

    help << name;

    bool on_name_line = (name.size() < indent);
    for( const string &line : wrap_text( opt.help, width - indent - 1 ) )
    {
      if( on_name_line )
        help << string( indent - name.size(), ' ' );
      else
        help << "\n" << string( indent, ' ' );
      on_name_line = false;
      help << line;
    }//for( loop over lines of help )
    help << "\n";
  }//for( const Option &opt : make_options() )

  help << "\nExample uses:\n"
       << "  " << info.command << " input.n42 output.pcf\n"
       << "  " << info.command << " --format=CSV --no-background-spec ./path/to/input/*.n42 ./path/to/output\n"
       << "  " << info.command << " --format=n42 --sum-all-spectra input_0.pcf input_1.csv --output ./output/\n"
       << "  " << info.command << " --combine-input-files -i input_0.pcf -i input_1.csv -o output.n42\n"
       << "  " << info.command << " --rename-det \"Gamma 1=Aa1\" input.n42 output.pcf\n"
#if( SpecUtils_ENABLE_D3_CHART )
       << "  " << info.command << " input.n42 output.html\n"
#endif
       ;

  return help.str();
}//std::string command_line_help( const ProgramInfo &info )


int run_command_line( const std::vector<std::string> &args, const ProgramInfo &info,
                      std::ostream &out, std::ostream &err, const Options &defaults )
{
  CommandLine cl;

  try
  {
    cl = parse_command_line( args, defaults );
  }catch( ConvertError &e )
  {
    if( e.code() == ExitCode::BadArguments )
      err << "Error parsing command line arguments: " << e.what() << "\n"
          << "Use '" << info.command << " --help' to see available options." << endl;
    else
      err << e.what() << endl;
    return static_cast<int>( e.code() );
  }//try / catch

  switch( cl.action )
  {
    case CommandLine::Action::ShowHelp:
      out << command_line_help( info ) << endl;
      return 0;

    case CommandLine::Action::ShowAbout:
      out << info.about << endl;
      return 0;

    case CommandLine::Action::ShowVersion:
      out << info.version << endl;
      return 0;

    case CommandLine::Action::Convert:
      break;
  }//switch( cl.action )

  const Result result = convert( cl.options, [&out,&err]( const MessageLevel level, const string &msg ){
    ((level == MessageLevel::Info) ? out : err) << msg << endl;
  } );

  if( result.code == ExitCode::NoInput )
    out << "\n" << command_line_help( info ) << endl;

  return static_cast<int>( result.code );
}//int run_command_line(...)

}//namespace Convert
}//namespace SpecUtils
