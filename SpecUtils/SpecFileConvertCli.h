#ifndef SpecUtils_SpecFileConvertCli_h
#define SpecUtils_SpecFileConvertCli_h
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

#include <iosfwd>
#include <string>
#include <vector>

#include "SpecUtils/SpecFileConvert.h"

/** The `cambio` command line syntax for the functions in SpecFileConvert.h.

 Does not have any external dependencies, or use any global state, so can be used to add converting
 files to other programs:
 \code{.cpp}
   // For a command line like: `InterSpec --convert --format=pcf input.n42 output`
   if( (argc > 1) && (string(argv[1]) == "--convert") )
   {
     SpecUtils::Convert::Options defaults;
     defaults.create_spec_file = [](){ return make_shared<SpecMeas>(); };
     return SpecUtils::Convert::run_command_line( {argv + 2, argv + argc}, {}, cout, cerr, defaults );
   }
 \endcode
 */
namespace SpecUtils
{
namespace Convert
{

/** Information about the program that is only used for display to the user. */
struct ProgramInfo
{
  /** What the user types to run the program; used for the examples in the help. */
  std::string command = "cambio";

  /** Text for the `--version` option. */
  std::string version;

  /** Text for the `--about` option. */
  std::string about;

  /** Number of characters wide to make the help; if zero, will use the width of the terminal. */
  unsigned int help_width = 0;
};//struct ProgramInfo


struct CommandLine
{
  enum class Action : int{ Convert, ShowHelp, ShowAbout, ShowVersion };

  Action action = Action::Convert;

  /** The options specified; not checked for being complete, or consistent - #convert does this. */
  Options options;
};//struct CommandLine


/** Interprets command line arguments, including reading the INI file, if one is specified.

 - Long options can be given like `--format=pcf`, or `--format pcf`, and can be shortened as long as
   they are not ambiguous (ex. `--form=pcf`).
 - Short options can be given like `-f pcf`, or `-fpcf`.
 - Yes/no options can be given like `--force`, `--force=true`, or `--force true`.  Giving the same value
   multiple times is fine.
 - Arguments that are not options are input files, except the last one is the output if there is more
   than one, and no output option was given.  Everything after `--` is taken to not be an option.
 - Options in an INI file are the same as the long option names, one per line, like `format = pcf`,
   with anything after a '#' ignored.  For options that can only be given once, the command line takes
   precedence over the INI file; for options that can be given multiple times both will be used.

 @param args The UTF-8 encoded arguments, NOT including the program name.
 @param defaults Starting values, for things there isnt an option for, or that you would like to have a
        different default.

 Throws ConvertError if there are any problems, including for unrecognized options.
 */
CommandLine parse_command_line( const std::vector<std::string> &args, const Options &defaults = Options() );


/** The text displayed for the `--help` option. */
std::string command_line_help( const ProgramInfo &info );


/** Does everything the command line utility does.

 @param args The UTF-8 encoded arguments, NOT including the program name.
 @param info Information to display to the user.
 @param out Where to write normal output; e.g., `std::cout`
 @param err Where to write errors and warnings; e.g., `std::cerr`
 @param defaults See #parse_command_line
 @returns the integer value of #ExitCode.
 */
int run_command_line( const std::vector<std::string> &args, const ProgramInfo &info,
                      std::ostream &out, std::ostream &err, const Options &defaults = Options() );

}//namespace Convert
}//namespace SpecUtils

#endif //SpecUtils_SpecFileConvertCli_h
