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

#include <map>
#include <set>
#include <cmath>
#include <locale>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>

#ifdef _WIN32
#include <direct.h>
#else
#include <csignal>
#include <unistd.h>
#include <sys/resource.h>
#endif

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "SpecUtils/DateTime.h"
#include "SpecUtils/SpecFile.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/Filesystem.h"
#include "SpecUtils/SpecFileConvert.h"
#include "SpecUtils/EnergyCalibration.h"
#include "SpecUtils/SpecFileConvertCli.h"

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include "SpecUtils/UriSpectrum.h"
#endif

using namespace std;
using namespace SpecUtils;
using namespace SpecUtils::Convert;

namespace
{
/** Creates a temporary directory, that is removed, along with its contents, at end of scope. */
class TempDir
{
public:
  TempDir() : m_path( temp_file_name( "test_spec_file_convert", temp_dir() ) )
  {
    REQUIRE( create_directory( m_path ) == 1 );
  }

  ~TempDir()
  {
    for( const string &file : recursive_ls( m_path ) )
      remove_file( file );
    remove_directories( m_path );
  }

  string path( const string &name ) const { return append_path( m_path, name ); }
  const string &path() const { return m_path; }

  string make_directory( const string &name ) const
  {
    REQUIRE( create_directory( path(name) ) == 1 );
    return path( name );
  }

  /** Names of the files (not including directories) in the temporary directory. */
  set<string> files() const
  {
    set<string> names;
    for( const string &file : ls_files_in_directory( m_path ) )
      names.insert( filename(file) );
    return names;
  }

private:
  static void remove_directories( const string &dir )
  {
    for( const string &sub : ls_directories_in_directory( dir ) )
      remove_directories( sub );
#ifdef _WIN32
    _wrmdir( convert_from_utf8_to_utf16(dir).c_str() );
#else
    rmdir( dir.c_str() );
#endif
  }

  string m_path;
};//class TempDir


void write_text( const string &path, const string &text )
{
  ofstream output( path.c_str(), ios::out | ios::binary );
  output << text;
  REQUIRE( output.good() );
}


shared_ptr<Measurement> make_meas( const int sample, const string &detector, const SourceType type,
                                   const float counts, const float neutrons = -1.0f )
{
  auto cal = make_shared<EnergyCalibration>();
  cal->set_polynomial( 64, {0.0f, 10.0f}, {} );

  auto m = make_shared<Measurement>();
  m->set_gamma_counts( make_shared<vector<float>>( 64, counts ), 9.0f, 10.0f );
  m->set_energy_calibration( cal );
  if( neutrons >= 0.0f )
    m->set_neutron_counts( {neutrons}, 10.0f );
  m->set_sample_number( sample );
  m->set_detector_name( detector );
  m->set_source_type( type );
  m->set_start_time( time_from_string("2026-10-21T12:00:00") + chrono::seconds(60*sample) );
  return m;
}//make_meas(...)


SpecFile make_file( const vector<shared_ptr<Measurement>> &meass )
{
  SpecFile spec;
  for( const auto &m : meass )
    spec.add_measurement( m, false );
  spec.cleanup_after_load( SpecFile::CleanupAfterLoadFlags::DontChangeOrReorderSamples );
  return spec;
}


/** Three samples (background, then two foreground), from two detectors; each channel of a record has
 `10*sample + detector` counts, and there are `sample` neutrons.
 */
SpecFile make_multi()
{
  vector<shared_ptr<Measurement>> meass;
  for( int sample = 1; sample <= 3; ++sample )
  {
    const SourceType type = (sample == 1) ? SourceType::Background : SourceType::Foreground;
    for( int det = 1; det <= 2; ++det )
      meass.push_back( make_meas( sample, "VD" + to_string(det), type, 10.0f*sample + det, 1.0f*sample ) );
  }
  return make_file( meass );
}


string write_multi( const TempDir &dir, const string &name = "multi.n42" )
{
  make_multi().write_to_file( dir.path(name), SaveSpectrumAsType::N42_2012 );
  return dir.path( name );
}

string write_single( const TempDir &dir, const string &name, const float counts, const int minute = 1 )
{
  make_file( { make_meas( minute, "Aa1", SourceType::Foreground, counts ) } )
    .write_to_file( dir.path(name), SaveSpectrumAsType::N42_2012 );
  return dir.path( name );
}


SpecFile load( const string &path )
{
  SpecFile spec;
  REQUIRE_MESSAGE( spec.load_file( path, ParserType::Auto, path ), path );
  return spec;
}


struct Run
{
  int code = -1;
  string out, err;
};

Run run( const vector<string> &args )
{
  stringstream out, err;
  ProgramInfo info;
  info.version = "the version";
  info.about = "the about";
  info.help_width = 100;
  Run answer;
  answer.code = run_command_line( args, info, out, err );
  answer.out = out.str();
  answer.err = err.str();
  return answer;
}


string read_text( const string &path )
{
  vector<char> data;
  load_file_data( path.c_str(), data );
  return data.data();
}


/** A class with additional information to write to N42 files, like InterSpec has. */
class DerivedSpecFile : public SpecFile
{
public:
  /** The additional information of each file, as they are written. */
  static vector<string> &written()
  {
    static vector<string> s_written;
    return s_written;
  }

  explicit DerivedSpecFile( const string &extra ) : m_extra( extra ) {}

  shared_ptr<rapidxml::xml_document<char>> create_2012_N42_xml() const override
  {
    written().push_back( m_extra );
    return SpecFile::create_2012_N42_xml();
  }

private:
  string m_extra;
};//class DerivedSpecFile


/** Text of a N42 file, with one normal, and one derived measurement. */
string derived_n42()
{
  auto spectrum = []( const string &id, const string &counts ) -> string {
    string channels;
    for( int i = 0; i < 64; ++i )
      channels += counts + " ";
    return "<MeasurementClassCode>Foreground</MeasurementClassCode>"
           "<StartDateTime>2026-10-21T12:00:00Z</StartDateTime><RealTimeDuration>PT10S</RealTimeDuration>"
           "<Spectrum id=\"" + id + "Gamma\" radDetectorInformationReference=\"Aa1\" energyCalibrationReference=\"cal\">"
           "<LiveTimeDuration>PT9S</LiveTimeDuration><ChannelData>" + channels + "</ChannelData></Spectrum>";
  };//spectrum lambda

  return "<?xml version=\"1.0\"?>\n<RadInstrumentData xmlns=\"http://physics.nist.gov/N42/2011/N42\" n42DocUUID=\"doc\">"
    "<RadInstrumentInformation id=\"Inst\"><RadInstrumentManufacturerName>Test</RadInstrumentManufacturerName>"
    "<RadInstrumentModelName>Test</RadInstrumentModelName>"
    "<RadInstrumentClassCode>Radionuclide Identifier</RadInstrumentClassCode></RadInstrumentInformation>"
    "<RadDetectorInformation id=\"Aa1\"><RadDetectorCategoryCode>Gamma</RadDetectorCategoryCode>"
    "<RadDetectorKindCode>NaI</RadDetectorKindCode></RadDetectorInformation>"
    "<EnergyCalibration id=\"cal\"><CoefficientValues>0 10 0</CoefficientValues></EnergyCalibration>"
    "<RadMeasurement id=\"Raw\">" + spectrum( "Raw", "5" ) + "</RadMeasurement>"
    "<DerivedData id=\"Sub\">" + spectrum( "Sub", "3" ) + "</DerivedData></RadInstrumentData>";
}//string derived_n42()


vector<string> input_paths( const Options &options )
{
  vector<string> answer;
  for( const Source &source : options.input.files )
    answer.push_back( source.path );
  return answer;
}


/** Makes a Source, whose data is a copy of what is passed in, like for a file open in InterSpec. */
Source in_memory( const string &name, const shared_ptr<const SpecFile> &spec )
{
  Source source;
  source.name = name;
  source.open = [spec](){ return make_shared<SpecFile>( *spec ); };
  return source;
}


/** Keeps output files in memory, instead of writing to disk. */
struct MemoryOutput
{
  map<string,shared_ptr<stringstream>> files;

  function<shared_ptr<ostream>(const string &)> opener()
  {
    return [this]( const string &name ){ return files[name] = make_shared<stringstream>(); };
  }

  set<string> names() const
  {
    set<string> answer;
    for( const auto &name_file : files )
      answer.insert( name_file.first );
    return answer;
  }
};//struct MemoryOutput


/** The exit code from trying to parse the arguments. */
ExitCode parse_error( const vector<string> &args )
{
  try
  {
    parse_command_line( args );
  }catch( ConvertError &e )
  {
    return e.code();
  }
  return ExitCode::Success;
}
}//namespace


TEST_CASE( "Command line: forms of options" )
{
  const vector<vector<string>> equivalents{
    { "--format=pcf", "--input=in.n42", "--output=out" },
    { "--format", "pcf", "--input", "in.n42", "--output", "out" },
    { "-f", "pcf", "-i", "in.n42", "-o", "out" },
    { "-fpcf", "-iin.n42", "-oout" },
    { "--form=PCF", "in.n42", "out" },
    { "-f", " pcf ", "in.n42", "out" },
    { "in.n42", "out", "--format=pcf" },
    { "--convert", "--format=pcf", "in.n42", "out" },
    { "-c", "--format=pcf", "in.n42", "out" },
    { "--format=pcf", "--", "in.n42", "out" }
  };

  for( const vector<string> &args : equivalents )
  {
    CAPTURE( args[0] );
    const CommandLine cl = parse_command_line( args );
    CHECK( cl.action == CommandLine::Action::Convert );
    CHECK( cl.options.output.format == Format::Pcf );
    CHECK( input_paths( cl.options ) == vector<string>{"in.n42"} );
    CHECK( cl.options.output.path == "out" );
  }//for( const vector<string> &args : equivalents )

  // Order of input files is kept, no matter how specified
  const CommandLine cl = parse_command_line( { "-i", "a", "b", "-i", "c", "-o", "out" } );
  CHECK( input_paths( cl.options ) == vector<string>{"a", "b", "c"} );

  // The last file isnt taken as the output when combining, or an output is specified
  CHECK( parse_command_line( { "--combine-input-files", "a", "b" } ).options.input.files.size() == 2 );

  // The check for if a GUI program should act as a command line program, allows a single dash
  CHECK( parse_command_line( { "-convert", "in", "out" } ).options.output.path == "out" );

  // Values can look like options, as long as they arent exactly one
  CHECK( parse_command_line( { "-i", "in", "-o", "-out.pcf" } ).options.output.path == "-out.pcf" );
  CHECK( parse_command_line( { "--set-serial-number", "-c5", "in", "out" } ).options.transform.serial_number == string("-c5") );

  // Arguments after "--" are not options
  CHECK( input_paths( parse_command_line( { "-o", "out", "--", "--force" } ).options ) == vector<string>{"--force"} );
}//TEST_CASE( "Command line: forms of options" )


TEST_CASE( "Command line: yes/no options" )
{
  auto overwrite = []( const vector<string> &args ){ return parse_command_line(args).options.output.overwrite; };

  CHECK( !overwrite( { "in", "out" } ) );
  CHECK( overwrite( { "--force", "true", "in", "out" } ) );
  CHECK( overwrite( { "--force=1", "in", "out" } ) );
  CHECK( overwrite( { "in", "out", "--force" } ) );
  CHECK( !overwrite( { "--force", "off", "in", "out" } ) );
  CHECK( !overwrite( { "--force=No", "in", "out" } ) );
  CHECK( parse_error( { "--force=maybe", "in", "out" } ) == ExitCode::BadArguments );

  // Can be repeated (ex. a script appending it), but not contradicted
  CHECK( overwrite( { "--force", "in", "out", "--force", "--force=yes" } ) );
  CHECK( parse_error( { "--force", "in", "out", "--force=0" } ) == ExitCode::BadArguments );

  // An empty value (ex., from a quoted variable in a script) is the same as not giving a value
  CHECK( overwrite( { "--force", "", "in", "out" } ) );
  CHECK( parse_command_line( { "--force", "", "in", "out" } ).options.input.files.size() == 1 );
  CHECK( parse_command_line( { "in", "" } ).options.output.path == "." );

  // A file name right after the option should not be taken as its value
  const CommandLine cl = parse_command_line( { "--force", "in", "out" } );
  CHECK( cl.options.output.overwrite );
  CHECK( input_paths( cl.options ) == vector<string>{"in"} );
  CHECK( cl.options.output.path == "out" );
}//TEST_CASE( "Command line: yes/no options" )


TEST_CASE( "Command line: errors" )
{
  CHECK( parse_error( { "--sum-all-spetra", "in", "out" } ) == ExitCode::BadArguments ); //mis-spelled
  CHECK( parse_error( { "-z", "in", "out" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "--sum", "in", "out" } ) == ExitCode::BadArguments );            //ambiguous
  CHECK( parse_error( { "--=3" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "in", "--output" } ) == ExitCode::BadArguments );                //no value
  CHECK( parse_error( { "in", "--output", "--force" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "-f", "pcf", "-f", "csv", "in", "out" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "in", "-o", "-f" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "in", "-o", "--", "out" } ) == ExitCode::BadArguments );

  // Nothing after the equal sign; ex., from an unset variable in a script
  for( const char *arg : { "--CALp-file=", "--output=", "--format=", "--ini=", "--inputdir=", "--input=",
                           "--force=", "--rename-det=", "--set-serial-number=" } )
    CHECK_MESSAGE( parse_error( { arg, "in", "out" } ) == ExitCode::BadArguments, arg );

  CHECK( parse_error( { "--help=1" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "--rebin-factor=x", "in", "out" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "--rebin-factor=-1", "in", "out" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "--rebin-factor=2.5", "in", "out" } ) == ExitCode::BadArguments );
  CHECK( parse_error( { "--format=zzz", "in", "out" } ) == ExitCode::UnknownFormat );
  CHECK( parse_error( { "--set-model=zzz", "in", "out" } ) == ExitCode::BadDetectorOption );
  CHECK( parse_error( { "--rename-det=zzz", "in", "out" } ) == ExitCode::BadDetectorOption );
  CHECK( parse_error( { "--ini=does_not_exist.ini", "in", "out" } ) == ExitCode::BadIniOrHtmlOption );
  CHECK( parse_error( { "--combine-input-files-sort=zzz", "in", "out" } ) == ExitCode::CombineInvalidSort );
  CHECK( parse_error( { "--combine-input-files-sort=time", "in", "out" } ) == ExitCode::CombineSortWithoutCombine );
  CHECK( parse_error( { "--linearize-lower-energy=0", "in", "out" } ) == ExitCode::LinearizeNeedsBothEnergies );
#if( SpecUtils_ENABLE_D3_CHART )
  CHECK( parse_error( { "--html-output=zzz", "-f", "html", "in", "out" } ) == ExitCode::BadIniOrHtmlOption );
  CHECK( parse_error( { "--html-output=zzz", "in", "out.html" } ) == ExitCode::BadIniOrHtmlOption );
  CHECK( parse_error( { "--html-output=controls", "-f", "html", "in", "out" } ) == ExitCode::HtmlControlsNotSupported );
  // Is ignored if not writing HTML
  CHECK( parse_error( { "--html-output=zzz", "in", "out.pcf" } ) == ExitCode::Success );
  CHECK( parse_error( { "--html-output=zzz", "-f", "json", "in", "out.html" } ) == ExitCode::Success );
#endif
#if( SpecUtils_ENABLE_URI_SPECTRA )
  CHECK( parse_error( { "--uri-option=zzz", "in", "out" } ) == ExitCode::InvalidUriOption );
#endif

  // The message should tell the user which option is the problem, and go to err, not out
  const Run result = run( { "--sum-all-spetra", "in", "out" } );
  CHECK( result.code == 1 );
  CHECK( contains( result.err, "sum-all-spetra" ) );
  CHECK( result.out.empty() );
}//TEST_CASE( "Command line: errors" )


TEST_CASE( "Command line: values" )
{
  const Options options = parse_command_line( {
    "--rename-det=A=B", "--rename-det", " Gamma 1 = C ", "--det-to-include=X", "--det-to-include", "Y",
    "--det-to-exclude=Z", "--linearize-lower-energy", "-20", "--linearize-upper-energy", "3E3",
    "--rebin-factor", "3", "--set-model=detectiveex", "--set-serial-number", "", "--CALp-file=a.CALp",
    "--combine-input-files", "--combine-input-files-sort=Time", "--no-derived", "in1", "in2", "-o", "out"
  } ).options;

  const TransformOptions &transform = options.transform;
  CHECK( transform.rename_detectors == vector<pair<string,string>>{ {"A","B"}, {"Gamma 1","C"} } );
  CHECK( transform.include_detectors == vector<string>{"X", "Y"} );
  CHECK( transform.exclude_detectors == vector<string>{"Z"} );
  REQUIRE( transform.linearize_energy_range.has_value() );
  CHECK( transform.linearize_energy_range->first == -20.0f );
  CHECK( transform.linearize_energy_range->second == 3000.0f );
  CHECK( transform.num_channels_to_combine == 4 );
  CHECK( transform.instrument_model == InstrumentModel::DetectiveEX );
  REQUIRE( transform.serial_number.has_value() );
  CHECK( transform.serial_number->empty() );
  CHECK( transform.calp_file == "a.CALp" );
  CHECK( transform.remove_derived );
  CHECK( !transform.remove_non_derived );
  CHECK( options.output.combine == Combine::TimeOrder );

  auto channels_combined = []( const string &factor ){
    return parse_command_line( {"--rebin-factor", factor, "in", "out"} ).options.transform.num_channels_to_combine;
  };
  CHECK( channels_combined( "0" ) == 1 );
  CHECK( channels_combined( "1" ) == 1 );
  CHECK( channels_combined( "2" ) == 2 );
  CHECK( channels_combined( "5" ) == 16 );
  CHECK( channels_combined( "4000000000" ) > 65536 );

  auto removed = []( const string &arg ){
    return parse_command_line( {arg, "in", "out"} ).options.transform.remove_source_types;
  };
  CHECK( removed( "--no-background-spec" ) == set<SourceType>{ SourceType::Background } );
  CHECK( removed( "--no-unknown-spec" ) == set<SourceType>{ SourceType::Unknown } );
  CHECK( removed( "--foreground-only" ) == set<SourceType>{ SourceType::Background, SourceType::Calibration,
                                                  SourceType::IntrinsicActivity, SourceType::Unknown } );
  const set<SourceType> all_types{ SourceType::Background, SourceType::Calibration, SourceType::Foreground,
                                   SourceType::IntrinsicActivity, SourceType::Unknown };
  const map<string,SourceType> type_options{
    { "background", SourceType::Background }, { "foreground", SourceType::Foreground },
    { "calibration", SourceType::Calibration }, { "intrinsic", SourceType::IntrinsicActivity }
  };
  for( const auto &name_type : type_options )
  {
    CAPTURE( name_type.first );
    set<SourceType> expected = all_types;
    expected.erase( name_type.second );
    CHECK( removed( "--" + name_type.first + "-only" ) == expected );
    CHECK( removed( "--no-" + name_type.first + "-spec" ) == set<SourceType>{ name_type.second } );
  }

  for( const string &name : format_names() )
  {
    CAPTURE( name );
    CHECK( format_from_name( name ).has_value() );
    CHECK( parse_command_line( {"--format", name, "in", "out"} ).options.output.format == format_from_name(name) );
  }
  CHECK( !format_from_name( "" ).has_value() );
  CHECK( format_from_name( "spc" ) == Format::Spc );
  CHECK( format_from_name( "xml" ) == Format::N42_2006 );
  CHECK( format_from_name( "n42" ) == Format::N42_2012 );

  CHECK( format_from_save_type( SaveSpectrumAsType::NumTypes ) == Format::FromOutputName );
  set<Format> formats;
  for( int i = 0; i < static_cast<int>(SaveSpectrumAsType::NumTypes); ++i )
    formats.insert( format_from_save_type( static_cast<SaveSpectrumAsType>(i) ) );
  CHECK( formats.size() == static_cast<size_t>(SaveSpectrumAsType::NumTypes) );
  CHECK( formats.count( Format::FromOutputName ) == 0 );
  CHECK( format_from_save_type( SaveSpectrumAsType::N42_2006 ) == Format::N42_2006 );
  CHECK( format_from_save_type( SaveSpectrumAsType::SpcAscii ) == Format::SpcAscii );

  for( const string &name : instrument_model_names() )
    CHECK( instrument_model_from_name( name ).has_value() );
}//TEST_CASE( "Command line: values" )


TEST_CASE( "Command line: INI file" )
{
  const TempDir dir;
  const string ini = dir.path( "options.ini" );
  write_text( ini, "# A comment\r\n\r\nformat = pcf  # another comment\r\nforce=true\nrename-det=A=B\nrebin-factor=2\n" );

  Options options = parse_command_line( { "--ini", ini, "in", "out" } ).options;
  CHECK( options.output.format == Format::Pcf );
  CHECK( options.output.overwrite );
  CHECK( options.transform.num_channels_to_combine == 2 );

  // Command line takes precedence, except options that can be given multiple times are added to
  options = parse_command_line( { "--ini", ini, "--format=csv", "--force=0", "--rename-det=C=D", "in", "out" } ).options;
  CHECK( options.output.format == Format::Csv );
  CHECK( !options.output.overwrite );
  CHECK( options.transform.num_channels_to_combine == 2 );
  CHECK( options.transform.rename_detectors == vector<pair<string,string>>{ {"C","D"}, {"A","B"} } );

  // Input files are not added to, when given on the command line
  write_text( ini, "input=x\ninput=y\noutput=z\n" );
  CHECK( input_paths( parse_command_line( { "--ini", ini } ).options ) == vector<string>{"x","y"} );
  CHECK( input_paths( parse_command_line( { "--ini", ini, "-i", "a" } ).options ) == vector<string>{"a"} );

  for( const string bad : { "formatt=pcf\n", "force\n", "force=maybe\n", "format=pcf\nformat=csv\n", "form=pcf\n" } )
  {
    CAPTURE( bad );
    write_text( ini, bad );
    CHECK( parse_error( { "--ini", ini, "in", "out" } ) == ExitCode::BadIniOrHtmlOption );
  }

  // Same exit code as if given on the command line
  write_text( ini, "rename-det=zzz\n" );
  CHECK( parse_error( { "--ini", ini, "in", "out" } ) == ExitCode::BadDetectorOption );

  write_text( ini, "force=\nini=other.ini\n" );
  CHECK( parse_command_line( { "--ini", ini, "in", "out" } ).options.output.overwrite );

  write_text( ini, "help=1\n" );
  CHECK( parse_command_line( { "--ini", ini, "in", "out" } ).action == CommandLine::Action::ShowHelp );
}//TEST_CASE( "Command line: INI file" )


TEST_CASE( "Command line: defaults" )
{
  Options defaults;
  defaults.output.format = Format::Csv;
  defaults.output.d3_resource_directory = "some_dir";
  defaults.output.combine = Combine::InputOrder;
  defaults.transform.sum_all = true;

  Options options = parse_command_line( { "in1", "in2" }, defaults ).options;
  CHECK( options.output.format == Format::Csv );
  CHECK( options.output.d3_resource_directory == "some_dir" );
  CHECK( options.output.combine == Combine::InputOrder );
  CHECK( options.transform.sum_all );
  CHECK( options.input.files.size() == 2 ); //since combining, last one isnt taken as the output

  options = parse_command_line( { "-f", "pcf", "--sum-all-spectra=0", "--combine-input-files-sort=time", "in1", "in2" }, defaults ).options;
  CHECK( options.output.format == Format::Pcf );
  CHECK( options.output.combine == Combine::TimeOrder );
  CHECK( !options.transform.sum_all );

  // Be able to turn off defaults
  defaults.transform.remove_source_types = { SourceType::Background, SourceType::Unknown };
  options = parse_command_line( { "--combine-input-files=0", "--no-background-spec=0", "in", "out" }, defaults ).options;
  CHECK( options.output.combine == Combine::No );
  CHECK( options.output.path == "out" );
  CHECK( options.transform.remove_source_types == set<SourceType>{ SourceType::Unknown } );
}//TEST_CASE( "Command line: defaults" )


TEST_CASE( "Command line: numbers do not depend on locale" )
{
  struct CommaDecimal : public numpunct<char>
  {
    char do_decimal_point() const override { return ','; }
    char do_thousands_sep() const override { return '.'; }
    string do_grouping() const override { return "\3"; }
  };

  const locale original = locale::global( locale( locale::classic(), new CommaDecimal() ) );
  const Options options = parse_command_line( { "--linearize-lower-energy=1.5", "--linearize-upper-energy=3000.25",
                                                "--rebin-factor=3", "in", "out" } ).options;
  locale::global( original );

  REQUIRE( options.transform.linearize_energy_range.has_value() );
  CHECK( options.transform.linearize_energy_range->first == 1.5f );
  CHECK( options.transform.linearize_energy_range->second == 3000.25f );
  CHECK( options.transform.num_channels_to_combine == 4 );
}//TEST_CASE( "Command line: numbers do not depend on locale" )


TEST_CASE( "Command line: help, about, and version" )
{
  CHECK( run( { "--version" } ).out == "the version\n" );
  CHECK( run( { "-a" } ).out == "the about\n" );

  const Run help = run( { "-h", "in", "out" } );
  CHECK( help.code == 0 );
  CHECK( help.err.empty() );
  for( const char *name : { "--input", "--format", "--sum-all-spectra", "--rename-det", "--CALp-file" } )
    CHECK( contains( help.out, name ) );

  vector<string> lines;
  split( lines, help.out, "\n" );
  for( const string &line : lines )
  {
    if( !contains( line, "cambio " ) ) //examples are not wrapped
      CHECK_MESSAGE( line.size() <= 100, line );
  }

  const Run no_input = run( {} );
  CHECK( no_input.code == 2 );
  CHECK( contains( no_input.out, "--format" ) );
}//TEST_CASE( "Command line: help, about, and version" )


TEST_CASE( "Filtering" )
{
  TransformOptions options;
  options.remove_source_types = { SourceType::Background };
  SpecFile spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.num_measurements() == 4 );
  for( const auto &m : spec.measurements() )
    CHECK( m->source_type() == SourceType::Foreground );

  options = TransformOptions();
  options.exclude_detectors = { "VD1", "not a detector" };
  spec = make_multi();
  size_t num_warnings = 0;
  apply_transforms( spec, options, "", [&]( MessageLevel level, const string & ){
    num_warnings += (level == MessageLevel::Warning);
  } );
  CHECK( num_warnings == 1 );
  CHECK( spec.detector_names() == vector<string>{"VD2"} );
  CHECK( spec.num_measurements() == 3 );

  options = TransformOptions();
  options.include_detectors = { "VD1" };
  spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.detector_names() == vector<string>{"VD1"} );

  // If nothing is left
  options.include_detectors = { "vd1" }; //is case-sensitive
  spec = make_multi();
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );

  options = TransformOptions();
  options.remove_source_types = { SourceType::Background, SourceType::Foreground };
  spec = make_multi();
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );

  // A lone spectrum, of unknown type, is taken to be foreground
  options.remove_source_types = { SourceType::Unknown, SourceType::Background };
  spec = make_file( { make_meas( 1, "A", SourceType::Unknown, 1.0f ) } );
  apply_transforms( spec, options );
  CHECK( spec.num_measurements() == 1 );

  options.remove_source_types = { SourceType::Foreground };
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );

  // But if there are multiple samples, unknown means unknown
  options.remove_source_types = { SourceType::Unknown };
  spec = make_file( { make_meas( 1, "A", SourceType::Unknown, 1.0f ), make_meas( 2, "A", SourceType::Foreground, 2.0f ) } );
  apply_transforms( spec, options );
  REQUIRE( spec.num_measurements() == 1 );
  CHECK( spec.measurements()[0]->source_type() == SourceType::Foreground );
}//TEST_CASE( "Filtering" )


TEST_CASE( "Changing data gives a new UUID" )
{
  TransformOptions filter, sum;
  filter.remove_source_types = { SourceType::Background };
  sum.sum_all = true;
  for( const TransformOptions &options : { filter, sum } )
  {
    SpecFile spec = make_multi();
    spec.set_uuid( "original" );
    apply_transforms( spec, options );
    CHECK( spec.uuid() != "original" );
  }

  SpecFile spec = make_multi();
  spec.set_uuid( "original" );
  apply_transforms( spec, TransformOptions() );
  CHECK( spec.uuid() == "original" );
}//TEST_CASE( "Changing data gives a new UUID" )


TEST_CASE( "Derived data" )
{
  const TempDir dir;
  const string input = dir.path( "derived.n42" );
  write_text( input, derived_n42() );
  REQUIRE( load( input ).num_measurements() == 2 );

  CHECK( run( { "--derived-only", input, dir.path( "derived.pcf" ) } ).code == 0 );
  SpecFile spec = load( dir.path( "derived.pcf" ) );
  REQUIRE( spec.num_measurements() == 1 );
  CHECK( spec.measurements()[0]->gamma_channel_content(5) == 3.0f );

  CHECK( run( { "--no-derived", input, dir.path( "raw.pcf" ) } ).code == 0 );
  spec = load( dir.path( "raw.pcf" ) );
  REQUIRE( spec.num_measurements() == 1 );
  CHECK( spec.measurements()[0]->gamma_channel_content(5) == 5.0f );

  CHECK( run( { "--no-derived", "--derived-only", input, dir.path( "both.pcf" ) } ).code == 40 );
}//TEST_CASE( "Derived data" )


TEST_CASE( "Energy calibration variants" )
{
  auto variants_after = []( const vector<string> &variants, const bool keep_all ) -> set<string> {
    vector<shared_ptr<Measurement>> meass;
    for( const string &variant : variants )
      meass.push_back( make_meas( 1, "Aa1_intercal_" + variant, SourceType::Foreground, 1.0f ) );
    SpecFile spec = make_file( meass );
    REQUIRE( spec.energy_cal_variants().size() == variants.size() );

    TransformOptions options;
    options.keep_all_energy_cal_variants = keep_all;
    apply_transforms( spec, options );

    set<string> answer;
    for( const auto &m : spec.measurements() )
    {
      const string &name = m->detector_name();
      const size_t pos = name.find( "_intercal_" );
      answer.insert( (pos == string::npos) ? name : name.substr( pos + 10 ) );
    }
    return answer;
  };//variants_after lambda

  // When only a single variant is kept, it gets removed from the detector name
  CHECK( variants_after( { "CmpEnCal", "LinEnCal" }, false ).size() == 1 );
  CHECK( variants_after( { "CmpEnCal", "LinEnCal" }, true ).size() == 2 );
  CHECK( variants_after( { "2.5MeV", "9MeV" }, false ).size() == 1 );
  CHECK( variants_after( { "First", "Second" }, false ).size() == 2 ); //no way to choose

  // Check the correct one is kept, by giving each different counts
  auto counts_kept = []( const string &variant_1, const string &variant_2 ) -> int {
    SpecFile spec = make_file( { make_meas( 1, "Aa1_intercal_" + variant_1, SourceType::Foreground, 1.0f ),
                                 make_meas( 1, "Aa1_intercal_" + variant_2, SourceType::Foreground, 2.0f ) } );
    apply_transforms( spec, TransformOptions() );
    REQUIRE( spec.num_measurements() == 1 );
    return static_cast<int>( spec.measurements()[0]->gamma_channel_content(5) );
  };//counts_kept lambda

  CHECK( counts_kept( "CmpEnCal", "LinEnCal" ) == 2 );
  CHECK( counts_kept( "LinEnCal", "ZEnCal" ) == 1 );
  CHECK( counts_kept( "2.5MeV", "9MeV" ) == 2 );
  CHECK( counts_kept( "12MeV", "2.5MeV" ) == 1 );
}//TEST_CASE( "Energy calibration variants" )


TEST_CASE( "Detector names" )
{
  TransformOptions options;
  options.normalize_detector_names = true;
  SpecFile spec = make_file( {
    make_meas( 1, "VD1", SourceType::Foreground, 1.0f ), make_meas( 1, "VD2", SourceType::Foreground, 1.0f ),
    make_meas( 1, "VD3", SourceType::Foreground, 1.0f ), make_meas( 1, "Ba1", SourceType::Foreground, 1.0f )
  } );
  apply_transforms( spec, options );
  vector<string> names = spec.detector_names();
  CHECK( set<string>( begin(names), end(names) ) == set<string>{ "Aa1 VD1", "Ab1 VD2", "Bb1 VD3", "Ba1" } );

  // Renamed detectors should be left alone
  options.rename_detectors = { {"VD1", "Left"} };
  spec = make_multi();
  apply_transforms( spec, options );
  names = spec.detector_names();
  CHECK( set<string>( begin(names), end(names) ) == set<string>{ "Left", "Aa1 VD2" } );

  // Some existing names imply which N42 name to use, and neutron detectors go with their gamma detector
  auto neutron = []( const string &name ){
    auto m = make_shared<Measurement>();
    m->set_neutron_counts( {5.0f}, 10.0f );
    m->set_sample_number( 1 );
    m->set_detector_name( name );
    return m;
  };//neutron lambda

  options = TransformOptions();
  options.normalize_detector_names = true;
  spec = make_file( {
    make_meas( 1, "A2", SourceType::Foreground, 1.0f ), make_meas( 1, "B1", SourceType::Foreground, 1.0f ),
    make_meas( 1, "DetectorInfoPan1DetG3", SourceType::Foreground, 1.0f ), neutron( "B1N" ), neutron( "Other" )
  } );
  apply_transforms( spec, options );
  names = spec.detector_names();
  CHECK( set<string>( begin(names), end(names) )
         == set<string>{ "Aa2 A2", "Ba1 B1", "Aa3 DetectorInfoPan1DetG3", "Ba1N B1", "Other" } );
}//TEST_CASE( "Detector names" )


TEST_CASE( "Assigning many N42 names" )
{
  // Which columns, panels, and MCAs are used depends on how many detectors there are
  auto prefixes = []( const int num_detectors ) -> set<string> {
    vector<shared_ptr<Measurement>> meass;
    for( int i = 0; i < num_detectors; ++i )
      meass.push_back( make_meas( 1, "Det" + to_string(100 + i), SourceType::Foreground, 1.0f ) );
    SpecFile spec = make_file( meass );
    TransformOptions options;
    options.normalize_detector_names = true;
    apply_transforms( spec, options );

    set<string> answer;
    for( const string &name : spec.detector_names() )
    {
      CHECK( name.find( " Det1" ) == 3 );
      answer.insert( name.substr( 0, 3 ) );
    }
    CHECK( answer.size() == static_cast<size_t>(num_detectors) );
    return answer;
  };//prefixes lambda

  CHECK( prefixes( 8 ) == set<string>{ "Aa1", "Ab1", "Ac1", "Ad1", "Ba1", "Bb1", "Bc1", "Bd1" } );
  CHECK( prefixes( 9 ).count( "Ae1" ) == 1 );
  CHECK( prefixes( 16 ).count( "Bh1" ) == 1 );
  CHECK( prefixes( 16 ).count( "Ca1" ) == 0 );
  CHECK( prefixes( 17 ).count( "Da1" ) == 1 );
  CHECK( prefixes( 32 ).count( "Dh1" ) == 1 );
  CHECK( prefixes( 33 ).count( "Aa2" ) == 1 );

  // The record made by summing also gets a N42 name
  TransformOptions options;
  options.normalize_detector_names = true;
  options.sum_all = true;
  SpecFile spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.detector_names() == vector<string>{ "Aa1 Summed" } );
}//TEST_CASE( "Assigning many N42 names" )


TEST_CASE( "Renaming detectors" )
{
  // Returns the count in each detectors first sample (i.e., 11 for what was "VD1", and 12 for "VD2")
  auto renamed = []( const vector<pair<string,string>> &renames, size_t expected_warnings ) -> map<string,int> {
    TransformOptions options;
    options.rename_detectors = renames;
    SpecFile spec = make_multi();
    size_t num_warnings = 0;
    apply_transforms( spec, options, "", [&]( MessageLevel, const string & ){ ++num_warnings; } );
    CHECK( num_warnings == expected_warnings );
    CHECK( spec.num_measurements() == 6 );

    map<string,int> answer;
    for( const string &name : spec.detector_names() )
      answer[name] = static_cast<int>( spec.measurement( 1, name )->gamma_channel_content(5) );
    return answer;
  };//renamed lambda

  typedef map<string,int> Names;
  CHECK( renamed( { {"VD1","A"} }, 0 ) == Names{ {"A",11}, {"VD2",12} } );

  // Order shouldnt matter, including for swapping names
  CHECK( renamed( { {"VD2","VD1"}, {"VD1","C"} }, 0 ) == Names{ {"VD1",12}, {"C",11} } );
  CHECK( renamed( { {"VD1","C"}, {"VD2","VD1"} }, 0 ) == Names{ {"VD1",12}, {"C",11} } );
  CHECK( renamed( { {"VD1","VD2"}, {"VD2","VD1"} }, 0 ) == Names{ {"VD1",12}, {"VD2",11} } );

  // Not a detector, name already used, both given the same name, a conflict caused by another conflict
  CHECK( renamed( { {"nope","C"} }, 1 ) == Names{ {"VD1",11}, {"VD2",12} } );
  CHECK( renamed( { {"VD1","VD2"} }, 1 ) == Names{ {"VD1",11}, {"VD2",12} } );
  CHECK( renamed( { {"VD1","C"}, {"VD2","C"} }, 1 ) == Names{ {"C",11}, {"VD2",12} } );
  CHECK( renamed( { {"VD1","C"}, {"VD1","D"} }, 1 ) == Names{ {"C",11}, {"VD2",12} } );

  // The record made by summing can be renamed as well
  TransformOptions options;
  options.sum_all = true;
  options.rename_detectors = { {"Summed","Total"}, {"VD1","A"} };
  SpecFile spec = make_multi();
  size_t num_warnings = 0;
  apply_transforms( spec, options, "", [&]( MessageLevel, const string & ){ ++num_warnings; } );
  CHECK( spec.detector_names() == vector<string>{ "Total" } );
  CHECK( num_warnings == 0 );
}//TEST_CASE( "Renaming detectors" )


TEST_CASE( "Summing, and rebinning" )
{
  TransformOptions options;
  options.sum_all = true;
  SpecFile spec = make_multi();
  apply_transforms( spec, options );
  REQUIRE( spec.num_measurements() == 1 );
  CHECK( spec.measurements()[0]->gamma_channel_content(10) == doctest::Approx( 11 + 12 + 21 + 22 + 31 + 32 ) );
  CHECK( spec.measurements()[0]->neutron_counts_sum() == doctest::Approx( 12 ) );

  options = TransformOptions();
  options.num_channels_to_combine = 4;
  spec = make_multi();
  apply_transforms( spec, options );
  for( const auto &m : spec.measurements() )
  {
    CHECK( m->num_gamma_channels() == 16 );
    CHECK( m->gamma_count_sum() == doctest::Approx( 64*m->gamma_channel_content(0)/4 ) );
  }

  // No change for zero or one, or if 64 channels cant be evenly divided
  for( const size_t num_to_combine : { 0, 1, 5, 128, 2147483647 } )
  {
    options.num_channels_to_combine = num_to_combine;
    spec = make_multi();
    apply_transforms( spec, options );
    CHECK( spec.measurements()[0]->num_gamma_channels() == 64 );
  }

  options = TransformOptions();
  options.linearize_energy_range = make_pair( 0.0f, 1280.0f );
  spec = make_multi();
  apply_transforms( spec, options );
  for( const auto &m : spec.measurements() )
  {
    CHECK( m->num_gamma_channels() == 64 );
    CHECK( m->gamma_energy_max() == doctest::Approx( 1280.0 ) );
    CHECK( m->gamma_channel_content(5) == doctest::Approx( 2.0*(10*m->sample_number() + (m->detector_name() == "VD1" ? 1 : 2)) ) );
  }

  // Detectors with different numbers of channels keep their number of channels
  auto more_channels = make_meas( 1, "B", SourceType::Foreground, 1.0f );
  auto cal = make_shared<EnergyCalibration>();
  cal->set_polynomial( 128, {0.0f, 10.0f}, {} );
  more_channels->set_gamma_counts( make_shared<vector<float>>( 128, 1.0f ), 9.0f, 10.0f );
  more_channels->set_energy_calibration( cal );
  spec = make_file( { make_meas( 1, "A", SourceType::Foreground, 1.0f ), more_channels } );
  apply_transforms( spec, options );
  CHECK( spec.measurement( 1, "A" )->num_gamma_channels() == 64 );
  CHECK( spec.measurement( 1, "B" )->num_gamma_channels() == 128 );
  CHECK( spec.measurement( 1, "A" )->gamma_energy_max() == doctest::Approx( 1280.0 ) );
  CHECK( spec.measurement( 1, "B" )->gamma_energy_max() == doctest::Approx( 1280.0 ) );

  options.linearize_energy_range = make_pair( 100.0f, 50.0f );
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );
}//TEST_CASE( "Summing, and rebinning" )


TEST_CASE( "CALp file is applied before summing" )
{
  const TempDir dir;
  const string calp = dir.path( "input.CALp" );
  {
    ofstream output( calp.c_str(), ios::out | ios::binary );
    for( int det = 1; det <= 2; ++det )
    {
      auto cal = make_shared<EnergyCalibration>();
      cal->set_polynomial( 64, {0.0f, 20.0f}, {} );
      REQUIRE( write_CALp_file( output, cal, "VD" + to_string(det) ) );
    }
  }

  TransformOptions options;
  options.calp_file = calp;
  SpecFile spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.num_measurements() == 6 );
  CHECK( spec.measurements()[0]->gamma_energy_max() == doctest::Approx( 1280.0 ) );

  // The CALp file has names of the individual detectors, so couldnt be applied after summing
  options.sum_all = true;
  spec = make_multi();
  apply_transforms( spec, options );
  REQUIRE( spec.num_measurements() == 1 );
  CHECK( spec.measurements()[0]->gamma_energy_max() == doctest::Approx( 1280.0 ) );

  // Uses the new names of detectors
  options.rename_detectors = { {"VD1", "Other"} };
  spec = make_multi();
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );

  options.calp_file = dir.path( "doesnt_exist.CALp" );
  CHECK_THROWS_AS( apply_transforms( spec, options ), ConvertError );
}//TEST_CASE( "CALp file is applied before summing" )


TEST_CASE( "Setting model" )
{
  // Setting to a model that has a neutron detector used to zero-out the neutron counts of a record
  TransformOptions options;
  for( const InstrumentModel model : { InstrumentModel::DetectiveEX, InstrumentModel::DetectiveEX100 } )
  {
    options.instrument_model = model;
    SpecFile spec = make_multi();
    apply_transforms( spec, options );
    CHECK( spec.num_measurements() == 6 );
    for( const auto &m : spec.measurements() )
      CHECK( m->neutron_counts_sum() == doctest::Approx( m->sample_number() ) );
    CHECK( spec.manufacturer() == "ORTEC" );

    // Records without neutrons become having had zero counts
    spec = make_file( { make_meas( 1, "A", SourceType::Foreground, 1.0f ) } );
    apply_transforms( spec, options );
    CHECK( spec.measurements()[0]->contained_neutron() );
    CHECK( spec.measurements()[0]->neutron_counts_sum() == 0.0 );
  }

  for( const InstrumentModel model : { InstrumentModel::DetectiveDX, InstrumentModel::DetectiveDX100 } )
  {
    options.instrument_model = model;
    SpecFile spec = make_multi();
    apply_transforms( spec, options );
    for( const auto &m : spec.measurements() )
      CHECK( !m->contained_neutron() );
  }

  options = TransformOptions();
  options.serial_number = "SN 123";
  SpecFile spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.instrument_id() == "SN 123" );

  options.instrument_model = InstrumentModel::DetectiveEX; //also sets the serial number
  spec = make_multi();
  apply_transforms( spec, options );
  CHECK( spec.instrument_id() == "SN 123" );

  // The identiFINDER names depend on having a neutron detector
  auto model_name = []( const InstrumentModel model, const float neutrons ) -> string {
    TransformOptions opts;
    opts.instrument_model = model;
    SpecFile s = make_file( { make_meas( 1, "A", SourceType::Foreground, 1.0f, neutrons ) } );
    apply_transforms( s, opts );
    return s.instrument_model();
  };//model_name lambda
  CHECK( model_name( InstrumentModel::IdentiFinderNG, 1.0f ) == "identiFINDER 2 NGH" );
  CHECK( model_name( InstrumentModel::IdentiFinderNG, -1.0f ) == "identiFINDER 2 NG" );
  CHECK( model_name( InstrumentModel::IdentiFinderLaBr3, 1.0f ) == "identiFINDER 2 LGH" );
  CHECK( model_name( InstrumentModel::IdentiFinderLaBr3, -1.0f ) == "identiFINDER 2 LG" );

  // The model also determines the variant of some formats
  const TempDir dir;
  const string input = write_single( dir, "input.n42", 100.0f );
  auto written = [&]( const string &format, const string &model ) -> vector<char> {
    const string path = dir.path( format + "_" + model );
    vector<string> args{ "--force", "-f", format, "-i", input, "-o", path };
    if( !model.empty() )
      args.push_back( "--set-model=" + model );
    REQUIRE( run( args ).code == 0 );
    vector<char> data;
    load_file_data( (path + "." + (contains( format, "spc" ) ? "spc" : "dat")).c_str(), data );
    return data;
  };//written lambda

  CHECK( written( "spc", "" ) == written( "intspc", "" ) );
  CHECK( written( "spc", "DetectiveEX" ) == written( "intspc", "DetectiveEX" ) );
  CHECK( written( "spc", "" ) != written( "asciispc", "" ) );
  for( const string model : { "identiFINDER1", "identiFINDERNG", "identiFINDERLaBr3" } )
    CHECK( written( "spc", model ) == written( "asciispc", model ) );
  CHECK( written( "dat", "" ) == written( "gr135", "" ) );
  CHECK( written( "dat", "GR135" ) == written( "gr135", "GR135" ) );
  CHECK( written( "dat", "GR130" ) == written( "gr130", "GR130" ) );
  CHECK( written( "dat", "GR130" ) != written( "gr135", "GR130" ) );
}//TEST_CASE( "Setting model" )


TEST_CASE( "Writing each format" )
{
  const TempDir dir;
  const string input = write_single( dir, "input.n42", 100.0f );

  const map<string,string> extensions{
    { "2006n42", "n42" }, { "2012n42", "n42" }, { "asciispc", "spc" }, { "calp", "CALp" }, { "css", "html" },
    { "fltspc", "spc" }, { "gr130", "dat" }, { "gr135", "dat" }, { "intspc", "spc" }, { "js", "html" }, { "xml", "n42" }
  };
  const set<string> not_spectra{ "calp", "css", "html", "js", "json", "gr130", "gr135", "dat" };

  for( const string &name : format_names() )
  {
    CAPTURE( name );
    const auto pos = extensions.find( name );
    const string expected = dir.path( "out_" + name + "." + ((pos == end(extensions)) ? name : pos->second) );

    const Run result = run( { "-f", name, "-i", input, "-o", dir.path( "out_" + name ) } );
    CHECK_MESSAGE( result.code == 0, result.err );
    CHECK( contains( result.out, expected.c_str() ) );
    REQUIRE( is_file( expected ) );
    CHECK( file_size( expected ) > 10 );

    if( !not_spectra.count( name ) )
    {
      const SpecFile spec = load( expected );
      REQUIRE( spec.num_measurements() == 1 );
      // Not checking the sum, since the first and last channels arent used when reading CHN files
      CHECK( spec.measurements()[0]->num_gamma_channels() == 64 );
      CHECK( spec.measurements()[0]->gamma_channel_content(30) == doctest::Approx( 100.0 ).epsilon( 0.001 ) );
    }
  }//for( const string &name : format_names() )

  // Guess format from the output name
  CHECK( run( { input, dir.path( "guess.csv" ) } ).code == 0 );
  CHECK( is_file( dir.path( "guess.csv" ) ) );
  CHECK( run( { input, dir.path( "guess.zzz" ) } ).code == 4 );
  CHECK( run( { input, dir.path( "guess" ) } ).code == 4 );
  CHECK( run( { input, dir.path( ".pcf" ) } ).code == 0 );
  CHECK( is_file( dir.path( ".pcf.pcf" ) ) );

#if( SpecUtils_ENABLE_D3_CHART )
  for( const string content : { "all", "json", "css", "js", "d3" } )
  {
    CAPTURE( content );
    const Run result = run( { "--html-output", content, "-i", input, "-o", dir.path( "chart_" + content + ".html" ) } );
    CHECK_MESSAGE( result.code == 0, result.err );
  }

  CHECK( read_text( dir.path( "chart_all.html" ) ).find( "<!DOCTYPE html>" ) == 0 );
  CHECK( read_text( dir.path( "chart_json.html.json" ) ).find( "[" ) == 0 );
  CHECK( read_text( dir.path( "out_json.json" ) ).find( "[" ) == 0 );
#endif

#if( SpecUtils_INJA_TEMPLATES )
  // The template option should be enough to specify the format
  write_text( dir.path( "my.tmplt.TXT" ), "Num={{ length(measurements) }}" );
  CHECK( run( { "--template-file", dir.path( "my.tmplt.TXT" ), "-i", input, "-o", dir.path( "templated" ) } ).code == 0 );
  CHECK( is_file( dir.path( "templated.txt" ) ) );
  const Run no_template = run( { "--template-file", dir.path( "nope.tmplt" ), "-i", input, "-o", dir.path( "templated_2" ) } );
  CHECK( no_template.code == 8 );
  CHECK( contains( no_template.err, "nope.tmplt" ) );
#endif

#if( SpecUtils_ENABLE_URI_SPECTRA )
  CHECK( run( { "--num-uri=0", "-f", "uri", "-i", input, "-o", dir.path( "u0" ) } ).code == 19 );
  CHECK( run( { "--num-uri=2", "-f", "pcf", "-i", input, "-o", dir.path( "u1" ) } ).code == 18 );
  CHECK( run( { "--num-uri=2", "-f", "uri", "-i", write_multi( dir ), "-o", dir.path( "u2" ) } ).code == 8 );
  CHECK( run( { "--uri-option=NoDeflate", "-f", "pcf", "-i", input, "-o", dir.path( "u3" ) } ).code == 17 );
  CHECK( run( { "--uri-option=UseUrlSafeBase64", "--uri-option=NoBaseXEncoding", "-f", "uri", "-i", input,
                "-o", dir.path( "u4" ) } ).code == 20 );
  CHECK( dir.files().count( "u2.uri" ) == 0 );

  const map<string,uint8_t> uri_options{
    { "NoDeflate", EncodeOptions::NoDeflate }, { "NoBaseXEncoding", EncodeOptions::NoBaseXEncoding },
    { "CsvChannelData", EncodeOptions::CsvChannelData }, { "NoZeroCompressCounts", EncodeOptions::NoZeroCompressCounts },
    { "UseUrlSafeBase64", EncodeOptions::UseUrlSafeBase64 }, { "AsMailToUri", EncodeOptions::AsMailToUri }
  };
  for( const auto &name_value : uri_options )
  {
    CAPTURE( name_value.first );
    stringstream expected;
    REQUIRE( load( input ).write_uri( expected, 1, name_value.second ) );
    const string output = dir.path( "uri_" + name_value.first + ".uri" );
    CHECK( run( { "--uri-option", name_value.first, "-i", input, "-o", output } ).code == 0 );
    CHECK( read_text( output ) == expected.str() );
  }//for( const auto &name_value : uri_options )
#endif
}//TEST_CASE( "Writing each format" )


TEST_CASE( "Writing CALp files" )
{
  const TempDir dir;
  const string single = write_single( dir, "single.n42", 100.0f );
  const string multi = write_multi( dir );

  // Only has detector names when it isnt obvious
  CHECK( run( { single, dir.path( "single.CALp" ) } ).code == 0 );
  CHECK( !contains( read_text( dir.path( "single.CALp" ) ), "Aa1" ) );
  CHECK( run( { multi, dir.path( "multi.CALp" ) } ).code == 0 );
  CHECK( contains( read_text( dir.path( "multi.CALp" ) ), "VD1" ) );
  CHECK( contains( read_text( dir.path( "multi.CALp" ) ), "VD2" ) );

  CHECK( run( { "--CALp-file", dir.path( "single.CALp" ), single, dir.path( "a.CALp" ) } ).code == 37 );
  CHECK( run( { "-f", "calp", "-i", single, "-i", multi, "-o", dir.path() } ).code == 38 );
  CHECK( run( { "--combine-input-files", "-i", single, "-o", dir.path( "b.CALp" ) } ).code == 39 );

  // If the CALp file cant be applied, we stop, since it wont be right for the rest of the files either
  write_text( dir.path( "bad.CALp" ), "not a CALp file" );
  const string out_dir = dir.make_directory( "out" );
  CHECK( run( { "--CALp-file", dir.path( "bad.CALp" ), "-f", "pcf", single, multi, out_dir } ).code == 32 );
  CHECK( recursive_ls( out_dir ).empty() );
  CHECK( run( { "--CALp-file", dir.path( "nope.CALp" ), "-f", "pcf", single, multi, out_dir } ).code == 31 );
}//TEST_CASE( "Writing CALp files" )


TEST_CASE( "Failing to write leaves files alone" )
{
  // A file with only neutrons doesnt have an energy calibration to write
  const TempDir dir;
  vector<shared_ptr<Measurement>> neutrons;
  for( int sample = 1; sample <= 2; ++sample )
  {
    auto m = make_shared<Measurement>();
    m->set_neutron_counts( {5.0f}, 10.0f );
    m->set_sample_number( sample );
    m->set_detector_name( "N" );
    neutrons.push_back( m );
  }
  const string input = dir.path( "neutron.n42" );
  make_file( neutrons ).write_to_file( input, SaveSpectrumAsType::N42_2012 );

  const string output = dir.path( "output.CALp" );
  CHECK( run( { input, output } ).code == 8 );
  CHECK( !is_file( output ) );

  write_text( output, "important" );
  CHECK( run( { "--force", input, output } ).code == 8 );
  CHECK( read_text( output ) == "important" );

#if( SpecUtils_ENABLE_URI_SPECTRA )
  CHECK( run( { input, dir.path( "output.uri" ) } ).code == 8 );
  CHECK( !is_file( dir.path( "output.uri" ) ) );

  // Only so many spectra can go in a URI
  vector<shared_ptr<Measurement>> many;
  for( int sample = 1; sample <= 10; ++sample )
    many.push_back( make_meas( sample, "Aa1", SourceType::Foreground, 1.0f ) );
  make_file( many ).write_to_file( dir.path( "many.n42" ), SaveSpectrumAsType::N42_2012 );
  CHECK( run( { dir.path( "many.n42" ), dir.path( "many.uri" ) } ).code == 8 );
  CHECK( !is_file( dir.path( "many.uri" ) ) );
#endif

#ifndef _WIN32
  // Running out of space part way through writing should not leave behind a partial file
  rlimit original;
  REQUIRE( getrlimit( RLIMIT_FSIZE, &original ) == 0 );
  rlimit limited = original;
  limited.rlim_cur = 1000;
  const auto original_handler = signal( SIGXFSZ, SIG_IGN );
  const string big_input = write_multi( dir, "big.n42" );
  REQUIRE( setrlimit( RLIMIT_FSIZE, &limited ) == 0 );
  const int limited_code = run( { big_input, dir.path( "too_big.pcf" ) } ).code;
  REQUIRE( setrlimit( RLIMIT_FSIZE, &original ) == 0 );
  signal( SIGXFSZ, original_handler );
  CHECK( limited_code == 8 );
  CHECK( !is_file( dir.path( "too_big.pcf" ) ) );
#endif

  // There isnt anything that can be summed, so nothing would be left to write
  CHECK( run( { "--sum-samples-per-det", input, dir.path( "sum.n42" ) } ).code == 8 );
  CHECK( !is_file( dir.path( "sum.n42" ) ) );
}//TEST_CASE( "Failing to write leaves files alone" )


TEST_CASE( "Formats that hold a single spectrum" )
{
  const TempDir dir;
  const string input = write_multi( dir );

  Run result = run( { "-f", "chn", "-i", input, "-o", dir.path( "each" ) } );
  CHECK( result.code == 0 );
  for( int i = 0; i < 6; ++i )
    CHECK( is_file( dir.path( "each_000" + to_string(i) + ".chn" ) ) );
  CHECK( !is_file( dir.path( "each_0006.chn" ) ) );

  CHECK( run( { "-f", "chn", "--combine-multi", "-i", input, "-o", dir.path( "sum" ) } ).code == 0 );
  const SpecFile sum = load( dir.path( "sum.chn" ) );
  REQUIRE( sum.num_measurements() == 1 );
  CHECK( sum.measurements()[0]->gamma_channel_content(30) == doctest::Approx( 11 + 12 + 21 + 22 + 31 + 32 ) );

  CHECK( run( { "--sum-det-per-sample", "-i", input, "-o", dir.path( "samples.n42" ) } ).code == 0 );
  CHECK( load( dir.path( "samples.n42" ) ).num_measurements() == 3 );

  CHECK( run( { "--sum-samples-per-det", "-i", input, "-o", dir.path( "dets.n42" ) } ).code == 0 );
  const SpecFile dets = load( dir.path( "dets.n42" ) );
  REQUIRE( dets.num_measurements() == 2 );
  CHECK( dets.detector_names() == vector<string>{ "VD1", "VD2" } );

  CHECK( run( { "--sum-samples-per-det", "--sum-det-per-sample", "-i", input, "-o", dir.path( "both.n42" ) } ).code == 36 );

  // When summing detectors, the title is kept if they all agree, or if they are all background
  SpecFile titled = make_multi();
  for( const auto &m : titled.measurements() )
    titled.set_title( (m->sample_number() == 2) ? string("Same") : ("Det " + m->detector_name()), m );
  titled.write_to_file( dir.path( "titled.n42" ), SaveSpectrumAsType::N42_2012 );
  CHECK( run( { "--sum-det-per-sample", dir.path( "titled.n42" ), dir.path( "titles.n42" ) } ).code == 0 );
  const SpecFile titles = load( dir.path( "titles.n42" ) );
  REQUIRE( titles.num_measurements() == 3 );
  CHECK( contains( titles.measurements()[0]->title(), "Background" ) );
  CHECK( contains( titles.measurements()[1]->title(), "Same" ) );
  CHECK( !contains( titles.measurements()[2]->title(), "Det" ) );

  // For search/portal data, not being occupied also means background
  vector<shared_ptr<Measurement>> portal;
  for( int sample = 1; sample <= 40; ++sample )
  {
    for( const string detector : { "A", "B" } )
    {
      auto m = make_meas( sample, detector, SourceType::Foreground, 1.0f );
      m->set_gamma_counts( m->gamma_counts(), 0.1f, 0.1f );
      m->set_start_time( time_from_string("2026-10-21T12:00:00") + chrono::milliseconds(100*sample) );
      m->set_occupancy_status( (sample <= 20) ? OccupancyStatus::NotOccupied : OccupancyStatus::Occupied );
      m->set_title( "Det " + detector );
      portal.push_back( m );
    }
  }//for( int sample = 1; sample <= 40; ++sample )
  const SpecFile portal_file = make_file( portal );
  REQUIRE( portal_file.passthrough() );

  MemoryOutput output;
  Options options;
  options.input.files = { in_memory( "portal.n42", make_shared<SpecFile>( portal_file ) ) };
  options.output.format = Format::Csv;
  options.output.sum_detectors_per_sample = true;
  options.output.open_output = output.opener();
  shared_ptr<SpecFile> converted;
  options.input.files[0].open = [&](){ return converted = make_shared<SpecFile>( portal_file ); };
  CHECK( convert( options ).code == ExitCode::Success );
  REQUIRE( converted->num_measurements() == 40 );
  for( const auto &m : converted->measurements() )
    CHECK( m->title() == ((m->sample_number() <= 20) ? "Background" : "") );
}//TEST_CASE( "Formats that hold a single spectrum" )


TEST_CASE( "Existing output is not overwritten" )
{
  const TempDir dir;
  const string input = write_single( dir, "input.n42", 100.0f );
  const string output = dir.path( "output.pcf" );
  write_text( output, "important" );

  CHECK( run( { input, output } ).code == 5 );
  CHECK( file_size( output ) == 9 );
  CHECK( run( { "-f", "pcf", input, dir.path( "output" ) } ).code == 5 ); //the extension gets added
  CHECK( file_size( output ) == 9 );

  // Writing to a directory should give the same exit code
  const string out_dir = dir.make_directory( "out" );
  CHECK( run( { "-f", "pcf", input, out_dir } ).code == 0 );
  CHECK( run( { "-f", "pcf", input, out_dir } ).code == 5 );

  CHECK( run( { "--force", input, output } ).code == 0 );
  CHECK( load( output ).num_measurements() == 1 );

  // Should never write over the input, no matter how the path is written
  const string orig_contents = read_text( input );
  for( const string &path : { dir.path(), input, append_path( dir.path(), "./input.n42" ), append_path( out_dir, "../input.n42" ) } )
  {
    CAPTURE( path );
    CHECK( run( { "--force", "-f", "n42", "--set-serial-number", "changed", input, path } ).code == 5 );
    CHECK( read_text( input ) == orig_contents );
  }

  // Including when a number is added to the output name (contents are used to determine file type)
  const string numbered = write_multi( dir, "numbered_0000.chn" );
  const string numbered_contents = read_text( numbered );
  CHECK( run( { "--force", "-i", numbered, "-o", dir.path( "numbered.chn" ) } ).code == 5 );
  CHECK( read_text( numbered ) == numbered_contents );
  CHECK( !is_file( dir.path( "numbered_0001.chn" ) ) );

  // Files from a previous run shouldnt be mixed with new ones
  const string multi = write_multi( dir );
  write_text( dir.path( "multi_0002.chn" ), "old" );
  CHECK( run( { "-i", multi, "-o", dir.path( "multi.chn" ) } ).code == 5 );
  CHECK( file_size( dir.path( "multi_0002.chn" ) ) == 3 );
  CHECK( !is_file( dir.path( "multi_0003.chn" ) ) );
}//TEST_CASE( "Existing output is not overwritten" )


TEST_CASE( "Problems with some of the files" )
{
  const TempDir dir;
  const string good = write_single( dir, "good.n42", 100.0f );
  const string bad = dir.path( "bad.n42" );
  write_text( bad, "not a spectrum" );
  const string out_dir = dir.make_directory( "out" );

  CHECK( run( { "-f", "pcf", bad, good, out_dir } ).code == 7 );
  CHECK( is_file( append_path( out_dir, "good.pcf" ) ) );

  // Already existing takes precedence over not being able to parse
  CHECK( run( { "-f", "pcf", bad, good, out_dir } ).code == 5 );

  CHECK( run( { dir.path( "missing.n42" ), dir.path( "out.pcf" ) } ).code == 6 );

  CHECK( run( { "--linearize-lower-energy=100", "--linearize-upper-energy=50", good, dir.path( "l.pcf" ) } ).code == 34 );
  CHECK( run( { "--linearize-lower-energy=-100", "--linearize-upper-energy=-50", good, dir.path( "l.pcf" ) } ).code == 35 );

  // If filtering doesnt leave anything to write, it is not a success
  CHECK( run( { "--det-to-include=ZZ", good, dir.path( "none.pcf" ) } ).code == 8 );
  CHECK( run( { "--background-only", good, dir.path( "none.pcf" ) } ).code == 8 );
  CHECK( !is_file( dir.path( "none.pcf" ) ) );

  CHECK( run( { good, dir.path( "no_such_dir/out.pcf" ) } ).code == 8 );
  CHECK( run( { "-f", "pcf", good, bad, dir.path( "not_a_directory" ) } ).code == 3 );

  Options options;
  options.input.files = { good };
  options.output.path = dir.path( "from_struct.csv" );
  const Result result = convert( options );
  CHECK( result.code == ExitCode::Success );
  CHECK( result.files_written == vector<string>{ options.output.path } );
}//TEST_CASE( "Problems with some of the files" )


TEST_CASE( "Input directory" )
{
  const TempDir dir;
  const string in_dir = dir.make_directory( "in" );
  dir.make_directory( "in/sub dir" );
  dir.make_directory( "in/sub dir/deep" );
  write_single( dir, "in/a.n42", 1.0f );
  write_single( dir, "in/sub dir/b.n42", 1.0f );
  write_single( dir, "in/sub dir/deep/c.n42", 1.0f );

  const string flat = dir.make_directory( "flat" );
  CHECK( run( { "--inputdir", in_dir, "-f", "pcf", "-o", flat } ).code == 0 );
  CHECK( recursive_ls( flat ).size() == 1 );

  const string deep = dir.make_directory( "deep" );
  CHECK( run( { "--inputdir", in_dir, "--recursive", "-f", "pcf", "-o", deep } ).code == 0 );
  CHECK( is_file( append_path( deep, "a.pcf" ) ) );
  CHECK( is_file( append_path( deep, "sub dir/b.pcf" ) ) );
  CHECK( is_file( append_path( deep, "sub dir/deep/c.pcf" ) ) );

  CHECK( run( { "--inputdir", in_dir, "--recursive", "--combine-input-files", "-o", dir.path( "all.pcf" ) } ).code == 23 );
  CHECK( run( { "--inputdir", in_dir, "-f", "pcf" } ).code == 14 );
  CHECK( run( { "--inputdir", in_dir, "-i", "a.n42", "-f", "pcf", "-o", flat } ).code == 13 );
  CHECK( run( { "--inputdir", dir.path( "nope" ), "-f", "pcf", "-o", flat } ).code == 15 );
  CHECK( run( { "--inputdir", in_dir, "-f", "pcf", "-o", dir.path( "nope" ) } ).code == 16 );
}//TEST_CASE( "Input directory" )


TEST_CASE( "Combining files" )
{
  const TempDir dir;
  const string late = write_single( dir, "late.n42", 5.0f, 30 );
  const string early = write_single( dir, "early.n42", 7.0f, 10 );

  auto first_channels = [&dir]( const string &name ) -> vector<int> {
    const SpecFile spec = load( dir.path( name ) );
    vector<int> answer;
    for( const int sample : spec.sample_numbers() )
    {
      for( const auto &m : spec.sample_measurements( sample ) )
        answer.push_back( static_cast<int>( std::round( m->gamma_channel_content(0) ) ) );
    }
    return answer;
  };//first_channels lambda

  CHECK( run( { "--combine-input-files", "-i", late, "-i", early, "-o", dir.path( "input_order.n42" ) } ).code == 0 );
  CHECK( first_channels( "input_order.n42" ) == vector<int>{ 5, 7 } );

  CHECK( run( { "--combine-input-files", "--combine-input-files-sort=time", "-i", late, "-i", early,
                "-o", dir.path( "time_order.n42" ) } ).code == 0 );
  CHECK( first_channels( "time_order.n42" ) == vector<int>{ 7, 5 } );

  CHECK( run( { "--combine-input-files", "--sum-all-spectra", "-i", late, "-i", early, "-o", dir.path( "sum.n42" ) } ).code == 0 );
  CHECK( first_channels( "sum.n42" ) == vector<int>{ 12 } );

  const string multi = write_multi( dir );
  CHECK( run( { "--combine-input-files", "--combine-multi", "-i", multi, "-i", early, "-o", dir.path( "each_sum.n42" ) } ).code == 0 );
  CHECK( first_channels( "each_sum.n42" ).size() == 2 );

  CHECK( run( { "--combine-input-files", "-i", late, "-i", early } ).code == 22 );
  CHECK( run( { "--combine-input-files", "-f", "pcf", "-i", late, "-i", early, "-o", dir.path() } ).code == 21 );
  CHECK( run( { "--combine-input-files", "-i", late, "-o", dir.path( "one.n42" ) } ).code == 24 );

  const string bad = dir.path( "bad.n42" );
  write_text( bad, "not a spectrum" );
  CHECK( run( { "--combine-input-files", "-i", bad, "-i", bad, "-o", dir.path( "none.n42" ) } ).code == 27 );
  CHECK( run( { "--combine-input-files", "-i", late, "-i", bad, "-o", dir.path( "one.n42" ) } ).code == 28 );
  CHECK( !is_file( dir.path( "one.n42" ) ) );

  // Remarks of all files are kept, without duplicates
  for( int i = 0; i < 2; ++i )
  {
    SpecFile spec = make_file( { make_meas( 1, "Aa1", SourceType::Foreground, 1.0f ) } );
    spec.set_remarks( { "in both", "only in " + to_string(i) } );
    spec.write_to_file( dir.path( "remark_" + to_string(i) + ".n42" ), SaveSpectrumAsType::N42_2012 );
  }
  CHECK( run( { "--combine-input-files", "-i", dir.path( "remark_0.n42" ), "-i", dir.path( "remark_1.n42" ),
                "-o", dir.path( "remarks.n42" ) } ).code == 0 );
  const SpecFile remarks_file = load( dir.path( "remarks.n42" ) );
  const vector<string> &remarks = remarks_file.remarks();
  CHECK( std::count( begin(remarks), end(remarks), "in both" ) == 1 );
  CHECK( std::count( begin(remarks), end(remarks), "only in 0" ) == 1 );
  CHECK( std::count( begin(remarks), end(remarks), "only in 1" ) == 1 );
}//TEST_CASE( "Combining files" )


TEST_CASE( "Repeating combining files" )
{
  // The previous output being in the input directory should not duplicate data
  const TempDir dir;
  write_single( dir, "a.n42", 5.0f, 10 );
  write_single( dir, "b.n42", 7.0f, 20 );
  const string output = dir.path( "all.n42" );
  const vector<string> args{ "--force", "--combine-input-files", "--inputdir", dir.path(), "-o",
                             append_path( dir.path(), "./all.n42" ) };

  CHECK( run( args ).code == 0 );
  CHECK( load( output ).num_measurements() == 2 );
  CHECK( run( args ).code == 0 );
  CHECK( load( output ).num_measurements() == 2 );
  const Run again = run( args );
  CHECK( again.code == 0 );
  CHECK( contains( again.err, "all.n42" ) ); //lets the user know it wasnt included
  CHECK( load( output ).num_measurements() == 2 );

  // If the output is explicitly listed as an input, its data should not be lost
  const string first = dir.path( "a.n42" );
  const string orig_contents = read_text( first );
  for( const string &path : { first, append_path( dir.path(), "./a.n42" ), first.substr( 0, first.size() - 4 ) } )
  {
    CAPTURE( path );
    CHECK( run( { "--force", "--combine-input-files", "-f", "n42", "-i", first, "-i", dir.path( "b.n42" ),
                  "-i", output, "-o", path } ).code == 5 );
    CHECK( read_text( first ) == orig_contents );
  }

  // Same thing if it is in memory, but its path is known
  Source source = in_memory( "a.n42", make_shared<SpecFile>( make_multi() ) );
  source.path = first;
  Options options;
  options.input.files = { source, dir.path( "b.n42" ), output };
  options.output.path = first;
  options.output.overwrite = true;
  options.output.combine = Combine::InputOrder;
  CHECK( convert( options ).code == ExitCode::OutputExists );
  CHECK( read_text( first ) == orig_contents );
}//TEST_CASE( "Repeating combining files" )


TEST_CASE( "Paths that are not ASCII" )
{
  const TempDir dir;
  const string sub = dir.make_directory( "d\xC3\xA9tecteur \xE6\xB8\xAC\xE5\xAE\x9A" );
  const string input = append_path( sub, "spectre_\xC3\xBC.n42" );
  make_multi().write_to_file( input, SaveSpectrumAsType::N42_2012 );

  const string output = append_path( dir.make_directory( "\xC3\xA9" ), "r\xC3\xA9sultat.pcf" );
  CHECK( run( { input, output } ).code == 0 );
  CHECK( load( output ).num_measurements() == 6 );
  CHECK( run( { "--force", "-f", "n42", input, sub } ).code == 5 ); //would write over the input

  const string out_dir = dir.make_directory( "out" );
  CHECK( run( { "--inputdir", dir.path(), "--recursive", "-f", "csv", "-o", out_dir } ).code == 0 );
  CHECK( recursive_ls( out_dir ).size() == 2 );
}//TEST_CASE( "Paths that are not ASCII" )


TEST_CASE( "Using a class derived from SpecFile" )
{
  const TempDir dir;
  const string first = write_single( dir, "first.n42", 1.0f );
  const string second = write_single( dir, "second.n42", 2.0f );

  // Give each object different additional information, so we can tell which one gets written
  int num_created = 0;
  Options options;
  options.create_spec_file = [&num_created](){
    ++num_created;
    return make_shared<DerivedSpecFile>( "extra " + to_string(num_created) );
  };
  options.input.files = { first };
  options.output.path = dir.path( "out.n42" );
  DerivedSpecFile::written().clear();
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( DerivedSpecFile::written() == vector<string>{ "extra 1" } );

  options.input.files = { first, second };
  options.output.path = dir.path( "combined.n42" );
  options.output.combine = Combine::InputOrder;
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( DerivedSpecFile::written() == vector<string>{ "extra 1", "extra 2" } ); //object of the first file
  CHECK( load( options.output.path ).num_measurements() == 2 );

  // From the command line
  Options defaults;
  defaults.create_spec_file = [](){ return make_shared<DerivedSpecFile>( "from command line" ); };
  stringstream out, err;
  CHECK( run_command_line( { first, dir.path( "cl.n42" ) }, ProgramInfo(), out, err, defaults ) == 0 );
  CHECK( DerivedSpecFile::written().back() == "from command line" );
}//TEST_CASE( "Using a class derived from SpecFile" )


TEST_CASE( "Input from memory" )
{
  const TempDir dir;
  const shared_ptr<const SpecFile> multi = make_shared<SpecFile>( make_multi() );
  stringstream before;
  REQUIRE( multi->write_pcf( before ) );

  // Use everything that changes the file
  Options options;
  options.input.files = { in_memory( "/not/a/real/dir/My File.n42", multi ), in_memory( "second.pcf", multi ) };
  options.output.path = dir.path();
  options.output.format = Format::Pcf;
  options.output.sum_samples_per_detector = true;
  options.transform.remove_source_types = { SourceType::Background };
  options.transform.rename_detectors = { {"VD1", "Left"} };
  options.transform.normalize_detector_names = true;
  options.transform.num_channels_to_combine = 2;
  options.transform.linearize_energy_range = make_pair( 0.0f, 3000.0f );
  options.transform.instrument_model = InstrumentModel::DetectiveDX;
  options.transform.serial_number = "changed";

  Result result = convert( options );
  CHECK( result.code == ExitCode::Success );
  CHECK( result.files_written == vector<string>{ dir.path( "My File.pcf" ), dir.path( "second.pcf" ) } );
  const SpecFile written = load( dir.path( "My File.pcf" ) );
  REQUIRE( written.num_measurements() == 2 );
  CHECK( written.measurements()[0]->num_gamma_channels() == 32 );

  // Make sure the original wasnt changed
  stringstream after;
  REQUIRE( multi->write_pcf( after ) );
  CHECK( after.str() == before.str() );
  CHECK( multi->num_measurements() == 6 );
  CHECK( multi->instrument_id() != "changed" );

  // There isnt an obvious place to write to, if output isnt specified, and a name is needed
  options = Options();
  options.input.files = { in_memory( "file.n42", multi ) };
  options.output.format = Format::Pcf;
  CHECK( convert( options ).code == ExitCode::NoOutput );
  options.output.path = dir.path( "out.pcf" );
  options.input.files = { in_memory( "", multi ) };
  CHECK( convert( options ).code == ExitCode::NoInput );
  options.output.path = dir.path();
  for( const char *bad_name : { "", "..", "/", "dir/" } )
  {
    CAPTURE( bad_name );
    options.input.files = { in_memory( "a", multi ), in_memory( bad_name, multi ) };
    CHECK( convert( options ).code == ExitCode::InputMissing );
  }

  // Problems with one file shouldnt affect the others
  Source gives_null, throws;
  gives_null.name = "null.n42";
  gives_null.open = [](){ return shared_ptr<SpecFile>(); };
  throws.name = "throws.n42";
  throws.open = []() -> shared_ptr<SpecFile> { throw runtime_error( "the reason" ); };
  options.input.files = { gives_null, throws, in_memory( "good.n42", multi ) };
  string messages;
  result = convert( options, [&messages]( MessageLevel, const string &msg ){ messages += msg + "\n"; } );
  CHECK( result.code == ExitCode::ParseFailed );
  CHECK( result.files_written == vector<string>{ dir.path( "good.pcf" ) } );
  CHECK( contains( messages, "null.n42" ) );
  CHECK( contains( messages, "throws.n42" ) );
  CHECK( contains( messages, "the reason" ) );

  // Something that isnt an exception being thrown
  throws.open = []() -> shared_ptr<SpecFile> { throw 1; };
  options.input.files = { throws, in_memory( "good2.n42", multi ) };
  result = convert( options );
  CHECK( result.code == ExitCode::ParseFailed );
  CHECK( result.files_written == vector<string>{ dir.path( "good2.pcf" ) } );

  options.create_spec_file = []() -> shared_ptr<SpecFile> { throw 1; };
  options.input.files = { write_multi( dir ) };
  CHECK( convert( options ).code == ExitCode::WriteFailed );
  options.create_spec_file = nullptr;

  // Files with the same name
  options.input.files = { in_memory( "a/same.n42", multi ), in_memory( "b/same.n42", multi ) };
  CHECK( convert( options ).code == ExitCode::OutputExists );
  options.output.overwrite = true;
  bool warned = false;
  result = convert( options, [&warned]( MessageLevel level, const string &msg ){
    warned |= ((level == MessageLevel::Warning) && contains( msg, "same.pcf" ));
  } );
  CHECK( result.code == ExitCode::Success );
  CHECK( warned );

  // Files should only be opened when they are needed, and then not kept
  vector<weak_ptr<SpecFile>> opened;
  bool only_one_open = true;
  options.input.files.clear();
  for( int i = 0; i < 3; ++i )
  {
    Source source;
    source.name = "lazy" + to_string(i);
    source.open = [&opened,&only_one_open,multi](){
      for( const weak_ptr<SpecFile> &previous : opened )
        only_one_open = (only_one_open && previous.expired());
      auto spec = make_shared<SpecFile>( *multi );
      opened.push_back( spec );
      return spec;
    };
    options.input.files.push_back( source );
  }//for( int i = 0; i < 3; ++i )
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( opened.size() == 3 );
  CHECK( only_one_open );
}//TEST_CASE( "Input from memory" )


TEST_CASE( "Input names" )
{
  // Like a file that has been uploaded, where its path is something the user hasnt seen
  const TempDir dir;
  const string out_dir = dir.make_directory( "out" );
  Source source( write_multi( dir, "spool_1234" ) );
  source.name = "Uploaded.n42";

  Options options;
  options.input.files = { source };
  options.output.path = out_dir;
  options.output.format = Format::Csv;
  Result result = convert( options );
  CHECK( result.code == ExitCode::Success );
  CHECK( result.files_written == vector<string>{ append_path( out_dir, "Uploaded.csv" ) } );

  // The file should think it has the name given, and not that of the temporary file
  shared_ptr<SpecFile> loaded;
  options.create_spec_file = [&loaded](){ return loaded = make_shared<SpecFile>(); };
  options.output.overwrite = true;
  CHECK( convert( options ).code == ExitCode::Success );
  REQUIRE( loaded );
  CHECK( loaded->filename() == "Uploaded.n42" );

  // Messages should use the name as well
  options.transform.include_detectors = { "nope" };
  string messages;
  CHECK( convert( options, [&messages]( MessageLevel, const string &msg ){ messages += msg; } ).code == ExitCode::WriteFailed );
  CHECK( contains( messages, "Uploaded.n42" ) );
  CHECK( !contains( messages, "spool_1234" ) );

  // If the file on disk is known, it should not be written over, even if its contents are in memory
  const string on_disk = write_single( dir, "on_disk.n42", 1.0f );
  const string orig_contents = read_text( on_disk );
  options = Options();
  source = in_memory( "on_disk.n42", make_shared<SpecFile>( make_multi() ) );
  source.path = on_disk;
  options.input.files = { source };
  options.output.path = dir.path();
  options.output.format = Format::N42_2012;
  options.output.overwrite = true;
  CHECK( convert( options ).code == ExitCode::OutputExists );
  CHECK( read_text( on_disk ) == orig_contents );
}//TEST_CASE( "Input names" )


TEST_CASE( "Output to memory" )
{
  const TempDir dir;
  const string input = write_multi( dir );
  const string single = write_single( dir, "single.n42", 100.0f );
  const set<string> files_before = dir.files();
  MemoryOutput output;

  // Should be the same contents as writing to disk
  Options options;
  options.input.files = { input };
  options.output.format = Format::Pcf;
  options.output.open_output = output.opener();
  Result result = convert( options );
  CHECK( result.code == ExitCode::Success );
  CHECK( result.files_written == vector<string>{ "multi.pcf" } );
  REQUIRE( output.names() == set<string>{ "multi.pcf" } );
  stringstream expected;
  REQUIRE( load( input ).write_pcf( expected ) );
  CHECK( output.files["multi.pcf"]->str() == expected.str() );

  // Multiple files, with some of them making multiple outputs
  output.files.clear();
  options.input.files = { input, single };
  options.output.format = Format::Chn;
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ "multi_0000.chn", "multi_0001.chn", "multi_0002.chn", "multi_0003.chn",
                                        "multi_0004.chn", "multi_0005.chn", "single.chn" } );

  // The path is a directory if there are multiple inputs, or a file name if there is only one
  output.files.clear();
  options.output.format = Format::Pcf;
  options.output.path = "some_dir";
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ append_path( "some_dir", "multi.pcf" ), append_path( "some_dir", "single.pcf" ) } );

  output.files.clear();
  options.input.files = { single };
  options.output.path = "new_name.csv";
  options.output.format = Format::FromOutputName;
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ "new_name.csv" } );

  // A name that is only an extension
  output.files.clear();
  options.output.path = ".pcf";
  CHECK( convert( options ).code == ExitCode::Success );
  REQUIRE( output.files.size() == 1 );
  CHECK( filename( output.files.begin()->first ) == ".pcf.pcf" );

  // Files on disk should not matter
  output.files.clear();
  options.output.path = single;
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ single } );

  // Format cant be guessed, and combining needs a name
  options.output.path = "";
  CHECK( convert( options ).code == ExitCode::UnknownFormat );
  options.output.format = Format::Pcf;
  options.output.combine = Combine::InputOrder;
  options.input.files = { input, single };
  CHECK( convert( options ).code == ExitCode::CombineWithoutOutput );
  output.files.clear();
  options.output.path = "combined";
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ "combined.pcf" } );

  // Directories will be part of the name
  dir.make_directory( "in" );
  dir.make_directory( "in/sub" );
  write_single( dir, "in/a.n42", 1.0f );
  write_single( dir, "in/sub/b.n42", 1.0f );
  output.files.clear();
  options = Options();
  options.input.directory = dir.path( "in" );
  options.input.recursive = true;
  options.output.format = Format::Pcf;
  options.output.open_output = output.opener();
  CHECK( convert( options ).code == ExitCode::Success );
  CHECK( output.names() == set<string>{ "a.pcf", append_path( "sub", "b.pcf" ) } );

  // Nothing should have been written to disk
  CHECK( dir.files() == files_before );
  CHECK( recursive_ls( dir.path( "in" ) ).size() == 2 );
  CHECK( !is_directory( "sub" ) );
}//TEST_CASE( "Output to memory" )


TEST_CASE( "Output to memory: problems" )
{
  const shared_ptr<const SpecFile> multi = make_shared<SpecFile>( make_multi() );
  Options options;
  options.input.files = { in_memory( "a.n42", multi ), in_memory( "b.n42", multi ) };
  options.output.format = Format::Pcf;

  // The caller not wanting to, or not being able to, write one of the files
  MemoryOutput output;
  options.output.open_output = [&]( const string &name ) -> shared_ptr<ostream> {
    return (name == "a.pcf") ? nullptr : output.opener()( name );
  };
  Result result = convert( options );
  CHECK( result.code == ExitCode::WriteFailed );
  CHECK( result.files_written == vector<string>{ "b.pcf" } );

  options.output.open_output = [&]( const string &name ) -> shared_ptr<ostream> {
    if( name == "a.pcf" )
      throw runtime_error( "the reason" );
    return output.opener()( name );
  };
  string messages;
  result = convert( options, [&messages]( MessageLevel, const string &msg ){ messages += msg; } );
  CHECK( result.code == ExitCode::WriteFailed );
  CHECK( result.files_written == vector<string>{ "b.pcf" } );
  CHECK( contains( messages, "the reason" ) );

  // A stream that fails when writing to it
  struct FailingBuffer : public streambuf{};
  struct FailingStream : public ostream
  {
    FailingBuffer m_buffer;
    FailingStream() : ostream( nullptr ) { rdbuf( &m_buffer ); }
  };
  options.output.open_output = []( const string & ){ return make_shared<FailingStream>(); };
  result = convert( options );
  CHECK( result.code == ExitCode::WriteFailed );
  CHECK( result.files_written.empty() );

  // A stream that doesnt fail until it is flushed, like can happen for a full disk
  struct FailingFlushBuffer : public stringbuf{ int sync() override { return -1; } };
  struct FailingFlushStream : public ostream
  {
    FailingFlushBuffer m_buffer;
    FailingFlushStream() : ostream( nullptr ) { rdbuf( &m_buffer ); }
  };
  options.output.open_output = []( const string & ){ return make_shared<FailingFlushStream>(); };
  result = convert( options );
  CHECK( result.code == ExitCode::WriteFailed );
  CHECK( result.files_written.empty() );

  options.output.open_output = []( const string & ) -> shared_ptr<ostream> { throw 1; };
  CHECK( convert( options ).code == ExitCode::WriteFailed );

  // One record that cant be written, shouldnt affect the numbers of the other ones
  SpecFile with_neutron = make_file( { make_meas( 1, "Aa1", SourceType::Foreground, 1.0f ),
                                       make_meas( 3, "Aa1", SourceType::Foreground, 3.0f ) } );
  auto neutron = make_shared<Measurement>();
  neutron->set_neutron_counts( {5.0f}, 10.0f );
  neutron->set_sample_number( 2 );
  neutron->set_detector_name( "Aa1" );
  with_neutron.add_measurement( neutron, false );
  with_neutron.cleanup_after_load( SpecFile::CleanupAfterLoadFlags::DontChangeOrReorderSamples );
  REQUIRE( with_neutron.num_measurements() == 3 );

  MemoryOutput numbered;
  Options number_options;
  number_options.input.files = { in_memory( "a.n42", make_shared<SpecFile>( with_neutron ) ) };
  number_options.output.format = Format::SpcBinaryInt;
  number_options.output.open_output = numbered.opener();
  CHECK( convert( number_options ).code == ExitCode::WriteFailed );
  CHECK( numbered.names() == set<string>{ "a_0000.spc", "a_0002.spc" } );

  // Shouldnt be called if there isnt anything to write
  size_t num_calls = 0;
  options.output.open_output = [&num_calls]( const string & ){ ++num_calls; return make_shared<stringstream>(); };
  options.transform.include_detectors = { "nope" };
  CHECK( convert( options ).code == ExitCode::WriteFailed );
  CHECK( num_calls == 0 );
}//TEST_CASE( "Output to memory: problems" )


TEST_CASE( "Combining from memory" )
{
  // What the InterSpec batch tool does: records ordered by time, with the file name added to the titles
  auto late = make_shared<SpecFile>( make_file( { make_meas( 30, "Aa1", SourceType::Foreground, 5.0f ) } ) );
  auto early = make_shared<SpecFile>( make_file( { make_meas( 10, "Aa1", SourceType::Foreground, 7.0f ) } ) );
  early->set_title( "Orig", early->measurements()[0] );

  const TempDir dir;
  Options options;
  options.input.files = { in_memory( "/some/dir/late.n42", late ), in_memory( "early.n42", early ) };
  options.output.path = dir.path( "concatenated.n42" );
  options.output.combine = Combine::TimeOrder;
  options.output.combine_adds_name_to_title = true;
  CHECK( convert( options ).code == ExitCode::Success );

  const SpecFile combined = load( options.output.path );
  REQUIRE( combined.num_measurements() == 2 );
  CHECK( combined.measurements()[0]->gamma_channel_content(5) == 7.0f );
  CHECK( combined.measurements()[0]->title() == "early.n42 - Orig" );
  CHECK( combined.measurements()[1]->title() == "late.n42" );
  CHECK( early->measurements()[0]->title() == "Orig" );
  CHECK( late->measurements()[0]->title().empty() );

  // Without writing anything
  SpecFile in_order = *late;
  combine_files( in_order, { early }, Combine::InputOrder );
  REQUIRE( in_order.num_measurements() == 2 );
  CHECK( in_order.sample_measurements( *begin(in_order.sample_numbers()) )[0]->gamma_channel_content(5) == 5.0f );
  CHECK( late->num_measurements() == 1 );
  CHECK( early->num_measurements() == 1 );
  CHECK_THROWS( combine_files( in_order, { early }, Combine::No ) );
  CHECK_THROWS( combine_files( in_order, { nullptr }, Combine::InputOrder ) );

  // Parse warnings are kept, without duplicates
  SpecFile first = *late, second = *early;
  first.set_parse_warnings( { "both", "first" } );
  second.set_parse_warnings( { "both", "second" } );
  combine_files( first, { make_shared<SpecFile>( second ) }, Combine::InputOrder );
  const vector<string> warnings = first.parse_warnings();
  for( const char *warning : { "both", "first", "second" } )
    CHECK_MESSAGE( std::count( begin(warnings), end(warnings), warning ) == 1, warning );
}//TEST_CASE( "Combining from memory" )


TEST_CASE( "Combined files have separate sample numbers" )
{
  // Each file will have its own number of counts, so we can tell which file a record is from.
  //  The minutes are when each sample starts.
  auto make = []( const vector<string> &detectors, const vector<int> &samples, const vector<int> &minutes,
                  const float counts ) -> shared_ptr<SpecFile> {
    vector<shared_ptr<Measurement>> meass;
    for( size_t i = 0; i < samples.size(); ++i )
    {
      for( const string &detector : detectors )
      {
        auto m = make_meas( samples[i], detector, SourceType::Foreground, counts );
        m->set_start_time( time_from_string("2026-10-21T12:00:00") + chrono::minutes(minutes[i]) );
        meass.push_back( m );
      }
    }//for( size_t i = 0; i < samples.size(); ++i )
    return make_shared<SpecFile>( make_file( meass ) );
  };//make lambda

  // Combines files, and gives which file each sample is from, as well as checking all records are there
  auto combined = []( const vector<shared_ptr<SpecFile>> &files, const Combine order ) -> vector<pair<int,int>> {
    SpecFile spec = *files.front();
    const vector<shared_ptr<const SpecFile>> others( begin(files) + 1, end(files) );
    combine_files( spec, others, order );

    size_t num_expected = 0;
    for( const auto &file : files )
      num_expected += file->num_measurements();
    CHECK( spec.num_measurements() == num_expected );

    vector<pair<int,int>> answer;
    for( const int sample : spec.sample_numbers() )
    {
      set<int> counts;
      set<string> detectors;
      const auto meass = spec.sample_measurements( sample );
      for( const auto &m : meass )
      {
        counts.insert( static_cast<int>( m->gamma_channel_content(5) ) );
        detectors.insert( m->detector_name() );
        CHECK( spec.measurement( sample, m->detector_name() ) == m );
      }
      CHECK( counts.size() == 1 ); //i.e., all from the same file
      CHECK( detectors.size() == meass.size() );
      answer.emplace_back( sample, *begin(counts) );
    }//for( const int sample : spec.sample_numbers() )
    return answer;
  };//combined lambda

  typedef vector<pair<int,int>> Samples; //{sample number, which file}

  // Different detector names, which is when files used to be able to share sample numbers
  const auto a = make( {"A1", "A2"}, {1, 2}, {0, 20}, 1.0f );
  const auto b = make( {"B"}, {1, 2, 3}, {10, 20, 30}, 2.0f );
  CHECK( combined( {a, b}, Combine::InputOrder ) == Samples{ {1,1}, {2,1}, {3,2}, {4,2}, {5,2} } );
  CHECK( combined( {b, a}, Combine::InputOrder ) == Samples{ {1,2}, {2,2}, {3,2}, {4,1}, {5,1} } );

  // By time, including times being the same
  CHECK( combined( {a, b}, Combine::TimeOrder ) == Samples{ {1,1}, {2,2}, {3,1}, {4,2}, {5,2} } );
  CHECK( combined( {b, a}, Combine::TimeOrder ) == Samples{ {1,1}, {2,2}, {3,2}, {4,1}, {5,2} } );

  // The inputs should not be changed
  CHECK( a->sample_numbers() == set<int>{ 1, 2 } );
  CHECK( b->sample_numbers() == set<int>{ 1, 2, 3 } );

  // Same, or partially the same, detector names
  const auto c = make( {"A1", "A2"}, {1, 2}, {5, 15}, 3.0f );
  const auto d = make( {"A2", "D"}, {2}, {12}, 4.0f );
  CHECK( combined( {a, c}, Combine::InputOrder ) == Samples{ {1,1}, {2,1}, {3,3}, {4,3} } );
  CHECK( combined( {a, d}, Combine::InputOrder ) == Samples{ {1,1}, {2,1}, {3,4} } );
  CHECK( combined( {a, b, c, d}, Combine::TimeOrder )
         == Samples{ {1,1}, {2,3}, {3,2}, {4,4}, {5,3}, {6,1}, {7,2}, {8,2} } );

  // Numbers that dont overlap are left alone, as long as they are in order
  const auto e = make( {"A1"}, {10, 12}, {1, 2}, 5.0f );
  CHECK( combined( {a, e}, Combine::InputOrder ) == Samples{ {1,1}, {2,1}, {10,5}, {12,5} } );
  CHECK( combined( {e, a}, Combine::InputOrder ) == Samples{ {10,5}, {12,5}, {13,1}, {14,1} } );
  CHECK( combined( {e, a}, Combine::TimeOrder ) == Samples{ {1,1}, {2,5}, {3,5}, {4,1} } );

  // Records without a start time go first, and dont affect the others
  auto no_time = make( {"N"}, {1}, {0}, 6.0f );
  no_time->set_start_time( time_point_t{}, no_time->measurements()[0] );
  CHECK( combined( {a, no_time}, Combine::TimeOrder ) == Samples{ {1,6}, {2,1}, {3,1} } );

  // A files own samples may not be in order of time
  const auto backwards = make( {"A1"}, {1, 2}, {30, 10}, 7.0f );
  CHECK( combined( {a, backwards}, Combine::InputOrder ) == Samples{ {1,1}, {2,1}, {3,7}, {4,7} } );
  CHECK( combined( {a, backwards}, Combine::TimeOrder ) == Samples{ {1,1}, {2,7}, {3,1}, {4,7} } );

  // Derived data goes after everything else, no matter its time
  const TempDir derived_dir;
  write_text( derived_dir.path( "derived.n42" ), derived_n42() ); //5 counts for raw, and 3 for derived, both at 0 minutes
  const auto derived = make_shared<SpecFile>( load( derived_dir.path( "derived.n42" ) ) );
  REQUIRE( derived->sample_numbers().size() == 2 );
  CHECK( combined( {derived, a}, Combine::TimeOrder ) == Samples{ {1,5}, {2,1}, {3,1}, {4,3} } );

  // Summing the detectors of each sample should not mix files
  const TempDir dir;
  a->write_to_file( dir.path( "a.n42" ), SaveSpectrumAsType::N42_2012 );
  b->write_to_file( dir.path( "b.n42" ), SaveSpectrumAsType::N42_2012 );
  for( const string sort : { "", "time" } )
  {
    CAPTURE( sort );
    const string output = dir.path( "sum" + sort + ".n42" );
    vector<string> args{ "--combine-input-files", "--sum-det-per-sample", "-i", dir.path( "a.n42" ),
                         "-i", dir.path( "b.n42" ), "-o", output };
    if( !sort.empty() )
      args.push_back( "--combine-input-files-sort=" + sort );
    CHECK( run( args ).code == 0 );
    const SpecFile summed = load( output );
    CHECK( summed.num_measurements() == 5 );
    for( const auto &m : summed.measurements() )
      CHECK( m->gamma_channel_content(5) == 2.0f ); //two detectors with one count, or one with two
  }//for( const string sort : { "", "time" } )
}//TEST_CASE( "Combined files have separate sample numbers" )
