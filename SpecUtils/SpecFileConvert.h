#ifndef SpecUtils_SpecFileConvert_h
#define SpecUtils_SpecFileConvert_h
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

#include <set>
#include <string>
#include <vector>
#include <iosfwd>
#include <memory>
#include <cstdint>
#include <utility>
#include <optional>
#include <stdexcept>
#include <functional>

#include "SpecUtils/SpecFile.h"

/** Converting, filtering, summing, and otherwise manipulating spectrum files, as the `cambio`
 command line utility does.

 Everything a conversion can do is described by the plain-data #SpecUtils::Convert::Options struct,
 and #SpecUtils::Convert::convert carries it out.  Nothing here parses command lines, or exits the
 program: problems are passed to the callers MessageHandler and are reflected in the returned
 #SpecUtils::Convert::Result.  (The SpecFile functions used may write some information to
 stdout and stderr; particularly when reading some file formats, and when using templates.)

 If you want the `cambio` command line syntax, see SpecFileConvertCli.h.  If you would like to use
 your own argument parser (or have a GUI, script binding, etc.), just fill out the Options struct.

 Example:
 \code{.cpp}
   SpecUtils::Convert::Options options;
   options.input.files = { "input.n42" };
   options.transform.remove_source_types = { SpecUtils::SourceType::Background };
   options.output.path = "output.pcf";
   const auto result = SpecUtils::Convert::convert( options );
   if( result.code != SpecUtils::Convert::ExitCode::Success )
     ...
 \endcode

 This is only available if SpecUtils was configured with `SpecUtils_BUILD_CONVERT` enabled, and you
 link to the `SpecUtilsConvert` CMake target.  It requires C++17.
 */
namespace SpecUtils
{
namespace Convert
{

/** The outcome of a conversion.  The integer values are the process exit codes of the `cambio`
 command line utility; scripts depend on them, so do not change existing values.
 */
enum class ExitCode : int
{
  Success = 0,

  /** Command line could not be parsed. */
  BadArguments = 1,
  NoInput = 2,
  NoOutput = 3,
  /** Output format not specified (and couldnt be guessed), or not valid. */
  UnknownFormat = 4,
  /** Some, or all, output files already existed, and overwriting was not requested. */
  OutputExists = 5,
  InputMissing = 6,
  /** Some, or all, input files could not be decoded. */
  ParseFailed = 7,
  /** Some, or all, output was not written; includes when filtering left nothing to write. */
  WriteFailed = 8,
  /** Invalid detector model, or detector renaming. */
  BadDetectorOption = 9,

  /** Invalid INI file, or HTML output option. */
  BadIniOrHtmlOption = 10,
  HtmlControlsNotSupported = 12,

  InputDirectoryAndFiles = 13,
  InputDirectoryWithoutOutput = 14,
  InputDirectoryInvalid = 15,
  OutputDirectoryInvalid = 16,

  UriOptionsWithoutUriFormat = 17,
  NumUriWithoutUriFormat = 18,
  InvalidUriOption = 19,
  ConflictingUriOptions = 20,

  CombineToDirectory = 21,
  CombineWithoutOutput = 22,
  CombineRecursive = 23,
  CombineTooFewInputs = 24,
  CombineInvalidSort = 25,
  CombineSortWithoutCombine = 26,
  CombineNothingRead = 27,
  CombineOnlyOneRead = 28,
  CombineCleanupFailed = 29,
  CombineSumFailed = 30,

  CalpNotAFile = 31,
  CalpNotApplicable = 32,

  LinearizeNeedsBothEnergies = 33,
  LinearizeEnergiesReversed = 34,
  LinearizeEnergyNotPositive = 35,

  ConflictingSums = 36,

  CalpInputAndOutput = 37,
  CalpMultipleInputs = 38,
  CalpWithCombine = 39,

  ConflictingDerivedFilters = 40
};//enum class ExitCode


/** The exception thrown by functions in this namespace. */
class ConvertError : public std::runtime_error
{
public:
  ConvertError( const ExitCode code, const std::string &msg )
    : std::runtime_error( msg ), m_code( code ) {}
  ExitCode code() const { return m_code; }
private:
  ExitCode m_code;
};//class ConvertError


enum class MessageLevel : int{ Info, Warning, Error };

/** Called as things happen (e.g., files are saved, or problems are found), so progress can be shown
 while converting many files.  May be empty (i.e., nullptr).  Should not throw exceptions.
 */
typedef std::function<void( const MessageLevel level, const std::string &message )> MessageHandler;


/** Format to write.

 A superset of #SpecUtils::SaveSpectrumAsType, that has the same values no matter what options
 SpecUtils is compiled with; use #format_supported to check for the ones that are optional.
 */
enum class Format : int
{
  /** Use the output file names extension. */
  FromOutputName,

  Txt, Csv, Pcf, N42_2006, N42_2012, Chn,

  /** The SPC variant most fitting for TransformOptions::instrument_model, or integer if not set. */
  Spc,
  SpcBinaryInt, SpcBinaryFloat, SpcAscii,

  /** GR-130 if that is the TransformOptions::instrument_model; otherwise GR-135. */
  ExploraniumDat,
  ExploraniumGr130v0, ExploraniumGr135v2,

  SpeIaea, Cnf, Tka, Asc,

  /** Requires SpecUtils_ENABLE_D3_CHART. */
  Html,

  /** Same as Html, with HtmlContent::Json.  Requires SpecUtils_ENABLE_D3_CHART. */
  Json,

  /** Requires SpecUtils_INJA_TEMPLATES. */
  Template,

  /** Requires SpecUtils_ENABLE_URI_SPECTRA. */
  Uri,

  /** Only the energy calibration. */
  CALp
};//enum class Format

/** If the format is available with the options SpecUtils was compiled with. */
bool format_supported( const Format format );

/** Converts names like "pcf", "2006n42", or "fltspc" to a format; not case sensitive, and leading and
 trailing spaces are ignored.  Returns nothing if name is not valid, or not supported.
 */
std::optional<Format> format_from_name( const std::string &name );

/** Gives the equivalent format; SaveSpectrumAsType::NumTypes gives Format::FromOutputName. */
Format format_from_save_type( const SaveSpectrumAsType type );

/** All (lowercase) names #format_from_name accepts. */
std::vector<std::string> format_names();


/** The models that meta-information can be changed to look like. */
enum class InstrumentModel : int
{
  DetectiveEX, DetectiveDX, MicroDetective, DetectiveEX100, DetectiveDX100,
  GR130, GR135, IdentiFinder1, IdentiFinderNG, IdentiFinderLaBr3
};//enum class InstrumentModel

/** Not case sensitive; returns nothing if not a valid name. */
std::optional<InstrumentModel> instrument_model_from_name( const std::string &name );

/** All names #instrument_model_from_name accepts. */
std::vector<std::string> instrument_model_names();


/** Which parts of a D3.js based chart to write. */
enum class HtmlContent : int
{
  /** A self-contained HTML page. */
  All,
  /** The spectra. */
  Json,
  /** Styling of the chart. */
  Css,
  /** The SpectrumChartD3 library. */
  Js,
  /** The D3.js library. */
  D3
};//enum class HtmlContent


/** A file to convert, that is either on disk, or already in memory.

 Can be implicitly made from a path, for the common case of just wanting to read a file:
 \code{.cpp}
   options.input.files = { "first.n42", "second.pcf" };
 \endcode

 For a file that was uploaded, and so has a path that isnt meaningful to the user:
 \code{.cpp}
   Source source( "/tmp/spool_1234" );
   source.name = "MySpectrum.n42";
 \endcode

 For a file that is already in memory; since the file will be modified, a copy needs to be made:
 \code{.cpp}
   Source source;
   source.name = "MySpectrum.n42";
   source.open = [spec_meas]() {
     auto copy = std::make_shared<SpecMeas>();
     copy->uniqueCopyContents( *spec_meas );
     return copy;
   };
 \endcode
 */
struct Source
{
  /** Filesystem path to read.  If #open is set, this is not read, and is optional, but if given, then
   that file on disk will not be written over.
   */
  std::string path;

  /** What to call the file in messages, and to base the name of the output file on; if empty, #path is
   used.
   */
  std::string name;

  /** Provides the file, instead of reading #path.  Is only called when it is time to convert the file, so
   not all files need to be in memory at once.

   The returned object will be modified, so must not be one that is used for anything else.  Return
   nullptr, or throw an exception, if the file cant be opened.
   */
  std::function<std::shared_ptr<SpecFile>()> open;

  Source() = default;
  Source( const std::string &file_path ) : path( file_path ) {}
  Source( const char *file_path ) : path( file_path ) {}

  const std::string &display_name() const { return name.empty() ? path : name; }
};//struct Source


/** What to convert; specify either files, or a directory, but not both. */
struct InputOptions
{
  std::vector<Source> files;

  /** All files in this directory will be tried. */
  std::string directory;

  /** Also use sub-directories of #directory; the output will have the same directory structure. */
  bool recursive = false;
};//struct InputOptions


/** Changes to make to each input file.

 The changes are always made in the order the variables are listed here.
 */
struct TransformOptions
{
  /** Some files give the same data with multiple energy calibrations; by default only the most
   sensible one will be kept.
   */
  bool keep_all_energy_cal_variants = false;

  /** Detector names are case-sensitive.  If #include_detectors is empty, all detectors will be
   included, except those in #exclude_detectors.
   */
  std::vector<std::string> exclude_detectors;
  std::vector<std::string> include_detectors;

  /** Types of measurements to remove.  If a file has a single sample of SourceType::Unknown, it is
   taken to be SourceType::Foreground.
   */
  std::set<SourceType> remove_source_types;

  bool remove_non_derived = false;
  bool remove_derived = false;

  /** Original, and new, detector names; the original names must be unique.  All names are changed at
   once, so order does not matter, and names can be swapped.  If using #sum_all, can also be used to
   name the summed record, whose original name is "Summed" if there was more than one detector.
   */
  std::vector<std::pair<std::string,std::string>> rename_detectors;

  /** Prepend a N42 style name (ex. "Aa1") to detector names that dont have one, and that are not in
   #rename_detectors.
   */
  bool normalize_detector_names = false;

  /** If not empty, path of the CALp file to apply. */
  std::string calp_file;

  /** Sum everything to a single record. */
  bool sum_all = false;

  /** The number of neighboring channels to sum together, to reduce the number of channels; ex., 4 will
   give one fourth as many channels.  Values of 0 and 1 cause no change.  Spectra whose number of channels
   isnt evenly divisible by this value are not changed.
   */
  size_t num_channels_to_combine = 1;

  /** Lower and upper energies, in keV, to re-bin spectra to, with equal width channels. */
  std::optional<std::pair<float,float>> linearize_energy_range;

  std::optional<InstrumentModel> instrument_model;
  std::optional<std::string> serial_number;
};//struct TransformOptions


/** Whether to combine all inputs into a single output file.

 Records from different files will always have different sample numbers, so things like
 OutputOptions::sum_detectors_per_sample will not sum records of different files together.
 */
enum class Combine : int
{
  No,
  /** Samples will be in the order of the input files.  Sample numbers are only changed if they are not already
   larger than those of the previous file.
   */
  InputOrder,
  /** Samples will be numbered, starting from one, by their start time; if times are the same, then they will be
   in the order of the input files.
   */
  TimeOrder
};//enum class Combine


struct OutputOptions
{
  /** Output file, or an existing directory.

   May be empty if there is a single input file, that only has its Source::path set, in which case the
   input path will be used, with its extension changed.  See also #open_output.
   */
  std::string path;

  /** If set, will be called to get the stream to write each output file to, instead of writing to disk;
   for example, to keep the files in memory:
   \code{.cpp}
     std::map<std::string,std::shared_ptr<std::stringstream>> files;
     options.output.open_output = [&files]( const std::string &name ) {
       return files[name] = std::make_shared<std::stringstream>();
     };
   \endcode

   There can be multiple output files for each input file, and the same name may be used more than once (with
   a warning given) if input files have the same name.  The stream is not used after the contents have been written to it.
   Return nullptr if the file can not be written.  Is only called once the contents have been successfully
   created.

   When this is set, nothing on disk is checked or created for the output, and #overwrite has no effect.
   #path is then optional, unless combining files; it is the name of the output if there will only be one
   (without using InputOptions::directory), otherwise it is prepended to the names, as a directory.
   */
  std::function<std::shared_ptr<std::ostream>( const std::string &name )> open_output;

  Format format = Format::FromOutputName;

  bool overwrite = false;

  Combine combine = Combine::No;

  /** When combining, put the name of the input file at the start of the title of each of its records. */
  bool combine_adds_name_to_title = false;

  /** Sum all detectors, for each sample number.  When combining files, is done after combining. */
  bool sum_detectors_per_sample = false;

  /** Sum all samples, for each detector.  When combining files, is done after combining. */
  bool sum_samples_per_detector = false;

  /** For formats that can only hold one spectrum: false will write a file for each spectrum, while
   true will write the sum to a single file.

   When combining input files, each input file is summed to a single record, for all formats.
   */
  bool sum_if_single_record_format = false;

  /** Only applies to Format::Html. */
  HtmlContent html_content = HtmlContent::All;

  /** Directory with the D3.js related JS and CSS files; if empty the SpecUtils default is used.
   Only used when SpecUtils_D3_SUPPORT_FILE_STATIC is off.
   */
  std::string d3_resource_directory;

  /** If not empty, #format will be ignored, and Format::Template used. */
  std::string template_file;
  bool strip_template_blocks = false;

  /** 1 through 9; must be 1 if writing more than one spectrum.  Only applies to Format::Uri. */
  size_t num_uris = 1;

  /** Bitwise OR of #SpecUtils::EncodeOptions.  Only applies to Format::Uri. */
  uint8_t uri_encode_options = 0;
};//struct OutputOptions


struct Options
{
  InputOptions input;
  TransformOptions transform;
  OutputOptions output;

  /** Creates the object that files on disk (i.e., without Source::open set) will be read into; if empty,
   SpecFile is used.

   Lets you use a class derived from SpecFile, so the additional information it reads can be written to
   the output.  However, filtering, summing, combining, and changing energy calibrations are done using
   only the SpecFile functions, so if your class has information tied to specific samples, detectors, or
   energies (ex., peaks), then it may no longer be correct after these.
   */
  std::function<std::shared_ptr<SpecFile>()> create_spec_file;
};//struct Options


struct Result
{
  ExitCode code = ExitCode::Success;

  /** Paths (or names, if using OutputOptions::open_output) of the files that were successfully written. */
  std::vector<std::string> files_written;
};//struct Result


/** Performs the conversion.

 Does not throw exception for problems with the options, input, or output; they are instead passed to
 the handler, and set in Result::code.  The options, and that all input files exist, are checked before
 converting anything.  After that, a problem with one file does not keep the others from being converted,
 unless the CALp file cant be applied.

 If there are different problems for different files, the ExitCode is the first applicable of
 OutputExists, ParseFailed, and WriteFailed.

 An input file will never be overwritten by its own output, even if OutputOptions::overwrite is true.
 However, if it is true, an input file can be overwritten by the output of a different input file, if that
 is what the output name works out to be.

 When combining files, if the output already exists and is in InputOptions::directory, it is not used as an
 input, so that the same options can be repeated; but if it is in InputOptions::files, nothing is written,
 and ExitCode::OutputExists is returned.

 The contents of each output file are created in memory, before being written.
 */
Result convert( const Options &options, const MessageHandler &handler = MessageHandler() );


/** Applies the changes to a file that is already in memory.

 @param spec The file to modify; if exception is thrown, it may be partially modified.
 @param options The changes to make.
 @param name Only used in messages.
 @param handler Will be passed any non-fatal issues, such as a detector to be renamed not existing.

 Throws ConvertError if a change could not be made, or if nothing would be left in the file.
 */
void apply_transforms( SpecFile &spec, const TransformOptions &options, const std::string &name = "",
                       const MessageHandler &handler = MessageHandler() );


/** Adds the measurements, remarks, and warnings of other files, to the first one.

 Other information, like the serial number, will remain that of the first file.

 @param spec The file to add to.
 @param others The files to add; not modified.
 @param order How to order the records; must not be Combine::No.

 Throws exception on error, in which case spec may be partially modified.
 */
void combine_files( SpecFile &spec, const std::vector<std::shared_ptr<const SpecFile>> &others,
                    const Combine order );

}//namespace Convert
}//namespace SpecUtils

#endif //SpecUtils_SpecFileConvert_h
