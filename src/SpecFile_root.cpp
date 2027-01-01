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
#include <cmath>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <istream>
#include <utility>
#include <algorithm>
#include <stdexcept>

#include "SpecUtils/SpecFile.h"
#include "SpecUtils/DateTime.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/SpecFile_root.h"
#include "SpecUtils/RootHistograms.h"
#include "SpecUtils/EnergyCalibration.h"

using namespace std;

namespace
{
  using SpecUtils::RootSpectra::Unit;
  using SpecUtils::RootSpectra::Quantity;
  using SpecUtils::RootSpectra::AxisChoice;
  using SpecUtils::RootSpectra::EnergyScale;
  using SpecUtils::RootSpectra::EnergySource;
  using SpecUtils::RootSpectra::HistogramText;
  
  using SpecUtils::RootHistograms::Axis;
  using SpecUtils::RootHistograms::Histogram;
  using SpecUtils::RootHistograms::Metadata;
  
  // Start of the remark that marks spectra as being from a ROOT histogram.  Do not change, as N42 files already written have it.
  const char * const ns_histogram_remark_prefix = "ROOT histogram: ";
  
  // Histograms with fewer bins than this for energy arent of use as a spectrum.
  const size_t ns_min_energy_bins = 64;
  
  // The number of rows needed to be taken to be a time-series.  Is more than three, so a file with the sums used for the foreground,
  //  background, and secondary spectra, which may all be from the same histogram, isnt taken to be a time-series.
  const size_t ns_min_time_series_rows = 4;
  
  // When the unit isnt given, axes going up to this, or less, are taken to be MeV, and otherwise keV.  Few gamma spectra go up to
  //  more than 20 MeV, and hardly any to less than 20 keV; but an x-ray spectrum without a unit will be wrong.
  const double ns_max_mev_guess = 20.0;
  
  // What is reasonable for the upper energy of a spectrum, in keV.  We can be less strict if we know the unit; some people measure
  //  cosmic rays, or alpha particles.
  const double ns_min_upper_energy = 5.0;
  const double ns_max_upper_energy = 100.0E3;
  const double ns_max_upper_energy_guessed = 20.0E3;
  
  // Spectra may go a little below zero, but an axis that is mostly symmetric around zero is something else (ex., the difference to
  //  the true energy); this is the fraction of the upper energy it may go below zero.
  const double ns_max_below_zero = 0.25;
  
  // Time bins shorter than this are not how long was measured for, but, ex., the time since the pulse of a neutron generator.
  const double ns_min_dwell_time = 1.0E-3;
  
  // The live and real time used, in seconds, when there isnt any information.
  const double ns_nominal_time = 1.0;
  
  // Upper limit on times found in text, about ten years.
  const double ns_max_time = 3.2E8;
  
  // Fraction of counts that arent used (i.e., underflow and overflow), before we let the user know.
  const double ns_notable_fraction = 0.01;
  
  // Seconds since 1970, of the start of 1990 and 2100; values between these are likely to be a date.
  const double ns_min_unix_time = 631152000.0;
  const double ns_max_unix_time = 4102444800.0;
  
  // What ROOT takes the values of a time axis to be relative to, if the axis doesnt say (the default of TStyle::GetTimeOffset());
  //  1995-01-01 00:00:00, in seconds since 1970.
  const double ns_root_time_offset = 788918400.0;
  
  // The start of 2000, which is about when the oldest files we can read are from.
  const double ns_min_root_file_time = 946684800.0;
  
  // Limits on what we keep of a file, so files made to use up all the memory wont; 100 million channels is 400 MB of memory.
  const size_t ns_max_num_histograms = 10u * 1000u;
  const size_t ns_max_num_spectra = 200u * 1000u;
  const size_t ns_max_total_channels = 100u * 1000u * 1000u;
  const size_t ns_max_metadata_objects = 1000;  // Separately for the ones directly in the file, and the ones in lists
  const size_t ns_max_metadata_size = 1024u * 1024u;
  const size_t ns_max_metadata_remarks = 50;
  const size_t ns_max_metadata_remark_size = 500;
  
  // Titles and names are short; but the file can have text of any length, and some of the below looks through it multiple times
  const size_t ns_max_words_text = 256;
  
  
  // ---- Text ----
  
  bool is_upper( const char c ) { return (c >= 'A') && (c <= 'Z'); }
  bool is_lower( const char c ) { return (c >= 'a') && (c <= 'z'); }
  bool is_letter( const char c ) { return is_upper(c) || is_lower(c); }
  bool is_digit( const char c ) { return (c >= '0') && (c <= '9'); }
  
  
  template<size_t N>
  bool is_one_of( const string &word, const char * const (&list)[N] )
  {
    for( const char * const entry : list )
    {
      if( word == entry )
        return true;
    }
    return false;
  }//bool is_one_of(...)
  
  
  string format_number( const double value )
  {
    char buffer[64];
    snprintf( buffer, sizeof(buffer), "%.6g", value );
    return buffer;
  }
  
  
  string in_quotes( const string &text )
  {
    return "\"" + text + "\"";
  }
  
  
  /** A symbol, or formatting command, of TLatex. */
  struct LatexSymbol
  {
    const char *name;
    
    /** The UTF-8 character; is null for formatting commands. */
    const char *character;
  };//struct LatexSymbol
  
  const LatexSymbol ns_latex_symbols[] = {
    { "alpha", "\xCE\xB1" }, { "beta", "\xCE\xB2" }, { "gamma", "\xCE\xB3" }, { "delta", "\xCE\xB4" },
    { "epsilon", "\xCE\xB5" }, { "varepsilon", "\xCE\xB5" }, { "zeta", "\xCE\xB6" }, { "eta", "\xCE\xB7" },
    { "theta", "\xCE\xB8" }, { "vartheta", "\xCE\xB8" }, { "iota", "\xCE\xB9" }, { "kappa", "\xCE\xBA" },
    { "lambda", "\xCE\xBB" }, { "mu", "\xCE\xBC" }, { "nu", "\xCE\xBD" }, { "xi", "\xCE\xBE" },
    { "omicron", "\xCE\xBF" }, { "pi", "\xCF\x80" }, { "rho", "\xCF\x81" }, { "sigma", "\xCF\x83" },
    { "tau", "\xCF\x84" }, { "upsilon", "\xCF\x85" }, { "phi", "\xCF\x86" }, { "varphi", "\xCF\x86" },
    { "chi", "\xCF\x87" }, { "psi", "\xCF\x88" }, { "omega", "\xCF\x89" },
    { "Gamma", "\xCE\x93" }, { "Delta", "\xCE\x94" }, { "Theta", "\xCE\x98" }, { "Lambda", "\xCE\x9B" },
    { "Xi", "\xCE\x9E" }, { "Pi", "\xCE\xA0" }, { "Sigma", "\xCE\xA3" }, { "Upsilon", "\xCE\xA5" },
    { "Phi", "\xCE\xA6" }, { "Psi", "\xCE\xA8" }, { "Omega", "\xCE\xA9" },
    { "circ", "\xC2\xB0" }, { "times", "\xC3\x97" }, { "pm", "\xC2\xB1" }, { "cdot", "\xC2\xB7" },
    { "font", nullptr }, { "color", nullptr }, { "scale", nullptr }, { "kern", nullptr }, { "lower", nullptr },
    { "splitline", nullptr }, { "sqrt", nullptr }, { "frac", nullptr }, { "bar", nullptr }, { "vec", nullptr },
    { "hat", nullptr }, { "tilde", nullptr }, { "dot", nullptr }, { "ddot", nullptr }, { "acute", nullptr },
    { "grave", nullptr }, { "check", nullptr }, { "slash", nullptr }, { "it", nullptr }, { "bf", nullptr },
    { "rm", nullptr }, { "mbox", nullptr }, { "left", nullptr }, { "right", nullptr }, { "underline", nullptr },
    { "overline", nullptr }, { "strike", nullptr }
  };//ns_latex_symbols
  
  
  /** Returns the longest symbol name that the text, starting at `pos`, starts with, or null.
   
   Symbols do not need to be separated from what follows; "#mus" is microseconds.
   */
  const LatexSymbol *latex_symbol_at( const string &text, const size_t pos )
  {
    const LatexSymbol *answer = nullptr;
    size_t answer_length = 0;
    for( const LatexSymbol &symbol : ns_latex_symbols )
    {
      const size_t length = strlen( symbol.name );
      if( (length > answer_length) && (text.compare( pos, length, symbol.name ) == 0) )
      {
        answer = &symbol;
        answer_length = length;
      }
    }//for( const LatexSymbol &symbol : ns_latex_symbols )
    
    return answer;
  }//const LatexSymbol *latex_symbol_at( const string &text, const size_t pos )
  
  
  /** The text to use in place of a symbol, when looking for words. */
  string spelled_out_symbol( const string &name )
  {
    if( name == "circ" )
      return " deg ";
    if( (name == "times") || (name == "pm") || (name == "cdot") )
      return " ";
    return " " + name + " ";
  }//string spelled_out_symbol( const string &name )
  
  
  /** Replaces the TLatex markup of the text.
   
   @param spell_out If true, symbols are replaced by their name, surrounded by spaces (except the "mu" of units becomes a "u"), and the
          same is done for the UTF-8 characters commonly used in titles, so that we only need to look for the name.
          If false, symbols are replaced with the UTF-8 character.
   */
  string replace_markup( const string &text, const bool spell_out )
  {
    string answer;
    answer.reserve( text.size() + 16 );
    
    for( size_t pos = 0; pos < text.size(); )
    {
      const char c = text[pos];
      
      if( (c == '#') || (c == '\\') )
      {
        const LatexSymbol * const symbol = latex_symbol_at( text, pos + 1 );
        if( !symbol )
        {
          // Is the "#" of, ex., "Detector #3", or something we dont know.
          if( !spell_out )
            answer += c;
          ++pos;
          continue;
        }//if( !symbol )
        
        const string name = symbol->name;
        pos += 1 + name.size();
        
        if( !symbol->character )
        {
          // These have an argument, ex. "#font[42]{text}"
          const bool has_argument = ((name == "font") || (name == "color") || (name == "scale") || (name == "kern") || (name == "lower"));
          if( has_argument && (pos < text.size()) && (text[pos] == '[') )
          {
            const size_t end_pos = text.find( ']', pos );
            if( end_pos != string::npos )
              pos = end_pos + 1;
          }
          continue;
        }//if( a formatting command )
        
        // For "30^{#circ}", the circle is already a superscript
        if( (name == "circ") && !answer.empty() && (answer.back() == '^') )
          answer.pop_back();
        
        if( !spell_out )
        {
          answer += symbol->character;
        }else if( name == "mu" )
        {
          // "#mus", "#mu s", and "#mum" are units
          const size_t next = ((pos < text.size()) && (text[pos] == ' ')) ? (pos + 1) : pos;
          const bool is_unit = ((next < text.size()) && ((text[next] == 's') || (text[next] == 'm'))
                                && (((next + 1) >= text.size()) || !is_letter( text[next+1] )));
          answer += is_unit ? " u" : " mu ";
          if( is_unit )
            pos = next;
        }else
        {
          answer += spelled_out_symbol( name );
        }
        
        continue;
      }//if( the start of a symbol )
      
      if( (c == '{') || (c == '}') )
      {
        ++pos;
        continue;
      }
      
      if( !spell_out && (c == '^') && (answer.empty() || (answer.back() == ' ') || (answer.back() == '(') || (answer.back() == '[')) )
      {
        // Is the mass number of a nuclide; ex. "^{137}Cs"
        ++pos;
        continue;
      }
      
      if( spell_out && (static_cast<unsigned char>(c) >= 0x80) )
      {
        if( text.compare( pos, 2, "\xC2\xB5" ) == 0 )  // The micro sign; is a different character than the letter mu
        {
          answer += "u";
          pos += 2;
          continue;
        }
        
        const LatexSymbol *match = nullptr;
        for( const LatexSymbol &symbol : ns_latex_symbols )
        {
          if( symbol.character && (text.compare( pos, 2, symbol.character ) == 0) )
          {
            match = &symbol;
            break;
          }
        }//for( const LatexSymbol &symbol : ns_latex_symbols )
        
        if( match )
        {
          const string name = match->name;
          answer += (name == "mu") ? string("u") : spelled_out_symbol( name );
          pos += 2;
          continue;
        }//if( match )
      }//if( a UTF-8 character that may be a symbol )
      
      answer += c;
      ++pos;
    }//for( loop over text )
    
    return answer;
  }//string replace_markup( const string &text, const bool spell_out )
  
  
  /** Splits a run of letters at changes of case; ex. "hTimeADC" to "h", "Time", and "ADC". */
  void split_case_changes( const string &run, vector<string> &words )
  {
    if( run.empty() )
      return;
    
    size_t start = 0;
    for( size_t pos = 1; pos < run.size(); ++pos )
    {
      const bool starts_word = is_upper( run[pos] )
                               && (is_lower( run[pos-1] ) || (((pos + 1) < run.size()) && is_lower( run[pos+1] )));
      if( starts_word )
      {
        words.push_back( run.substr( start, pos - start ) );
        start = pos;
      }
    }//for( loop over letters )
    
    words.push_back( run.substr( start ) );
  }//void split_case_changes( const string &run, vector<string> &words )
  
  
  /** Looks for the first energy unit, or "vs", in a run of letters.  If there is one, adds the words up to and including it to `words`,
   removes them from `run`, and returns true.
   */
  bool split_first_known( string &run, vector<string> &words )
  {
    const string lower = SpecUtils::to_lower_ascii_copy( run );
    if( (lower == "kev") || (lower == "mev") || (lower == "gev") || (lower == "ev") )
    {
      words.push_back( run );
      run.clear();
      return true;
    }
    
    for( size_t pos = 0; (pos + 2) < run.size(); ++pos )
    {
      string found;
      size_t length = 0;
      
      // Changes of case would split up "keV"; the "ee" is for electron equivalent, used for scintillators
      for( const char * const unit : { "keV", "KeV", "MeV", "GeV" } )
      {
        const bool is_equivalent = (run.compare( pos + 3, string::npos, "ee" ) == 0);
        if( (run.compare( pos, 3, unit ) == 0) && (((pos + 3) == run.size()) || !is_lower( run[pos+3] ) || is_equivalent) )
        {
          found = unit;
          length = is_equivalent ? 5 : 3;
        }
      }//for( loop over energy units )
      
      if( pos && ((run[pos] == 'v') || (run[pos] == 'V')) && (run[pos+1] == 's') && is_upper( run[pos+2] ) )
      {
        found = "vs";
        length = 2;
      }
      
      if( length )
      {
        split_case_changes( run.substr( 0, pos ), words );
        words.push_back( found );
        run.erase( 0, pos + length );
        return true;
      }
    }//for( size_t pos = 0; (pos + 2) < run.size(); ++pos )
    
    return false;
  }//bool split_first_known( string &run, vector<string> &words )
  
  
  /** Splits a run of letters into words; ex. "hEvsTime" to "h", "E", "vs", and "Time". */
  void split_letters( string run, vector<string> &words )
  {
    while( !run.empty() && split_first_known( run, words ) )
    {
    }
    split_case_changes( run, words );
  }//void split_letters( string run, vector<string> &words )
  
  
  /** A piece of text; used where we need more than just the words. */
  struct Token
  {
    enum class Type{ Word, Number, Duration, Equals, Sign, Separator };
    
    Type type;
    
    /** The word, in lower case. */
    string word;
    
    /** For numbers, or the number of seconds for durations like "1:30:00". */
    double value;
  };//struct Token
  
  
  vector<Token> tokenize( const string &input )
  {
    const string text = replace_markup( input.substr( 0, ns_max_words_text ), true );
    
    vector<Token> tokens;
    for( size_t pos = 0; pos < text.size(); )
    {
      const char c = text[pos];
      
      Token token;
      token.type = Token::Type::Separator;
      token.value = 0.0;
      
      if( is_digit( c ) || ((c == '.') && ((pos + 1) < text.size()) && is_digit( text[pos+1] )) )
      {
        // Look for something like "1:30:00", or "05:00"
        size_t end_pos = text.find_first_not_of( "0123456789:", pos );
        end_pos = (end_pos == string::npos) ? text.size() : end_pos;
        const string clock = text.substr( pos, end_pos - pos );
        if( (clock.find( ':' ) != string::npos) && (clock.back() != ':') )
        {
          try
          {
            token.value = SpecUtils::delimited_duration_string_to_seconds( clock );
            token.type = Token::Type::Duration;
            tokens.push_back( token );
            pos = end_pos;
            continue;
          }catch( std::exception & )
          {
            // Not a duration, so we'll take it as a number, followed by other things
          }
        }//if( maybe a duration )
        
        // A number, with maybe a decimal part, and maybe an exponent
        end_pos = pos;
        while( (end_pos < text.size()) && is_digit( text[end_pos] ) )
          ++end_pos;
        
        // Ex. "86,400"
        const auto digit_at = [&text]( const size_t index ) -> bool { return (index < text.size()) && is_digit( text[index] ); };
        const size_t num_first_digits = end_pos - pos;
        while( (num_first_digits >= 1) && (num_first_digits <= 3) && (c != '0') && (end_pos < text.size()) && (text[end_pos] == ',')
               && digit_at( end_pos + 1 ) && digit_at( end_pos + 2 ) && digit_at( end_pos + 3 ) && !digit_at( end_pos + 4 ) )
          end_pos += 4;
        
        // A comma may also be a decimal point, or separate a list of numbers; we cant tell, so wont use it.  Ex. "1,5" and "1.234,5"
        size_t after_decimals = end_pos;
        if( (after_decimals < text.size()) && (text[after_decimals] == '.') )
        {
          ++after_decimals;
          while( digit_at( after_decimals ) )
            ++after_decimals;
        }
        if( (after_decimals < text.size()) && (text[after_decimals] == ',') && digit_at( after_decimals + 1 ) )
        {
          while( (end_pos < text.size()) && (is_digit( text[end_pos] ) || (text[end_pos] == ',') || (text[end_pos] == '.')) )
            ++end_pos;
          tokens.push_back( token );
          pos = end_pos;
          continue;
        }//if( dont know what the comma is )
        
        if( (end_pos < text.size()) && (text[end_pos] == '.') )
        {
          ++end_pos;
          while( (end_pos < text.size()) && is_digit( text[end_pos] ) )
            ++end_pos;
        }
        if( ((end_pos + 1) < text.size()) && ((text[end_pos] == 'e') || (text[end_pos] == 'E')) )
        {
          size_t exp_pos = end_pos + 1;
          if( ((text[exp_pos] == '+') || (text[exp_pos] == '-')) && ((exp_pos + 1) < text.size()) )
            ++exp_pos;
          if( is_digit( text[exp_pos] ) )
          {
            while( (exp_pos < text.size()) && is_digit( text[exp_pos] ) )
              ++exp_pos;
            end_pos = exp_pos;
          }
        }//if( maybe an exponent )
        
        string number = text.substr( pos, end_pos - pos );
        number.erase( std::remove( begin(number), end(number), ',' ), end(number) );
        token.type = Token::Type::Number;
        if( !SpecUtils::parse_double( number.c_str(), number.size(), token.value ) || !std::isfinite(token.value) )
          token.type = Token::Type::Separator;
        tokens.push_back( token );
        pos = end_pos;
        continue;
      }//if( a number )
      
      if( is_letter( c ) )
      {
        size_t end_pos = pos;
        while( (end_pos < text.size()) && is_letter( text[end_pos] ) )
          ++end_pos;
        
        vector<string> words;
        split_letters( text.substr( pos, end_pos - pos ), words );
        for( const string &word : words )
        {
          token.type = Token::Type::Word;
          token.word = SpecUtils::to_lower_ascii_copy( word );
          tokens.push_back( token );
        }
        pos = end_pos;
        continue;
      }//if( a letter )
      
      if( (c == '=') || (c == ':') )
        token.type = Token::Type::Equals;
      else if( (c == '-') || (c == '+') )
        token.type = Token::Type::Sign;
      
      const bool keep = ((token.type != Token::Type::Separator) || (c == ',') || (c == ';'));
      if( keep )
        tokens.push_back( token );
      ++pos;
    }//for( loop over text )
    
    return tokens;
  }//vector<Token> tokenize( const string &input )
  
  
  // ---- Units and quantities ----
  
  struct UnitName
  {
    const char *name;
    Quantity quantity;
    double scale;
  };//struct UnitName
  
  // All lower case; "MeV" is a lot more likely to be written "mev" or "Mev", than someone having milli-electron volts.
  const UnitName ns_units[] = {
    { "ev", Quantity::Energy, 1.0E-3 }, { "kev", Quantity::Energy, 1.0 }, { "mev", Quantity::Energy, 1.0E3 },
    { "gev", Quantity::Energy, 1.0E6 },
    { "ps", Quantity::Time, 1.0E-12 }, { "psec", Quantity::Time, 1.0E-12 },
    { "ns", Quantity::Time, 1.0E-9 }, { "nsec", Quantity::Time, 1.0E-9 },
    { "us", Quantity::Time, 1.0E-6 }, { "usec", Quantity::Time, 1.0E-6 },
    { "ms", Quantity::Time, 1.0E-3 }, { "msec", Quantity::Time, 1.0E-3 },
    { "s", Quantity::Time, 1.0 }, { "sec", Quantity::Time, 1.0 }, { "secs", Quantity::Time, 1.0 },
    { "second", Quantity::Time, 1.0 }, { "seconds", Quantity::Time, 1.0 },
    { "min", Quantity::Time, 60.0 }, { "mins", Quantity::Time, 60.0 }, { "minute", Quantity::Time, 60.0 },
    { "minutes", Quantity::Time, 60.0 },
    { "h", Quantity::Time, 3600.0 }, { "hr", Quantity::Time, 3600.0 }, { "hrs", Quantity::Time, 3600.0 },
    { "hour", Quantity::Time, 3600.0 }, { "hours", Quantity::Time, 3600.0 },
    { "d", Quantity::Time, 86400.0 }, { "day", Quantity::Time, 86400.0 }, { "days", Quantity::Time, 86400.0 },
    { "y", Quantity::Time, 31557600.0 }, { "yr", Quantity::Time, 31557600.0 }, { "year", Quantity::Time, 31557600.0 },
    { "years", Quantity::Time, 31557600.0 },
    { "deg", Quantity::Angle, 1.0 }, { "degree", Quantity::Angle, 1.0 }, { "degrees", Quantity::Angle, 1.0 },
    { "rad", Quantity::Angle, 1.0 }, { "mrad", Quantity::Angle, 1.0 }, { "radian", Quantity::Angle, 1.0 },
    { "radians", Quantity::Angle, 1.0 },
    { "nm", Quantity::Distance, 1.0 }, { "um", Quantity::Distance, 1.0 }, { "mm", Quantity::Distance, 1.0 },
    { "cm", Quantity::Distance, 1.0 }, { "m", Quantity::Distance, 1.0 }, { "km", Quantity::Distance, 1.0 },
    { "in", Quantity::Distance, 1.0 }, { "inch", Quantity::Distance, 1.0 }, { "inches", Quantity::Distance, 1.0 },
    { "ft", Quantity::Distance, 1.0 },
    { "ch", Quantity::Channel, 1.0 }, { "chn", Quantity::Channel, 1.0 }, { "chan", Quantity::Channel, 1.0 },
    { "channel", Quantity::Channel, 1.0 }, { "channels", Quantity::Channel, 1.0 }, { "adc", Quantity::Channel, 1.0 },
    { "lsb", Quantity::Channel, 1.0 }, { "au", Quantity::Channel, 1.0 }, { "arb", Quantity::Channel, 1.0 },
    { "arbitrary", Quantity::Channel, 1.0 }, { "bin", Quantity::Channel, 1.0 }, { "bins", Quantity::Channel, 1.0 },
    { "digits", Quantity::Channel, 1.0 }, { "mv", Quantity::Channel, 1.0 }, { "v", Quantity::Channel, 1.0 },
    { "volts", Quantity::Channel, 1.0 },
    { "pc", Quantity::Other, 1.0 }, { "nc", Quantity::Other, 1.0 }, { "fc", Quantity::Other, 1.0 }
  };//ns_units
  
  
  const UnitName *find_unit( const string &lower_word )
  {
    for( const UnitName &unit : ns_units )
    {
      if( lower_word == unit.name )
        return &unit;
    }
    return nullptr;
  }//const UnitName *find_unit( const string &lower_word )
  
  
  /** Interprets the text within brackets, or after a slash, as a unit; markup must have already been replaced. */
  Unit unit_from_text( string text )
  {
    double multiplier = 1.0;
    
    // Look for something like "10^3 keV"
    const size_t power_pos = text.find( "10^" );
    if( power_pos != string::npos )
    {
      int power = 0;
      if( SpecUtils::parse_int( text.c_str() + power_pos + 3, text.size() - power_pos - 3, power ) && (power >= -12) && (power <= 12) )
      {
        multiplier = std::pow( 10.0, power );
        const size_t end_pos = text.find_first_not_of( "+-0123456789", power_pos + 3 );
        text = (end_pos == string::npos) ? string() : text.substr( end_pos );
      }
    }//if( power_pos != string::npos )
    
    SpecUtils::to_lower_ascii( text );
    SpecUtils::ireplace_all( text, ".", "" ); // "a.u.", "arb. units"
    
    // Any number is taken to be the width of the bins (ex. "0.5 keV", or "2 keV/bin")
    size_t start = 0;
    while( (start < text.size()) && !is_letter( text[start] ) )
      ++start;
    size_t end = start;
    while( (end < text.size()) && is_letter( text[end] ) )
      ++end;
    
    string word = text.substr( start, end - start );
    const string rest = SpecUtils::trim_copy( text.substr( end ) );
    
    // "keVee" is electron equivalent, and "keVnr" nuclear recoil energy
    if( (word.size() == 5) && (SpecUtils::starts_with( word, "kev" ) || SpecUtils::starts_with( word, "mev" ))
       && (SpecUtils::iends_with( word, "ee" ) || SpecUtils::iends_with( word, "nr" )) )
      word = word.substr( 0, 3 );
    
    const UnitName * const unit = word.empty() ? nullptr : find_unit( word );
    if( !unit )
      return Unit();
    
    // "MeV/c" is momentum, "GeV/c^2" mass, and "MeV/cm" stopping power; but "keV/bin" is still energy.
    if( (unit->quantity == Quantity::Energy) && !rest.empty() && (rest[0] == '/') )
    {
      const vector<string> per = SpecUtils::RootSpectra::split_words( rest );
      const UnitName * const per_unit = per.empty() ? nullptr : find_unit( per[0] );
      if( !per.empty() && ((per[0] == "c") || (per[0] == "g") || (per[0] == "mg") || (per_unit && (per_unit->quantity == Quantity::Distance))) )
        return Unit( Quantity::Other, 1.0 );
    }
    
    return Unit( unit->quantity, unit->scale * multiplier );
  }//Unit unit_from_text( string text )
  
  
  /** Finds the text within "[...]" and "(...)"; and optionally gives the text that isnt in brackets. */
  vector<string> bracketed_text( const string &text, string *outside )
  {
    vector<string> answer;
    vector<size_t> starts;
    for( size_t pos = 0; pos < text.size(); ++pos )
    {
      const char c = text[pos];
      if( (c == '[') || (c == '(') )
      {
        starts.push_back( pos );
      }else if( ((c == ']') || (c == ')')) && !starts.empty() )
      {
        answer.push_back( text.substr( starts.back() + 1, pos - starts.back() - 1 ) );
        starts.pop_back();
        if( outside )
          *outside += ' ';
      }else if( outside && starts.empty() )
      {
        *outside += c;
      }
    }//for( loop over text )
    
    return answer;
  }//vector<string> bracketed_text(...)
  
  
  // The words we look for, all in lower case; besides English there are some words of the other languages used in Western Europe and
  //  the Americas ("energ" and "nergie" are what is left of words with accents).
  const char * const ns_energy_words[] = { "energy", "energies", "energie", "energien", "energia", "energ", "nergie", "edep", "ene",
    "egamma", "ekin", "edeposit", "etot", "esum", "eraw", "ecal", "kev", "mev", "gev", "ev" };
  const char * const ns_channel_words[] = { "adc", "qdc", "mca", "pha", "channel", "channels", "chan", "chn", "ch", "amplitude", "amp",
    "pulseheight", "qlong", "kanal", "canal", "canaux" };
  const char * const ns_time_words[] = { "time", "times", "timestamp", "timestamps", "tof", "tdc", "tdiff", "elapsed", "clock",
    "sec", "seconds", "minutes", "hours", "days", "date", "lifetime", "runtime", "livetime", "realtime", "zeit", "temps", "tiempo",
    "tempo" };
  const char * const ns_angle_words[] = { "angle", "angles", "theta", "phi", "azimuth", "azimuthal", "polar", "deg", "degree",
    "degrees", "cos", "costheta", "rotation", "tilt", "rad", "radian", "radians", "winkel", "angulo" };
  const char * const ns_distance_words[] = { "distance", "dist", "position", "pos", "radius", "depth", "length", "height", "width",
    "cm", "mm", "pixel", "strip", "displacement", "row", "column", "abstand" };
  const char * const ns_other_words[] = { "charge", "multiplicity", "multiplicities", "mult", "nhits", "hits", "chi", "chisq",
    "efficiency", "eff", "ratio", "asymmetry", "momentum", "px", "py", "pz", "pt", "mass", "rapidity", "velocity", "speed", "pressure",
    "temperature", "voltage", "current", "wavelength", "frequency", "resolution", "fwhm", "psd", "psp", "residual", "residuals",
    "pull", "probability" };
  
  // In the title of an axis these are what the axis is, but in the name or title of a histogram are only part of describing it.
  const char * const ns_identifier_words[] = { "detector", "det", "detid", "crystal", "segment", "sector", "id", "index", "number",
    "run", "event", "evt", "spill", "file", "cycle", "counter", "entry", "entries", "rate", "dose", "mean", "rms" };
  
  // For the bin contents of a histogram that has energy on its axis, but isnt a spectrum.
  const char * const ns_not_counts_words[] = { "efficiency", "eff", "ratio", "resolution", "fwhm", "chi", "chisq", "residual",
    "residuals", "transmission", "attenuation", "asymmetry", "pull" };
  const char * const ns_counts_words[] = { "count", "counts", "entries", "events", "cps", "intensity", "yield", "rate" };
  
  
  /** Returns what a word of the title of an axis, or of a histogram, says about what is being plotted. */
  Quantity quantity_of_word( const vector<string> &words, const size_t index )
  {
    const string word = SpecUtils::to_lower_ascii_copy( words[index] );
    
    if( is_one_of( word, ns_energy_words ) || (words[index] == "E") || (words[index] == "dE") )
      return Quantity::Energy;
    
    if( (word == "height") && index && SpecUtils::iequals_ascii( words[index-1], "pulse" ) )
      return Quantity::Channel;
    
    if( is_one_of( word, ns_channel_words ) )
      return Quantity::Channel;
    if( is_one_of( word, ns_time_words ) )
      return Quantity::Time;
    if( is_one_of( word, ns_angle_words ) )
      return Quantity::Angle;
    if( is_one_of( word, ns_distance_words ) )
      return Quantity::Distance;
    if( is_one_of( word, ns_other_words ) )
      return Quantity::Other;
    
    return Quantity::Unknown;
  }//Quantity quantity_of_word(...)
  
  
  /** What the title of an axis is about, only looking at the words. */
  Quantity quantity_from_words( const vector<string> &words )
  {
    // Titles that are only a variable name
    if( words.size() == 1 )
    {
      if( words[0] == "e" )
        return Quantity::Energy;
      if( words[0] == "t" )
        return Quantity::Time;
    }//if( words.size() == 1 )
    
    set<Quantity> found;
    for( size_t i = 0; i < words.size(); ++i )
    {
      const Quantity quantity = quantity_of_word( words, i );
      found.insert( quantity );
      if( (quantity == Quantity::Unknown) && is_one_of( SpecUtils::to_lower_ascii_copy( words[i] ), ns_identifier_words ) )
        found.insert( Quantity::Other );
    }//for( size_t i = 0; i < words.size(); ++i )
    
    // Ex.: "Energy at 30 degrees", "Time of channel 3", and "Detector channel" are energy, time, and something else.
    for( const Quantity quantity : { Quantity::Energy, Quantity::Time, Quantity::Angle, Quantity::Distance, Quantity::Other,
                                     Quantity::Channel } )
    {
      if( found.count( quantity ) )
        return quantity;
    }
    
    return Quantity::Unknown;
  }//Quantity quantity_from_words( const vector<string> &words )
  
  
  /** If the text mentions ADC channels; but "ch3" is probably which detector it is. */
  bool mentions_channels( const string &text )
  {
    const vector<string> words = SpecUtils::RootSpectra::split_words( text );
    for( size_t i = 0; i < words.size(); ++i )
    {
      const bool then_number = (((i + 1) < words.size()) && is_digit( words[i+1][0] ));
      if( !then_number && (quantity_of_word( words, i ) == Quantity::Channel) )
        return true;
    }
    return false;
  }//bool mentions_channels( const string &text )
  
  
  /** For histograms without axis titles, returns if the name or title only says it is of something other than energy; ex. "hTime",
   "Theta distribution", or "TOF spectrum".
   
   A spectrum that isnt used, but should be, is worse than the other way around, so if there is anything else in the text, we dont use
   it; ex. "Time cut applied", "Position A", or "Angle 30 deg".
   
   @param has_other_words Set to if the text says something, but it isnt a quantity by itself.
   */
  Quantity non_energy_quantity_from_name( const string &text, bool &has_other_words )
  {
    static const char * const skipped_words[] = { "h", "hist", "histo", "histogram", "th", "the", "of", "all", "total", "raw", "single",
                                                  "events", "hit", "my", "x", "y", "z", "distribution", "spectrum", "spectra", "plot",
                                                  "profile" };
    has_other_words = false;
    
    Quantity answer = Quantity::Unknown;
    size_t num_words = 0;
    const vector<string> words = SpecUtils::RootSpectra::split_words( text );
    for( size_t i = 0; i < words.size(); ++i )
    {
      const string word = SpecUtils::to_lower_ascii_copy( words[i] );
      if( is_digit( word[0] ) || is_one_of( word, skipped_words ) || is_one_of( word, ns_identifier_words ) )
        continue;
      
      // A number after is the condition of the measurement; ex. "distance 30 cm" (but "chi2" is one word)
      const bool then_number = (((i + 1) < words.size()) && is_digit( words[i+1][0] ) && (word != "chi"));
      num_words += (then_number ? 2 : 1);
      answer = quantity_of_word( words, i );
    }//for( size_t i = 0; i < words.size(); ++i )
    
    const bool is_quantity = ((num_words == 1) && (answer != Quantity::Unknown) && (answer != Quantity::Energy)
                              && (answer != Quantity::Channel));
    has_other_words = (num_words && !is_quantity);
    
    return is_quantity ? answer : Quantity::Unknown;
  }//Quantity non_energy_quantity_from_name(...)
  
  
  string quantity_description( const Quantity quantity )
  {
    switch( quantity )
    {
      case Quantity::Unknown:  return "unknown";
      case Quantity::Energy:   return "energy";
      case Quantity::Channel:  return "channels";
      case Quantity::Time:     return "time";
      case Quantity::Angle:    return "an angle";
      case Quantity::Distance: return "a position or distance";
      case Quantity::Other:    return "something other than energy";
    }//switch( quantity )
    
    assert( 0 );
    return "unknown";
  }//string quantity_description( const Quantity quantity )
  
  
  /** Looks for an energy unit in the title or name of a histogram; ex. "Spectrum [keV]", or "hE_MeV".
   
   A unit after a number doesnt count, as it is likely an energy of the source; ex. "Response to 2.5 MeV neutrons".
   */
  Unit energy_unit_in_title( const string &text )
  {
    const vector<Token> tokens = tokenize( text );
    for( size_t i = 0; i < tokens.size(); ++i )
    {
      if( tokens[i].type != Token::Type::Word )
        continue;
      
      // "ev" in a name is a lot more likely to be short for event
      const UnitName * const unit = find_unit( tokens[i].word );
      if( !unit || (unit->quantity != Quantity::Energy) || (tokens[i].word == "ev") )
        continue;
      
      // The number may be separated by a dash; "100-keV"
      size_t prev = i;
      while( prev && (tokens[prev-1].type == Token::Type::Sign) )
        --prev;
      if( !prev || (tokens[prev-1].type != Token::Type::Number) )
        return Unit( unit->quantity, unit->scale );
    }//for( loop over tokens )
    
    return Unit();
  }//Unit energy_unit_in_title( const string &text )
  
  
  /** Uses titles like "Counts / 0.5 keV" to determine the unit of the energy axis; the number should be the width of the bins.
   
   Returns zero if this doesnt help.
   */
  double kev_per_unit_from_counts_title( const string &counts_title, const double bin_width )
  {
    const vector<Token> tokens = tokenize( counts_title );
    for( size_t i = 0; i < tokens.size(); ++i )
    {
      const UnitName * const unit = (tokens[i].type == Token::Type::Word) ? find_unit( tokens[i].word ) : nullptr;
      if( !unit || (unit->quantity != Quantity::Energy) )
        continue;
      
      const bool has_number = (i && (tokens[i-1].type == Token::Type::Number) && (tokens[i-1].value > 0.0));
      const double title_width = unit->scale * (has_number ? tokens[i-1].value : 1.0);
      for( const double scale : { 1.0, 1.0E3, 1.0E-3, 1.0E6 } )
      {
        // Numbers in titles are usually rounded
        if( fabs( bin_width*scale - title_width ) < 0.02*title_width )
          return scale;
      }
      
      return has_number ? 0.0 : unit->scale;
    }//for( loop over tokens )
    
    return 0.0;
  }//double kev_per_unit_from_counts_title(...)
  
  
  // ---- Energy axis ----
  
  /** If there is about the number of bins that is common for spectra: a power of two, or a multiple of 1000.
   
   People that count the under and overflow bins may have two more or fewer.
   */
  bool common_number_of_channels( const size_t num_bins )
  {
    if( num_bins < 254 )
      return false;
    
    for( size_t power = 256; power <= 131072; power *= 2 )
    {
      if( ((num_bins + 2) >= power) && (num_bins <= (power + 2)) )
        return true;
    }
    
    const size_t remainder = num_bins % 1000;
    return (num_bins >= 998) && ((remainder <= 2) || (remainder >= 998));
  }//bool common_number_of_channels( const size_t num_bins )
  
  
  /** If the values of the axis look like the channel numbers of a MCA. */
  bool looks_like_channel_numbers( const Axis &axis )
  {
    if( !axis.uniform() || (axis.num_bins < 510) )
      return false;
    
    const double width = (axis.upper - axis.lower) / static_cast<double>( axis.num_bins );
    return (fabs( width - 1.0 ) < 1.0E-6) && (fabs( axis.lower ) <= 1.0) && common_number_of_channels( axis.num_bins );
  }//bool looks_like_channel_numbers( const Axis &axis )
  
  
  /** The energy calibration for the bins of an axis.
   
   Throws exception if it cant be represented; e.g., the bins are too narrow for the precision of a float.
   */
  shared_ptr<const SpecUtils::EnergyCalibration> energy_calibration( const Axis &axis, const EnergyScale &scale )
  {
    const size_t num_channels = axis.num_bins;
    shared_ptr<SpecUtils::EnergyCalibration> cal = make_shared<SpecUtils::EnergyCalibration>();
    
    if( scale.source == EnergySource::Channels )
    {
      // Keep where the axis starts, if it isnt at zero
      const double width = (axis.upper - axis.lower) / static_cast<double>( num_channels );
      const double first_channel = axis.uniform() ? (axis.lower / width) : 0.0;
      const float offset = ((first_channel > -100.0) && (first_channel < 5000.0)) ? static_cast<float>( first_channel ) : 0.0f;
      cal->set_default_polynomial( num_channels, vector<float>{ offset, 1.0f }, {} );
      return cal;
    }//if( scale.source == EnergySource::Channels )
    
    vector<double> coefficients;
    if( axis.uniform() )
    {
      coefficients.push_back( axis.lower * scale.kev_per_unit );
      coefficients.push_back( (axis.upper - axis.lower) * scale.kev_per_unit / static_cast<double>( num_channels ) );
    }else
    {
      vector<double> edges = axis.edges;
      for( double &edge : edges )
        edge *= scale.kev_per_unit;
      coefficients = SpecUtils::RootSpectra::polynomial_from_edges( edges );
    }//if( axis.uniform() ) / else
    
    if( !coefficients.empty() )
    {
      try
      {
        vector<float> coefficients_f;
        for( const double value : coefficients )
          coefficients_f.push_back( static_cast<float>( value ) );
        cal->set_polynomial( num_channels, coefficients_f, {} );
        return cal;
      }catch( std::exception & )
      {
        // There are limits to where a polynomial can start, that, ex., alpha spectra from 6 to 9 MeV are not within
      }
    }//if( !coefficients.empty() )
    
    vector<float> channel_energies( num_channels + 1 );
    for( size_t i = 0; i <= num_channels; ++i )
      channel_energies[i] = static_cast<float>( axis.edge( i ) * scale.kev_per_unit );
    
    try
    {
      cal->set_lower_channel_energy( num_channels, std::move(channel_energies) );
    }catch( std::exception & )
    {
      throw runtime_error( "has energy bins that are too narrow" );
    }
    
    return cal;
  }//energy_calibration( const Axis &axis, const EnergyScale &scale )
  
  
  /** Checks for the contents not being plain counts, in which case uncertainties of the square root of the contents are not right.
   
   Geant4 always gives the sum of the weights squared, so just that it is there doesnt mean anything.
   */
  bool contents_are_counts( const Histogram &hist )
  {
    const size_t num_cells = hist.contents.size();
    for( size_t i = 0; i < num_cells; ++i )
    {
      const double content = hist.contents.at( i );
      const double rounded = std::round( content );
      const double tolerance = 1.0E-6 * std::max( 1.0, fabs(content) );
      
      // Normalized contents may be very small, so for these there isnt a tolerance
      const bool is_whole = (rounded == 0.0) ? (content == 0.0) : (fabs( content - rounded ) <= tolerance);
      if( !is_whole )
        return false;
      
      if( !hist.sum_weights_squared.empty() && (fabs( hist.sum_weights_squared.at( i ) - content ) > tolerance) )
        return false;
    }//for( size_t i = 0; i < num_cells; ++i )
    
    return true;
  }//bool contents_are_counts( const Histogram &hist )
  
  
  /** The sum of contents along the axis, for the first quarter of the axis, divided by that of the last quarter.
   
   A gamma spectrum falls by a large factor from low to high energies, while the counts versus time usually do not.
   */
  double low_to_high_ratio( const Histogram &hist, const bool along_x )
  {
    const size_t num_bins = along_x ? hist.x.num_bins : hist.y.num_bins;
    const size_t num_other = along_x ? hist.y.num_bins : hist.x.num_bins;
    const size_t quarter = std::max( size_t(1), num_bins / 4 );
    
    double low_sum = 0.0, high_sum = 0.0;
    for( size_t bin = 0; bin < num_bins; ++bin )
    {
      if( (bin >= quarter) && ((bin + quarter) < num_bins) )
        continue;
      
      double bin_sum = 0.0;
      for( size_t other = 0; other < num_other; ++other )
      {
        const double value = along_x ? hist.content( bin + 1, other + 1 ) : hist.content( other + 1, bin + 1 );
        if( std::isfinite(value) && (value > 0.0) )
          bin_sum += value;
      }
      
      if( bin < quarter )
        low_sum += bin_sum;
      if( (bin + quarter) >= num_bins )
        high_sum += bin_sum;
    }//for( size_t bin = 0; bin < num_bins; ++bin )
    
    if( low_sum <= 0.0 )
      return (high_sum > 0.0) ? 0.0 : 1.0;
    
    return low_sum / std::max( high_sum, 1.0E-6*low_sum );
  }//double low_to_high_ratio( const Histogram &hist, const bool along_x )
  
  
  // ---- Conversion of histograms to spectra ----
  
  /** One spectrum; i.e., what is needed to make a #SpecUtils::Measurement */
  struct ConvertedSpectrum
  {
    shared_ptr<const vector<float>> counts;
    double count_sum;
    float live_time;
    float real_time;
    SpecUtils::time_point_t start_time;
    string title;
  };//struct ConvertedSpectrum
  
  
  struct ConvertedHistogram
  {
    string directory;
    
    /** The remark for all the spectra; see #SpecUtils::root_histogram_remark */
    string marker_remark;
    
    /** The directory, name, and cycle. */
    string path;
    
    bool two_dimensional;
    
    /** For one dimensional histograms: if the live and real times were found in the text of the histogram. */
    bool has_times;
    
    shared_ptr<const SpecUtils::EnergyCalibration> energy_cal;
    
    vector<ConvertedSpectrum> spectra;
    
    vector<string> remarks;
    vector<string> warnings;
  };//struct ConvertedHistogram
  
  
  struct ConvertedFile
  {
    SpecUtils::RootFileSummary summary;
    vector<ConvertedHistogram> histograms;
    vector<Metadata> metadata;
    vector<string> remarks;
    vector<string> warnings;
  };//struct ConvertedFile
  
  
  /** Limits on how much more we can keep in memory. */
  struct Budget
  {
    size_t num_spectra;
    size_t num_channels;
    
    void use( const size_t spectra, const size_t channels_each )
    {
      if( (spectra > num_spectra) || (channels_each && (spectra > (num_channels / channels_each))) )
        throw runtime_error( "would take too much memory" );
      num_spectra -= spectra;
      num_channels -= spectra * channels_each;
    }
  };//struct Budget
  
  
  /** File-level remarks and warnings about a histogram start with this, so they can be removed if the histogram is; see
   #SpecUtils::keep_root_histograms.
   */
  string note_prefix( const string &histogram_path )
  {
    return in_quotes( histogram_path ) + ": ";
  }
  
  
  string describe_axis( const Axis &axis, const string &text )
  {
    const string title = SpecUtils::RootSpectra::plain_text( text );
    return (title.empty() ? string("no title") : in_quotes( title )) + ", " + std::to_string( axis.num_bins ) + " bins from "
           + format_number( axis.lower ) + " to " + format_number( axis.upper );
  }//string describe_axis( const Axis &axis, const string &text )
  
  
  void add_energy_scale_warning( const Axis &axis, const EnergyScale &scale, const string &prefix, vector<string> &warnings )
  {
    switch( scale.source )
    {
      case EnergySource::AxisTitle:
      case EnergySource::OtherText:
        break;
      
      case EnergySource::Channels:
        warnings.push_back( prefix + "is in channels, and not energy, so 1 keV per channel was used; it needs an energy calibration." );
        break;
      
      case EnergySource::Guess:
        warnings.push_back( prefix + "does not say what unit the energy is in; the axis goes up to " + format_number( axis.upper )
                            + ", so it was taken to be " + ((scale.kev_per_unit > 1.0) ? "MeV." : "keV.") );
        break;
    }//switch( scale.source )
  }//void add_energy_scale_warning(...)
  
  
  void add_content_warnings( const Histogram &hist, const double used_sum, const string &prefix, vector<string> &warnings )
  {
    if( !contents_are_counts( hist ) )
      warnings.push_back( prefix + "has weighted or normalized contents, and not plain counts, so statistical uncertainties, which"
                          " are taken to be the square root of the counts, will not be right." );
    
    double total_sum = 0.0;
    for( size_t i = 0; i < hist.contents.size(); ++i )
    {
      const double content = hist.contents.at( i );
      if( std::isfinite(content) )
        total_sum += content;
    }
    
    const double not_used = total_sum - used_sum;
    if( (not_used > 0.0) && (not_used > ns_notable_fraction*total_sum) )
      warnings.push_back( prefix + format_number( std::round( 1000.0*not_used/total_sum )/10.0 )
                          + "% of the contents are outside of the range of the histogram, and were not used." );
  }//void add_content_warnings(...)
  
  
  /** Makes the counts of a spectrum, which must be all finite. */
  shared_ptr<const vector<float>> spectrum_counts( const Histogram &hist, const bool energy_is_x, const size_t other_cell )
  {
    const size_t num_channels = energy_is_x ? hist.x.num_bins : hist.y.num_bins;
    shared_ptr<vector<float>> counts = make_shared<vector<float>>( num_channels );
    for( size_t i = 0; i < num_channels; ++i )
      (*counts)[i] = static_cast<float>( energy_is_x ? hist.content( i + 1, other_cell ) : hist.content( other_cell, i + 1 ) );
    return counts;
  }//shared_ptr<const vector<float>> spectrum_counts(...)
  
  
  /** Checks the contents can be a spectrum, or throws exception with why not.
   
   @param row_sums Will be set to the sum of the contents for each bin of the non-energy axis.
   */
  void check_contents( const Histogram &hist, const bool energy_is_x, vector<double> &row_sums )
  {
    const Axis &energy_axis = energy_is_x ? hist.x : hist.y;
    const size_t num_rows = (hist.num_dimensions == 1) ? size_t(1) : (energy_is_x ? hist.y.num_bins : hist.x.num_bins);
    const size_t first_row = (hist.num_dimensions == 1) ? 0 : 1;
    
    double positive_sum = 0.0, negative_sum = 0.0;
    row_sums.assign( num_rows, 0.0 );
    for( size_t row = 0; row < num_rows; ++row )
    {
      for( size_t i = 1; i <= energy_axis.num_bins; ++i )
      {
        const double value = energy_is_x ? hist.content( i, row + first_row ) : hist.content( row + first_row, i );
        if( !std::isfinite(value) || (fabs(value) > 1.0E30) )
          throw runtime_error( "has contents that are not valid numbers" );
        row_sums[row] += value;
        ((value > 0.0) ? positive_sum : negative_sum) += value;
      }//for( loop over energy bins )
    }//for( size_t row = 0; row < num_rows; ++row )
    
    if( (positive_sum == 0.0) && (negative_sum == 0.0) )
      throw runtime_error( "is empty" );
    
    // Some negative bins are fine, as the background may have been subtracted
    if( -negative_sum > 0.5*positive_sum )
      throw runtime_error( "has mostly negative contents" );
  }//void check_contents(...)
  
  
  double seconds_since_1970( const SpecUtils::time_point_t &time )
  {
    return 1.0E-6 * static_cast<double>( chrono::duration_cast<chrono::microseconds>( time.time_since_epoch() ).count() );
  }
  
  
  /** Finds when the time axis starts, for axes that are a date and time.
   
   @param file_time When the file was created, in seconds since 1970.
   @param seconds_per_unit May be changed, if the unit wasnt given and values are, ex., milliseconds since 1970.
   @param offset Set to the seconds since 1970 of an axis value of zero.
   @param used_root_default Set to if the file doesnt say what the axis is relative to, so the default of ROOT was used.
   @returns if the axis is a date and time.
   */
  bool is_absolute_time( const Axis &axis, const bool unit_given, const double file_time, double &seconds_per_unit, double &offset,
                         bool &used_root_default )
  {
    offset = 0.0;
    used_root_default = false;
    
    const auto in_range = [&axis]( const double scale, const double start ) -> bool {
      return ((axis.lower*scale + start) >= ns_min_unix_time) && ((axis.upper*scale + start) <= ns_max_unix_time);
    };//in_range lambda
    
    // The format may have what the values are relative to, ex. "%H:%M%F1995-01-01 00:00:00s0"
    const size_t date_pos = axis.time_format.find( "%F" );
    if( axis.time_display && (date_pos != string::npos) )
    {
      const size_t date_length = 19;
      const string date_text = axis.time_format.substr( date_pos + 2, date_length );
      const double seconds = seconds_since_1970( SpecUtils::time_from_string( date_text ) );
      if( in_range( seconds_per_unit, seconds ) )
      {
        offset = seconds;
        return true;
      }
    }//if( the format has a date )
    
    // Without a date in the format, values are relative to the default of ROOT; but programs often change this default to 1970, which isnt
    //  saved to the file.  The two are 25 years apart, so we can tell which it is from when the file was created (some measurements go on
    //  after this).  An axis that starts soon after 1995 is just of the time since the start of the measurement.
    if( axis.time_display && (date_pos == string::npos) )
    {
      const double one_year = 31557600.0;
      const double start = axis.lower*seconds_per_unit + ns_root_time_offset;
      if( (start >= ns_min_root_file_time) && (start <= (file_time + one_year)) && in_range( seconds_per_unit, ns_root_time_offset ) )
      {
        offset = ns_root_time_offset;
        used_root_default = true;
        return true;
      }
    }//if( values may be relative to the default of ROOT )
    
    if( in_range( seconds_per_unit, 0.0 ) )
      return true;
    
    if( !unit_given )
    {
      for( const double scale : { 1.0E-3, 1.0E-6, 1.0E-9 } )
      {
        if( in_range( scale, 0.0 ) )
        {
          seconds_per_unit = scale;
          return true;
        }
      }//for( loop over units of time )
    }//if( !unit_given )
    
    return false;
  }//bool is_absolute_time(...)
  
  
  ConvertedHistogram convert_1d( const Histogram &hist, const bool keep_spectra, Budget &budget )
  {
    ConvertedHistogram answer;
    answer.directory = hist.directory;
    answer.path = hist.path();
    answer.marker_remark = SpecUtils::root_histogram_remark( hist.class_name, answer.path );
    answer.two_dimensional = false;
    
    const HistogramText text = SpecUtils::RootSpectra::histogram_text( hist );
    
    if( text.x_title.empty() )
    {
      // Names are short, so are easily misunderstood (ex. "hPt" for a platinum foil, and not transverse momentum); so if the title says
      //  something else, and the number of bins is as for a spectrum, we'll go with that.
      bool title_has_words = false, name_has_words = false;
      Quantity quantity = non_energy_quantity_from_name( text.main_title, title_has_words );
      if( (quantity == Quantity::Unknown) && !(title_has_words && common_number_of_channels( hist.x.num_bins )) )
        quantity = non_energy_quantity_from_name( hist.name, name_has_words );
      if( quantity != Quantity::Unknown )
        throw runtime_error( "is of " + quantity_description( quantity ) );
    }//if( text.x_title.empty() )
    
    // Ex., efficiency versus energy; but "Counts (efficiency corrected)" is fine
    bool says_counts = false, says_not_counts = false;
    for( const string &word : SpecUtils::RootSpectra::split_words( text.y_title ) )
    {
      const string lower = SpecUtils::to_lower_ascii_copy( word );
      says_counts = (says_counts || is_one_of( lower, ns_counts_words ));
      says_not_counts = (says_not_counts || is_one_of( lower, ns_not_counts_words ));
    }
    if( says_not_counts && !says_counts )
      throw runtime_error( "does not have counts as its contents" );
    
    const EnergyScale scale = SpecUtils::RootSpectra::energy_scale( hist.x, text.x_title, { text.main_title, hist.name }, text.y_title );
    if( !scale.usable )
      throw runtime_error( scale.problem );
    
    vector<double> row_sums;
    check_contents( hist, true, row_sums );
    
    answer.energy_cal = energy_calibration( hist.x, scale );
    
    const string prefix = note_prefix( answer.path );
    
    ConvertedSpectrum spectrum;
    spectrum.count_sum = row_sums[0];
    spectrum.live_time = spectrum.real_time = static_cast<float>( ns_nominal_time );
    spectrum.start_time = SpecUtils::time_point_t{};
    
    double live_time = 0.0, real_time = 0.0;
    answer.has_times = false;
    for( const string &source : { hist.title, hist.name, hist.x.title, hist.y.title } )
    {
      if( !answer.has_times && SpecUtils::RootSpectra::times_from_text( source, live_time, real_time ) )
      {
        answer.has_times = true;
        spectrum.live_time = static_cast<float>( (live_time > 0.0) ? live_time : real_time );
        spectrum.real_time = static_cast<float>( (real_time > 0.0) ? real_time : live_time );
      }
    }//for( loop over places the times could be given )
    
    const string title = SpecUtils::RootSpectra::plain_text( text.main_title );
    spectrum.title = title.empty() ? hist.name : title;
    
    const string x_title = SpecUtils::RootSpectra::plain_text( text.x_title );
    const string y_title = SpecUtils::RootSpectra::plain_text( text.y_title );
    if( !x_title.empty() )
      answer.remarks.push_back( "X-axis title: " + x_title );
    if( !y_title.empty() )
      answer.remarks.push_back( "Y-axis title: " + y_title );
    
    add_energy_scale_warning( hist.x, scale, prefix, answer.warnings );
    add_content_warnings( hist, row_sums[0], prefix, answer.warnings );
    
    budget.use( 1, hist.x.num_bins );
    if( keep_spectra )
    {
      spectrum.counts = spectrum_counts( hist, true, 0 );
      answer.spectra.push_back( spectrum );
    }//if( keep_spectra )
    
    return answer;
  }//ConvertedHistogram convert_1d(...)
  
  
  /** @param file_time When the file was created, in seconds since 1970. */
  ConvertedHistogram convert_2d( const Histogram &hist, const double file_time, const bool keep_spectra, Budget &budget )
  {
    ConvertedHistogram answer;
    answer.directory = hist.directory;
    answer.path = hist.path();
    answer.marker_remark = SpecUtils::root_histogram_remark( hist.class_name, answer.path );
    answer.two_dimensional = true;
    answer.has_times = true;
    
    const AxisChoice choice = SpecUtils::RootSpectra::choose_energy_axis( hist );
    if( !choice.usable )
      throw runtime_error( choice.problem );
    
    vector<double> row_sums;
    check_contents( hist, choice.energy_is_x, row_sums );
    
    const Axis &energy_axis = choice.energy_is_x ? hist.x : hist.y;
    const Axis &other_axis = choice.energy_is_x ? hist.y : hist.x;
    const string energy_axis_name = choice.energy_is_x ? "x-axis" : "y-axis";
    const string other_axis_name = choice.energy_is_x ? "y-axis" : "x-axis";
    const size_t num_rows = other_axis.num_bins;
    assert( row_sums.size() == num_rows );
    
    answer.energy_cal = energy_calibration( energy_axis, choice.energy );
    
    const HistogramText text = SpecUtils::RootSpectra::histogram_text( hist );
    const string prefix = note_prefix( answer.path );
    const string plain_title = SpecUtils::RootSpectra::plain_text( text.main_title );
    const string title = plain_title.empty() ? hist.name : plain_title;
    
    // An axis that has nothing to say what it is, is usually time.
    const bool assumed_time = ((choice.other_quantity == Quantity::Unknown) && choice.other_text.empty());
    const bool is_time = (assumed_time || (choice.other_quantity == Quantity::Time));
    double seconds_per_unit = is_time ? choice.seconds_per_unit : 1.0;
    double time_offset = 0.0;
    bool used_root_default_time = false;
    const bool absolute_time = is_time && is_absolute_time( other_axis, choice.time_unit_given, file_time, seconds_per_unit, time_offset,
                                                            used_root_default_time );
    
    vector<double> row_times( num_rows, ns_nominal_time );
    bool time_from_bins = is_time;
    for( size_t row = 0; time_from_bins && (row < num_rows); ++row )
    {
      row_times[row] = seconds_per_unit * (other_axis.edge( row + 1 ) - other_axis.edge( row ));
      time_from_bins = (row_times[row] >= ns_min_dwell_time) && (row_times[row] <= ns_max_time);
    }
    if( !time_from_bins )
      row_times.assign( num_rows, ns_nominal_time );
    
    const size_t num_rows_kept = time_from_bins ? SpecUtils::RootSpectra::num_rows_with_data( row_sums, row_times ) : num_rows;
    
    
    // Remarks and warnings are for the whole file, as there may be thousands of rows
    answer.remarks.push_back( prefix + hist.class_name + (title.empty() ? string() : (" titled " + in_quotes( title ))) );
    answer.remarks.push_back( prefix + "energy is the " + energy_axis_name + " (" + describe_axis( energy_axis, choice.energy_text )
                              + "); this was decided from " + choice.reason );
    answer.remarks.push_back( prefix + "each spectrum is a bin of the " + other_axis_name + " ("
                              + describe_axis( other_axis, choice.other_text ) + ")"
                              + (time_from_bins ? ", with the width of the bin used as the live and real time"
                                                : ", with one second used as the live and real time") );
    if( num_rows_kept != num_rows )
      answer.remarks.push_back( prefix + "the last " + std::to_string( num_rows - num_rows_kept ) + " of the " + std::to_string( num_rows )
                                + " time bins are empty, and were not used, as the measurement seems to have ended before them" );
    
    if( !choice.certain )
      answer.warnings.push_back( prefix + "does not make clear which axis is energy; the " + energy_axis_name + " was used, from "
                                 + choice.reason + "." );
    add_energy_scale_warning( energy_axis, choice.energy, prefix, answer.warnings );
    if( assumed_time )
      answer.warnings.push_back( prefix + "does not say what the " + other_axis_name + " is; it was taken to be time, in seconds." );
    else if( is_time && !choice.time_unit_given && !absolute_time && time_from_bins )
      answer.warnings.push_back( prefix + "does not give the unit of time; it was taken to be seconds." );
    if( used_root_default_time )
      answer.warnings.push_back( prefix + "does not say what its times are relative to, so the default of ROOT, 1995-01-01, was used." );
    if( is_time && !time_from_bins )
      answer.warnings.push_back( prefix + "has time bins that are too short (or long) to be the time measured for, so one second was"
                                 " used as the live and real time of each." );
    
    double used_sum = 0.0;
    for( const double sum : row_sums )
      used_sum += sum;
    add_content_warnings( hist, used_sum, prefix, answer.warnings );
    
    const string other_title = choice.other_text.empty() ? other_axis_name.substr( 0, 1 )
                                                         : SpecUtils::RootSpectra::plain_text( choice.other_text );
    
    // Each row also has its own copy of the text
    const size_t text_size = answer.marker_remark.size() + (is_time ? title.size() : other_title.size());
    budget.use( num_rows_kept, energy_axis.num_bins + text_size/sizeof(float) );
    
    if( !keep_spectra )
      return answer;
    
    answer.spectra.reserve( num_rows_kept );
    for( size_t row = 0; row < num_rows_kept; ++row )
    {
      ConvertedSpectrum spectrum;
      spectrum.count_sum = row_sums[row];
      spectrum.live_time = spectrum.real_time = static_cast<float>( row_times[row] );
      spectrum.start_time = SpecUtils::time_point_t{};
      if( absolute_time )
      {
        const double start_seconds = time_offset + seconds_per_unit*other_axis.edge( row );
        spectrum.start_time += chrono::microseconds( static_cast<int64_t>( std::round( 1.0E6 * start_seconds ) ) );
      }
      
      // Titles are the same for all times, so they will be used for the sum of spectra as well; for anything else, the value is not
      //  shown anywhere else.
      if( is_time )
        spectrum.title = title;
      else
        spectrum.title = other_title + " = " + format_number( other_axis.edge( row ) ) + " to " + format_number( other_axis.edge( row + 1 ) );
      
      spectrum.counts = spectrum_counts( hist, choice.energy_is_x, row + 1 );
      answer.spectra.push_back( spectrum );
    }//for( size_t row = 0; row < num_rows_kept; ++row )
    
    return answer;
  }//ConvertedHistogram convert_2d(...)
  
  
  /** Uses live and real times saved as separate objects in the file, for the histograms that dont have the times in their title.
   
   For each histogram its own directory is checked first, and then the ones containing it.
   */
  void use_times_from_metadata( ConvertedFile &file )
  {
    struct Times
    {
      double live_time;
      double real_time;
      bool conflicting;
    };//struct Times
    
    map<string,Times> directory_times;
    for( const Metadata &data : file.metadata )
    {
      // The name may have all we need, "live_time"; or the text may, "Live Time: 300 s"
      double live_time = 0.0, real_time = 0.0;
      if( !SpecUtils::RootSpectra::times_from_text( data.name + " = " + data.value, live_time, real_time )
         && !SpecUtils::RootSpectra::times_from_text( data.value, live_time, real_time ) )
        continue;
      
      const map<string,Times>::iterator pos = directory_times.find( data.directory );
      if( pos == end(directory_times) )
      {
        Times times;
        times.live_time = live_time;
        times.real_time = real_time;
        times.conflicting = false;
        directory_times[data.directory] = times;
        continue;
      }//if( first time given for this directory )
      
      // If there are different live times (ex. for each detector), we cant tell which is for which histogram
      Times &times = pos->second;
      const auto combine = [&times]( double &current, const double other ){
        if( other <= 0.0 )
          return;
        if( (current > 0.0) && (current != other) )
          times.conflicting = true;
        current = other;
      };//combine lambda
      combine( times.live_time, live_time );
      combine( times.real_time, real_time );
    }//for( const Metadata &data : file.metadata )
    
    if( directory_times.empty() )
      return;
    
    // The live time can not be longer than the real time, so we must have misunderstood something
    for( pair<const string,Times> &dir_times : directory_times )
    {
      Times &times = dir_times.second;
      if( (times.real_time > 0.0) && (times.live_time > 1.001*times.real_time) )
        times.conflicting = true;
    }
    
    for( ConvertedHistogram &hist : file.histograms )
    {
      if( hist.has_times )
        continue;
      
      string directory = hist.directory;
      while( true )
      {
        const map<string,Times>::const_iterator pos = directory_times.find( directory );
        if( pos != end(directory_times) )
        {
          if( !pos->second.conflicting )
          {
            const double live_time = pos->second.live_time, real_time = pos->second.real_time;
            for( ConvertedSpectrum &spectrum : hist.spectra )
            {
              spectrum.live_time = static_cast<float>( (live_time > 0.0) ? live_time : real_time );
              spectrum.real_time = static_cast<float>( (real_time > 0.0) ? real_time : live_time );
            }
            hist.has_times = true;
          }//if( !pos->second.conflicting )
          break;
        }//if( pos != end(directory_times) )
        
        if( directory.empty() )
          break;
        const size_t slash_pos = directory.rfind( '/' );
        directory = (slash_pos == string::npos) ? string() : directory.substr( 0, slash_pos );
      }//while( true )
    }//for( ConvertedHistogram &hist : file.histograms )
  }//void use_times_from_metadata( ConvertedFile &file )
  
  
  /** If multiple one dimensional histograms have the same title, adds where the histogram was in the file, so they can be told apart. */
  void make_titles_unique( vector<ConvertedHistogram> &histograms )
  {
    map<string,size_t> num_with_title;
    for( const ConvertedHistogram &hist : histograms )
    {
      if( !hist.two_dimensional && !hist.spectra.empty() )
        num_with_title[hist.spectra.front().title] += 1;
    }
    
    for( ConvertedHistogram &hist : histograms )
    {
      if( hist.two_dimensional || hist.spectra.empty() )
        continue;
      string &title = hist.spectra.front().title;
      if( num_with_title[title] > 1 )
        title += " (" + hist.path + ")";
    }//for( ConvertedHistogram &hist : histograms )
  }//void make_titles_unique( vector<ConvertedHistogram> &histograms )
  
  
  bool is_tree( const string &class_name )
  {
    return (class_name == "TTree") || (class_name == "TNtuple") || (class_name == "TNtupleD") || (class_name == "TChain")
           || SpecUtils::icontains( class_name, "RNTuple" );
  }//bool is_tree( const string &class_name )
  
  
  /** Reads the file, and makes what can be into spectra.
   
   @param keep_spectra If false, `ConvertedFile::histograms` will be empty; e.g., if just wanting to know what is in the file.
   
   Throws exception if it isnt a ROOT file.
   */
  ConvertedFile convert_root_file( istream &input, const bool keep_spectra )
  {
    using SpecUtils::RootHistograms::Key;
    using SpecUtils::RootHistograms::ReadObjects;
    using SpecUtils::RootHistograms::ObjectKind;
    
    ConvertedFile answer;
    SpecUtils::RootHistograms::File file( input );
    
    answer.summary.is_root_file = true;
    
    answer.remarks.push_back( "ROOT file version " + file.version_string()
                              + (file.creation_time().empty() ? string() : (", created " + file.creation_time())) );
    if( file.was_recovered() )
      answer.warnings.push_back( "The ROOT file was not closed by the program writing it, so it may not have all the histograms, or not"
                                 " their final contents." );
    
    Budget budget;
    budget.num_spectra = ns_max_num_spectra;
    budget.num_channels = ns_max_total_channels;
    
    // The creation time is the local time of wherever that was, but we dont need it to be that accurate.
    const SpecUtils::time_point_t created = file.creation_time().empty() ? SpecUtils::time_point_t{}
                                                                         : SpecUtils::time_from_string( file.creation_time() );
    const double file_time = seconds_since_1970( SpecUtils::is_special( created )
                                                 ? chrono::time_point_cast<chrono::microseconds>( chrono::system_clock::now() )
                                                 : created );
    
    const size_t max_reasons = 8, max_names = 4;
    size_t num_metadata_read = 0, num_list_metadata = 0, num_looked_at = 0;
    bool too_many_histograms = false;
    
    // There may be a lot of problems, so only the ones we will use are kept
    size_t num_read_problems = 0;
    vector<string> read_problems;
    const auto add_read_problems = [&]( const vector<string> &problems ){
      num_read_problems += problems.size();
      for( size_t i = 0; (i < problems.size()) && (read_problems.size() < max_reasons); ++i )
        read_problems.push_back( problems[i] );
    };//add_read_problems lambda
    add_read_problems( file.problems() );
    
    // The histograms not used, grouped by why not.  The vector is to keep the order.
    struct NotUsed
    {
      size_t num_histograms = 0;
      vector<string> first_names;
    };//struct NotUsed
    vector<string> not_used_reasons;
    map<string,NotUsed> not_used;
    
    for( const Key &key : file.keys() )
    {
      const ObjectKind kind = SpecUtils::RootHistograms::object_kind( key.class_name );
      switch( kind )
      {
        case ObjectKind::Other:
          if( is_tree( key.class_name ) )
            answer.summary.num_trees += 1;
          else
            answer.summary.other_objects[key.class_name] += 1;
          continue;
        
        case ObjectKind::Metadata:
          answer.summary.other_objects[key.class_name] += 1;
          if( (key.object_size > ns_max_metadata_size) || (num_metadata_read >= ns_max_metadata_objects) )
            continue;
          num_metadata_read += 1;
          break;
        
        case ObjectKind::Container:
          answer.summary.other_objects[key.class_name] += 1;
          break;
        
        case ObjectKind::Histogram:
          answer.summary.num_histograms += 1;  // Counted here, in case it cant be read
          break;
      }//switch( kind of object )
      
      if( (num_looked_at >= ns_max_num_histograms) && (kind != ObjectKind::Metadata) )
      {
        too_many_histograms = true;
        continue;
      }
      
      ReadObjects objects = file.read( key );
      
      add_read_problems( objects.problems );
      for( Metadata &data : objects.metadata )
      {
        if( kind == ObjectKind::Container )
        {
          if( num_list_metadata >= ns_max_metadata_objects )
            break;
          num_list_metadata += 1;
        }
        answer.metadata.push_back( std::move(data) );
      }//for( Metadata &data : objects.metadata )
      
      for( const pair<const string,size_t> &name_count : objects.other_objects )
      {
        if( is_tree( name_count.first ) )
          answer.summary.num_trees += name_count.second;
        else
          answer.summary.other_objects[name_count.first] += name_count.second;
      }
      
      if( kind == ObjectKind::Container )
        answer.summary.num_histograms += objects.histograms.size();
      for( shared_ptr<const Histogram> &hist : objects.histograms )
      {
        if( num_looked_at >= ns_max_num_histograms )
        {
          too_many_histograms = true;
          break;
        }
        num_looked_at += 1;
        
        try
        {
          assert( hist );
          ConvertedHistogram converted = (hist->num_dimensions == 2) ? convert_2d( *hist, file_time, keep_spectra, budget )
                                                                     : convert_1d( *hist, keep_spectra, budget );
          if( keep_spectra )
            answer.histograms.push_back( std::move(converted) );
          answer.summary.num_usable += 1;
        }catch( std::exception &e )
        {
          NotUsed &info = not_used[e.what()];
          if( info.num_histograms == 0 )
            not_used_reasons.push_back( e.what() );
          info.num_histograms += 1;
          if( info.first_names.size() < max_names )
            info.first_names.push_back( hist->path() );
        }//try / catch
        
        // There may be a lot of histograms, so free up the memory when we can
        hist.reset();
      }//for( shared_ptr<const Histogram> &hist : objects.histograms )
    }//for( const Key &key : file.keys() )
    
    use_times_from_metadata( answer );
    make_titles_unique( answer.histograms );
    
    
    if( too_many_histograms )
      answer.summary.problems.push_back( "There are too many histograms in the file; only the first "
                                         + std::to_string( ns_max_num_histograms ) + " were looked at." );
    
    // Summarize the problems, without making a list of hundreds of histograms
    for( size_t i = 0; i < not_used_reasons.size(); ++i )
    {
      if( i >= max_reasons )
      {
        answer.summary.problems.push_back( "Some other histograms were also not used." );
        break;
      }
      
      const NotUsed &info = not_used[not_used_reasons[i]];
      string message = "Not used: ";
      for( size_t name_index = 0; name_index < info.first_names.size(); ++name_index )
        message += (name_index ? ", " : "") + in_quotes( info.first_names[name_index] );
      if( info.num_histograms > info.first_names.size() )
        message += ", and " + std::to_string( info.num_histograms - info.first_names.size() ) + " more";
      message += " - " + not_used_reasons[i];
      answer.summary.problems.push_back( message );
    }//for( size_t i = 0; i < not_used_reasons.size(); ++i )
    
    for( const string &problem : read_problems )
      answer.summary.problems.push_back( "Could not read: " + problem );
    if( num_read_problems > read_problems.size() )
      answer.summary.problems.push_back( "There were " + std::to_string( num_read_problems - read_problems.size() )
                                         + " more problems reading the file." );
    
    answer.warnings.insert( end(answer.warnings), begin(answer.summary.problems), end(answer.summary.problems) );
    
    
    size_t num_metadata_remarks = 0;
    for( const Metadata &data : answer.metadata )
    {
      // Geant4 saves the axis titles again in objects with names like this
      if( data.value.empty() || SpecUtils::starts_with( data.name, "annotations_" ) )
        continue;
      
      if( num_metadata_remarks >= ns_max_metadata_remarks )
        break;
      num_metadata_remarks += 1;
      
      string value = SpecUtils::RootSpectra::plain_text( data.value );
      if( value.size() > ns_max_metadata_remark_size )
      {
        SpecUtils::utf8_limit_str_size( value, ns_max_metadata_remark_size );
        value += "...";
      }
      answer.remarks.push_back( "ROOT object " + in_quotes( data.directory + (data.directory.empty() ? "" : "/") + data.name ) + ": " + value );
    }//for( const Metadata &data : answer.metadata )
    
    return answer;
  }//ConvertedFile convert_root_file( istream &input, const bool keep_spectra )
  
  
  /** All the remarks that say a spectrum is from a histogram; there will be more than one if it is a sum of multiple histograms. */
  vector<string> histogram_remarks( const SpecUtils::Measurement &meas )
  {
    vector<string> answer;
    for( const string &remark : meas.remarks() )
    {
      if( SpecUtils::starts_with( remark, ns_histogram_remark_prefix ) )
        answer.push_back( remark );
    }
    return answer;
  }//vector<string> histogram_remarks( const SpecUtils::Measurement &meas )
  
  
  bool is_2d_histogram_remark( const string &remark )
  {
    const size_t prefix_length = strlen( ns_histogram_remark_prefix );
    assert( remark.size() >= prefix_length );
    return (remark.compare( prefix_length, 3, "TH2" ) == 0);
  }
}//namespace


namespace SpecUtils
{
std::string root_histogram_remark( const std::string &class_name, const std::string &path )
{
  return ns_histogram_remark_prefix + class_name + " " + in_quotes( path );
}


std::string root_histogram_remark( const Measurement &meas )
{
  const vector<string> remarks = histogram_remarks( meas );
  return remarks.empty() ? string() : remarks.front();
}


bool RootHistogramSamples::is_time_series() const
{
  return two_dimensional && (sample_numbers.size() >= ns_min_time_series_rows);
}


std::vector<RootHistogramSamples> root_histogram_samples( const SpecFile &file )
{
  vector<RootHistogramSamples> answer;
  map<string,size_t> remark_to_index;
  
  const size_t num_measurements = file.num_measurements();
  for( size_t i = 0; i < num_measurements; ++i )
  {
    const shared_ptr<const Measurement> meas = file.measurement_at_index( i );
    const string remark = meas ? root_histogram_remark( *meas ) : string();
    if( remark.empty() )
      continue;
    
    const map<string,size_t>::const_iterator pos = remark_to_index.find( remark );
    if( pos != end(remark_to_index) )
    {
      answer[pos->second].sample_numbers.insert( meas->sample_number() );
      continue;
    }
    
    RootHistogramSamples samples;
    samples.remark = remark;
    samples.two_dimensional = is_2d_histogram_remark( remark );
    samples.sample_numbers.insert( meas->sample_number() );
    
    // The remark is like: ROOT histogram: TH2D "run12/hEnergyVsTime;1"
    const size_t class_start = strlen( ns_histogram_remark_prefix );
    const size_t path_start = remark.find( " \"", class_start );
    const size_t path_end = remark.rfind( '"' );
    if( path_start != string::npos )
    {
      samples.class_name = remark.substr( class_start, path_start - class_start );
      if( path_end > (path_start + 2) )
        samples.path = remark.substr( path_start + 2, path_end - path_start - 2 );
    }
    
    remark_to_index[remark] = answer.size();
    answer.push_back( samples );
  }//for( size_t i = 0; i < num_measurements; ++i )
  
  return answer;
}//root_histogram_samples( const SpecFile &file )


void keep_root_histograms( SpecFile &file, const std::set<std::string> &remarks_to_keep )
{
  const vector<shared_ptr<const Measurement>> measurements = file.measurements();
  
  vector<shared_ptr<const Measurement>> to_remove;
  for( const shared_ptr<const Measurement> &meas : measurements )
  {
    if( !meas || !remarks_to_keep.count( root_histogram_remark( *meas ) ) )
      to_remove.push_back( meas );
  }
  
  if( to_remove.size() == measurements.size() )
    throw runtime_error( "keep_root_histograms: no spectra would be left" );
  
  if( to_remove.empty() )
    return;
  
  const size_t max_names = 20;
  size_t num_kept = 0;
  string kept_names;
  set<string> removed_prefixes;
  for( const RootHistogramSamples &hist : root_histogram_samples( file ) )
  {
    if( !remarks_to_keep.count( hist.remark ) )
    {
      removed_prefixes.insert( note_prefix( hist.path ) );
      continue;
    }
    
    num_kept += 1;
    if( num_kept <= max_names )
      kept_names += (kept_names.empty() ? "" : ", ") + in_quotes( hist.path );
  }//for( loop over histograms in the file )
  
  if( num_kept > max_names )
    kept_names += ", and " + std::to_string( num_kept - max_names ) + " more";
  
  const auto without_removed = [&removed_prefixes]( const vector<string> &notes ) -> vector<string> {
    vector<string> answer;
    for( const string &note : notes )
    {
      // The name of the histogram may also have what ends the prefix in it
      bool is_removed = false;
      for( size_t pos = note.find( "\": " ); !is_removed && (pos != string::npos); pos = note.find( "\": ", pos + 1 ) )
        is_removed = (removed_prefixes.count( note.substr( 0, pos + 3 ) ) != 0);
      if( !is_removed )
        answer.push_back( note );
    }//for( const string &note : notes )
    return answer;
  };//without_removed lambda
  
  // The remarks are part of what the UUID is made from, so by listing the histograms, two histograms that have the same number of counts
  //  (ex., the same data with different axes) will not get the same UUID.
  vector<string> remarks = without_removed( file.remarks() );
  remarks.push_back( "Histograms of the ROOT file that were opened: " + kept_names );
  const vector<string> warnings = without_removed( file.parse_warnings() );
  
  file.set_remarks( remarks );
  file.set_parse_warnings( warnings );
  file.set_uuid( "" );
  file.remove_measurements( to_remove );  // This calls cleanup_after_load(...), which will create the new UUID
}//void keep_root_histograms(...)


RootTimeSeries root_time_series_status( const SpecFile &file )
{
  const size_t num_measurements = file.num_measurements();
  if( !num_measurements )
    return RootTimeSeries::NotRootHistograms;
  
  bool same_histogram = true;
  string first_remark;
  for( size_t i = 0; i < num_measurements; ++i )
  {
    const shared_ptr<const Measurement> meas = file.measurement_at_index( i );
    const vector<string> remarks = meas ? histogram_remarks( *meas ) : vector<string>();
    if( remarks.empty() )
      return RootTimeSeries::NotRootHistograms;
    
    if( i == 0 )
      first_remark = remarks.front();
    same_histogram = (same_histogram && (remarks.size() == 1) && (remarks.front() == first_remark));
  }//for( size_t i = 0; i < num_measurements; ++i )
  
  const bool is_series = (same_histogram && is_2d_histogram_remark( first_remark ) && (num_measurements >= ns_min_time_series_rows));
  
  return is_series ? RootTimeSeries::Yes : RootTimeSeries::No;
}//RootTimeSeries root_time_series_status( const SpecFile &file )


RootFileSummary::RootFileSummary()
  : is_root_file( false ), num_histograms( 0 ), num_usable( 0 ), num_trees( 0 ), other_objects(), problems()
{
}


RootFileSummary summarize_root_file( std::istream &input )
{
  RootFileSummary answer;
  
  if( !input.good() )
    return answer;
  
  const istream::pos_type orig_pos = input.tellg();
  
  try
  {
    answer.is_root_file = RootHistograms::is_root_file( input );
    if( answer.is_root_file )
      answer = convert_root_file( input, false ).summary;
  }catch( std::exception &e )
  {
    answer.problems.push_back( e.what() );
  }//try / catch
  
  input.clear();
  input.seekg( orig_pos, ios::beg );
  
  return answer;
}//RootFileSummary summarize_root_file( std::istream &input )


namespace RootSpectra
{
std::string plain_text( const std::string &tlatex )
{
  return SpecUtils::trim_copy( replace_markup( tlatex, false ) );
}


std::vector<std::string> split_words( const std::string &input )
{
  const string text = replace_markup( input.substr( 0, ns_max_words_text ), true );
  
  vector<string> words;
  for( size_t pos = 0; pos < text.size(); )
  {
    size_t end_pos = pos;
    if( is_digit( text[pos] ) )
    {
      while( (end_pos < text.size()) && is_digit( text[end_pos] ) )
        ++end_pos;
      words.push_back( text.substr( pos, end_pos - pos ) );
    }else if( is_letter( text[pos] ) )
    {
      while( (end_pos < text.size()) && is_letter( text[end_pos] ) )
        ++end_pos;
      split_letters( text.substr( pos, end_pos - pos ), words );
    }else
    {
      ++end_pos;
    }
    
    pos = end_pos;
  }//for( loop over text )
  
  return words;
}//std::vector<std::string> split_words( const std::string &input )


Unit::Unit()
  : quantity( Quantity::Unknown ), scale( 1.0 )
{
}


Unit::Unit( const Quantity quantity_, const double scale_ )
  : quantity( quantity_ ), scale( scale_ )
{
}


Unit unit_from_axis_title( const std::string &title )
{
  const string text = replace_markup( title.substr( 0, ns_max_words_text ), true );
  
  // Something in brackets; if there are a few of them, the unit is normally the last; but for, ex., "E [MeV] (d = 10 cm)", we know better
  string outside;
  const vector<string> groups = bracketed_text( text, &outside );
  if( quantity_from_words( split_words( outside ) ) == Quantity::Energy )
  {
    for( const string &group : groups )
    {
      const Unit unit = unit_from_text( group );
      if( unit.quantity == Quantity::Energy )
        return unit;
    }
  }//if( the words say energy )
  
  for( vector<string>::const_reverse_iterator iter = groups.rbegin(); iter != groups.rend(); ++iter )
  {
    const Unit unit = unit_from_text( *iter );
    if( unit.quantity != Quantity::Unknown )
      return unit;
  }//for( loop over text in brackets )
  
  // Ex. "E / keV", or "Energy, keV"
  const size_t max_unit_length = 12;
  const size_t separator_pos = text.find_last_of( "/," );
  if( separator_pos != string::npos )
  {
    const string after = SpecUtils::trim_copy( text.substr( separator_pos + 1 ) );
    if( after.size() <= max_unit_length )
    {
      const Unit unit = unit_from_text( after );
      if( unit.quantity != Quantity::Unknown )
        return unit;
    }
  }//if( separator_pos != string::npos )
  
  // Ex. "Energy keV"; but only if it is hard to be anything else but a unit, and not, ex., for "Time (for E > 100 keV)"
  const vector<string> words = split_words( title );
  if( groups.empty() && !words.empty() )
  {
    static const char * const clear_units[] = { "kev", "mev", "gev", "ev", "ns", "us", "ms", "ps", "sec", "seconds", "minutes", "hours",
                                                "days", "deg", "degrees", "cm", "mm" };
    const string word = SpecUtils::to_lower_ascii_copy( words.back() );
    const UnitName * const unit = is_one_of( word, clear_units ) ? find_unit( word ) : nullptr;
    if( unit )
      return Unit( unit->quantity, unit->scale );
  }//if( groups.empty() && !words.empty() )
  
  return Unit();
}//Unit unit_from_axis_title( const std::string &title )


Quantity quantity_from_axis_title( const std::string &title )
{
  // Whats in brackets that isnt a unit is usually a condition, ex. "Time (E > 100 keV)", so has less weight
  string outside;
  bracketed_text( replace_markup( title.substr( 0, ns_max_words_text ), true ), &outside );
  const vector<string> outside_words = split_words( outside );
  
  // Ex. "log_{10}(E [keV])", "#sqrt{E}", or "1/E [1/keV]"; the bins are not of energy
  for( const string &word : outside_words )
  {
    const string lower = SpecUtils::to_lower_ascii_copy( word );
    if( (lower == "log") || (lower == "ln") )
      return Quantity::Other;
  }
  if( SpecUtils::icontains( title, "sqrt" ) || SpecUtils::starts_with( SpecUtils::trim_copy( title ), "1/" ) )
    return Quantity::Other;
  
  const Unit unit = unit_from_axis_title( title );
  
  Quantity from_words = quantity_from_words( outside_words );
  const bool is_called_energy = (from_words == Quantity::Energy);
  if( from_words == Quantity::Unknown )
    from_words = quantity_from_words( split_words( title ) );
  
  switch( unit.quantity )
  {
    case Quantity::Unknown:
      return from_words;
    
    case Quantity::Channel:
      // Ex. "Energy (ADC)" isnt calibrated, but "Time (channel)" is still time.
      return ((from_words == Quantity::Unknown) || (from_words == Quantity::Energy)) ? Quantity::Channel : from_words;
    
    case Quantity::Time:
      // Some units of time are a single letter, so could be something else; ex. "Position (y)"
      if( (from_words == Quantity::Energy) || (from_words == Quantity::Angle) || (from_words == Quantity::Distance) )
        return from_words;
      return Quantity::Time;
    
    case Quantity::Distance:
      // The "m" of "Time (m)" is for minutes
      if( from_words == Quantity::Time )
        return Quantity::Time;
      return is_called_energy ? Quantity::Energy : Quantity::Distance;
    
    case Quantity::Angle:
      // Ex. "Energy (30 deg)"
      return is_called_energy ? Quantity::Energy : Quantity::Angle;
    
    case Quantity::Energy:
    case Quantity::Other:
      break;
  }//switch( unit.quantity )
  
  return unit.quantity;
}//Quantity quantity_from_axis_title( const std::string &title )


HistogramText histogram_text( const RootHistograms::Histogram &hist )
{
  HistogramText answer;
  answer.x_title = hist.x.title;
  answer.y_title = hist.y.title;
  
  // ROOT takes "main title;x title;y title" apart when set, but other programs may not; "#;" is a semicolon that is part of the text
  vector<string> parts( 1 );
  for( size_t i = 0; i < hist.title.size(); ++i )
  {
    const char c = hist.title[i];
    if( (c == '#') && ((i + 1) < hist.title.size()) && (hist.title[i+1] == ';') )
    {
      parts.back() += ';';
      ++i;
    }else if( c == ';' )
    {
      parts.push_back( "" );
    }else
    {
      parts.back() += c;
    }
  }//for( loop over characters of title )
  
  answer.main_title = SpecUtils::trim_copy( parts[0] );
  if( answer.x_title.empty() && (parts.size() > 1) )
    answer.x_title = SpecUtils::trim_copy( parts[1] );
  if( answer.y_title.empty() && (parts.size() > 2) )
    answer.y_title = SpecUtils::trim_copy( parts[2] );
  
  if( hist.num_dimensions != 2 )
    return answer;
  
  // Single letters are not enough for the title of an axis, but are common here; ex. "hEvsT"
  const auto fix_hint = []( const string &hint, const bool use_last_word ) -> string {
    const vector<string> words = split_words( hint );
    if( words.empty() )
      return hint;
    const string &word = use_last_word ? words.back() : words.front();
    return ((word == "T") || (word == "t")) ? string("Time") : SpecUtils::trim_copy( hint );
  };//fix_hint lambda
  
  for( const string &text : { answer.main_title, hist.name } )
  {
    string y_part, x_part;
    
    // First look for a separate "vs", so we can keep the text as it is; ex. "Energy [keV] vs. Time [s]"
    const string lower = SpecUtils::to_lower_ascii_copy( text );
    for( const char * const versus : { "versus", "vs" } )
    {
      const size_t length = strlen( versus );
      for( size_t pos = lower.find( versus ); y_part.empty() && (pos != string::npos); pos = lower.find( versus, pos + 1 ) )
      {
        const size_t end_pos = pos + length;
        if( pos && !is_letter( lower[pos-1] ) && (end_pos < lower.size()) && !is_letter( lower[end_pos] ) )
        {
          y_part = text.substr( 0, pos );
          x_part = text.substr( end_pos + ((lower[end_pos] == '.') ? 1 : 0) );
        }
      }//for( loop over places in text )
    }//for( const char * const versus : { "versus", "vs" } )
    
    // Then for one within a name; ex. "hEvsT"
    if( y_part.empty() )
    {
      const vector<string> words = split_words( text );
      const vector<string>::const_iterator pos = std::find( begin(words), end(words), "vs" );
      if( (pos != begin(words)) && (pos != end(words)) && ((pos + 1) != end(words)) )
      {
        for( vector<string>::const_iterator iter = begin(words); iter != pos; ++iter )
          y_part += *iter + " ";
        for( vector<string>::const_iterator iter = pos + 1; iter != end(words); ++iter )
          x_part += *iter + " ";
      }
    }//if( y_part.empty() )
    
    // TTree::Draw gives titles like "energy:time", with possibly the selection after this
    if( y_part.empty() )
    {
      const string expression = text.substr( 0, text.find( ' ' ) );
      const size_t pos = expression.find( ':' );
      if( (pos != string::npos) && pos && ((pos + 1) < expression.size()) && (expression.find( ':', pos + 1 ) == string::npos) )
      {
        y_part = expression.substr( 0, pos );
        x_part = expression.substr( pos + 1 );
      }
    }//if( y_part.empty() )
    
    if( !y_part.empty() && !x_part.empty() )
    {
      answer.y_hint = fix_hint( y_part, true );
      answer.x_hint = fix_hint( x_part, false );
      break;
    }
  }//for( const string &text : { answer.main_title, hist.name } )
  
  return answer;
}//HistogramText histogram_text( const RootHistograms::Histogram &hist )


EnergyScale::EnergyScale()
  : usable( false ), problem(), source( EnergySource::Guess ), kev_per_unit( 1.0 )
{
}


EnergyScale energy_scale( const RootHistograms::Axis &axis, const std::string &axis_text,
                          const std::vector<std::string> &other_text, const std::string &counts_title )
{
  EnergyScale answer;
  
  const Quantity quantity = quantity_from_axis_title( axis_text );
  switch( quantity )
  {
    case Quantity::Time:
    case Quantity::Angle:
    case Quantity::Distance:
    case Quantity::Other:
      answer.problem = "is of " + quantity_description( quantity );
      return answer;
    
    case Quantity::Unknown:
    case Quantity::Energy:
    case Quantity::Channel:
      break;
  }//switch( quantity )
  
  if( axis.time_display )
  {
    answer.problem = "is of " + quantity_description( Quantity::Time );
    return answer;
  }
  
  if( axis.num_bins < ns_min_energy_bins )
  {
    answer.problem = "has fewer than " + std::to_string( ns_min_energy_bins ) + " bins for energy";
    return answer;
  }
  
  if( axis.num_bins > EnergyCalibration::sm_max_channels )
  {
    answer.problem = "has more than " + std::to_string( EnergyCalibration::sm_max_channels ) + " bins for energy";
    return answer;
  }
  
  const auto in_guess_range = [&axis]( const double scale ) -> bool {
    return ((axis.upper*scale) >= ns_min_upper_energy) && ((axis.upper*scale) <= ns_max_upper_energy_guessed);
  };//in_guess_range lambda
  
  const Unit unit = unit_from_axis_title( axis_text );
  const double bin_width = (axis.upper - axis.lower) / static_cast<double>( axis.num_bins );
  
  answer.source = EnergySource::Guess;
  if( (quantity != Quantity::Channel) && (unit.quantity == Quantity::Energy) )
  {
    answer.source = EnergySource::AxisTitle;
    answer.kev_per_unit = unit.scale;
  }else if( (quantity == Quantity::Channel) || mentions_channels( axis_text ) )
  {
    answer.source = EnergySource::Channels;
  }else
  {
    const double counts_scale = axis.uniform() ? kev_per_unit_from_counts_title( counts_title, bin_width ) : 0.0;
    if( (counts_scale > 0.0) && in_guess_range( counts_scale ) )
    {
      answer.source = EnergySource::OtherText;
      answer.kev_per_unit = counts_scale;
    }
    
    for( const string &text : other_text )
    {
      const Unit other_unit = (answer.source == EnergySource::Guess) ? energy_unit_in_title( text ) : Unit();
      if( (other_unit.quantity == Quantity::Energy) && in_guess_range( other_unit.scale ) )
      {
        answer.source = EnergySource::OtherText;
        answer.kev_per_unit = other_unit.scale;
      }
    }//for( const string &text : other_text )
  }//if( unit in axis title ) / else if( channels ) / else
  
  if( answer.source == EnergySource::Guess )
  {
    const bool is_channels = looks_like_channel_numbers( axis )
                             && ((quantity != Quantity::Energy) || (axis.upper > ns_max_upper_energy_guessed));
    if( is_channels )
      answer.source = EnergySource::Channels;
    else
      answer.kev_per_unit = (axis.upper <= ns_max_mev_guess) ? 1000.0 : 1.0;
  }//if( answer.source == EnergySource::Guess )
  
  if( answer.source == EnergySource::Channels )
    answer.kev_per_unit = 1.0;
  
  const double lower_energy = axis.lower * answer.kev_per_unit;
  const double upper_energy = axis.upper * answer.kev_per_unit;
  const double max_energy = (answer.source == EnergySource::Guess) ? ns_max_upper_energy_guessed : ns_max_upper_energy;
  const bool is_channels = (answer.source == EnergySource::Channels);
  if( (upper_energy <= 0.0) || (lower_energy < -ns_max_below_zero*upper_energy)
     || (!is_channels && ((upper_energy < ns_min_upper_energy) || (upper_energy > max_energy))) )
  {
    answer.problem = "has an axis range, " + format_number( axis.lower ) + " to " + format_number( axis.upper )
                     + ", that isnt reasonable for the energy of a spectrum";
    return answer;
  }
  
  answer.usable = true;
  return answer;
}//EnergyScale energy_scale(...)


AxisChoice::AxisChoice()
  : usable( false ), problem(), energy_is_x( true ), certain( false ), reason(), energy(), energy_text(),
    other_quantity( Quantity::Unknown ), other_text(), seconds_per_unit( 1.0 ), time_unit_given( false )
{
}


AxisChoice choose_energy_axis( const RootHistograms::Histogram &hist )
{
  assert( hist.num_dimensions == 2 );
  
  AxisChoice answer;
  
  const HistogramText text = histogram_text( hist );
  const vector<string> other_text{ text.main_title, hist.name };
  
  const auto is_energy = []( const Quantity quantity ) -> bool {
    return (quantity == Quantity::Energy) || (quantity == Quantity::Channel);
  };
  
  // The title or name of the histogram may say what is plotted, ex. "Energy vs Time".  By the ROOT convention energy would be the y-axis,
  //  but this is also just how people say it, so which axis is which is only a hint; but what the two axes are, we do know.
  const Quantity x_hint_quantity = quantity_from_axis_title( text.x_hint ), y_hint_quantity = quantity_from_axis_title( text.y_hint );
  bool have_hint = false, hint_energy_is_x = false;
  if( !text.x_hint.empty() && !text.y_hint.empty() )
  {
    if( is_energy( x_hint_quantity ) != is_energy( y_hint_quantity ) )
    {
      have_hint = true;
      hint_energy_is_x = is_energy( x_hint_quantity );
    }else if( (x_hint_quantity == Quantity::Unknown) != (y_hint_quantity == Quantity::Unknown) )
    {
      // Ex. "LaBr3 vs Time"; note that both being energy isnt something that helps
      have_hint = !is_energy( x_hint_quantity );
      hint_energy_is_x = (x_hint_quantity == Quantity::Unknown);
    }
  }//if( there are hints )
  
  const string energy_hint = have_hint ? (hint_energy_is_x ? text.x_hint : text.y_hint) : string();
  const string other_hint = have_hint ? (hint_energy_is_x ? text.y_hint : text.x_hint) : string();
  
  // What we know each axis to be
  const string &x_text = (text.x_title.empty() && !have_hint) ? text.x_hint : text.x_title;
  const string &y_text = (text.y_title.empty() && !have_hint) ? text.y_hint : text.y_title;
  const Quantity x_quantity = quantity_from_axis_title( x_text );
  const Quantity y_quantity = quantity_from_axis_title( y_text );
  const bool x_labeled_energy = is_energy( x_quantity );
  const bool y_labeled_energy = is_energy( y_quantity );
  
  const EnergyScale x_energy = energy_scale( hist.x, (x_text.empty() ? energy_hint : x_text), other_text, "" );
  const EnergyScale y_energy = energy_scale( hist.y, (y_text.empty() ? energy_hint : y_text), other_text, "" );
  
  if( !x_energy.usable && !y_energy.usable )
  {
    if( x_energy.problem == y_energy.problem )
      answer.problem = x_energy.problem;
    else if( x_labeled_energy != y_labeled_energy ) // Only one was a candidate, so the problem with the other isnt of interest
      answer.problem = x_labeled_energy ? x_energy.problem : y_energy.problem;
    else
      answer.problem = "does not have an axis with energy";
    return answer;
  }//if( neither axis can be energy )
  
  if( x_energy.usable != y_energy.usable )
  {
    answer.energy_is_x = x_energy.usable;
    
    // If the axis that says it is energy cant be used, we shouldnt use the other one in its place
    const bool this_labeled = answer.energy_is_x ? x_labeled_energy : y_labeled_energy;
    const bool other_labeled = answer.energy_is_x ? y_labeled_energy : x_labeled_energy;
    if( !this_labeled && other_labeled )
    {
      answer.problem = answer.energy_is_x ? y_energy.problem : x_energy.problem;
      return answer;
    }
    
    const Quantity other = answer.energy_is_x ? y_quantity : x_quantity;
    const string &other_title = answer.energy_is_x ? text.y_title : text.x_title;
    const string &this_title = answer.energy_is_x ? text.x_title : text.y_title;
    const Axis &this_axis = answer.energy_is_x ? hist.x : hist.y;
    const Axis &other_axis = answer.energy_is_x ? hist.y : hist.x;
    
    const bool hint_agrees = (have_hint && (hint_energy_is_x == answer.energy_is_x));
    if( this_labeled || (other != Quantity::Unknown) || other_axis.time_display || hint_agrees )
    {
      const bool from_axis = ((this_labeled && !this_title.empty()) || ((other != Quantity::Unknown) && !other_title.empty())
                              || other_axis.time_display);
      answer.reason = from_axis ? "the titles of the axes" : "the title or name of the histogram";
      answer.certain = true;
    }else
    {
      answer.reason = "the number of bins, and range, of the axes";
      answer.certain = (common_number_of_channels( this_axis.num_bins ) || (this_axis.num_bins >= 4*other_axis.num_bins));
    }
  }else
  {
    // Either could be energy, so we'll add up what there is for and against each.  Things are listed from having the most to the least
    //  weight.  The number of bins and the title have about the same weight, so if they disagree, the range and the data decide.
    struct Evidence
    {
      int x_weight;
      int y_weight;
      const char *description;
    };//struct Evidence
    
    const auto title_weight = []( const string &title, const Quantity quantity, const int energy_weight ) -> int {
      if( title.empty() )
        return 0;
      return (quantity == Quantity::Energy) ? energy_weight : ((quantity == Quantity::Channel) ? (energy_weight/2) : 0);
    };//title_weight lambda
    
    // For names like "h_E_t", where there isnt a "vs", but the order probably is the same
    const auto first_word_of = []( const string &source, const bool energy ) -> size_t {
      const vector<string> words = split_words( source );
      for( size_t i = 0; i < words.size(); ++i )
      {
        const Quantity quantity = quantity_of_word( words, i );
        const bool is_energy = (quantity == Quantity::Energy);
        const bool is_other = ((quantity == Quantity::Time) || (quantity == Quantity::Angle) || (quantity == Quantity::Distance)
                               || (words[i] == "t") || (words[i] == "T"));
        if( energy ? is_energy : is_other )
          return i;
      }//for( size_t i = 0; i < words.size(); ++i )
      return string::npos;
    };//first_word_of lambda
    
    int x_order = 0, y_order = 0;
    if( !have_hint )
    {
      for( const string &source : other_text )
      {
        const size_t energy_pos = first_word_of( source, true ), other_pos = first_word_of( source, false );
        if( !x_order && !y_order && (energy_pos != string::npos) && (other_pos != string::npos) )
          ((energy_pos < other_pos) ? y_order : x_order) = 8;
      }
    }//if( !have_hint )
    
    const auto range_weight = []( const Axis &axis ) -> int {
      const bool symmetric = (fabs( axis.lower + axis.upper ) < 1.0E-3*(axis.upper - axis.lower));
      const bool full_circle = ((axis.upper == 360.0) || (axis.upper == 180.0)) && (axis.lower == 0.0);
      if( symmetric || full_circle )
        return -4;
      const bool starts_near_zero = (fabs( axis.lower ) < 0.1*axis.upper);
      const bool typical_kev = ((axis.upper >= 500.0) && (axis.upper <= 20000.0));
      const bool typical_mev = ((axis.upper >= 0.5) && (axis.upper <= 20.0));
      return (starts_near_zero && (typical_kev || typical_mev)) ? 4 : 0;
    };//range_weight lambda
    
    const Evidence evidence[] = {
      { title_weight( text.x_title, x_quantity, 100 ), title_weight( text.y_title, y_quantity, 100 ), "the titles of the axes" },
      { (common_number_of_channels( hist.x.num_bins ) ? 20 : 0), (common_number_of_channels( hist.y.num_bins ) ? 20 : 0),
        "the number of bins" },
      { ((have_hint && hint_energy_is_x) ? 16 : 0), ((have_hint && !hint_energy_is_x) ? 16 : 0), "the title or name of the histogram" },
      { x_order, y_order, "the order of words in the title or name of the histogram" },
      { range_weight( hist.x ), range_weight( hist.y ), "the range of the axes" }
    };//evidence
    
    int difference = 0;
    for( const Evidence &item : evidence )
      difference += (item.x_weight - item.y_weight);
    
    // Unless the axes have titles, also look at the data
    const int certain_difference = 19, titled_difference = 45;
    if( abs( difference ) < titled_difference )
    {
      // Counts versus time can also fall a lot, but for the counts of a detector to not depend on energy is very unusual; so if they do
      //  along one axis, but not the other, that is worth a little more than what the title says, but isnt enough by itself to be certain.
      const double x_ratio = low_to_high_ratio( hist, true ), y_ratio = low_to_high_ratio( hist, false );
      const double falls_ratio = 5.0, flat_ratio = 2.0;
      const bool clear = (std::min( x_ratio, y_ratio ) < flat_ratio);
      const int data_weight = clear ? 18 : 6;
      const int x_data = (x_ratio > falls_ratio) ? data_weight : 0;
      const int y_data = (y_ratio > falls_ratio) ? data_weight : 0;
      difference += (x_data - y_data);
      if( (x_data != y_data) && ((x_data > y_data) == (difference > 0)) )
        answer.reason = "the counts decreasing along the axis, as they do for spectra";
    }//if( what we have so far isnt enough )
    answer.certain = (abs( difference ) >= certain_difference);
    
    if( difference == 0 )
    {
      answer.energy_is_x = (hist.x.num_bins >= hist.y.num_bins);
      answer.reason = (hist.x.num_bins == hist.y.num_bins) ? "there being nothing to tell the axes apart" : "it having more bins";
    }else
    {
      answer.energy_is_x = (difference > 0);
      for( const Evidence &item : evidence )
      {
        const bool favors_choice = answer.energy_is_x ? (item.x_weight > item.y_weight) : (item.y_weight > item.x_weight);
        if( favors_choice )
        {
          answer.reason = item.description;
          break;
        }
      }//for( const Evidence &item : evidence )
    }//if( difference == 0 ) / else
    
    // If what was used is not what the title says by the ROOT convention, and the axes dont have titles, let the user know
    if( have_hint && (hint_energy_is_x != answer.energy_is_x) && !x_labeled_energy && !y_labeled_energy )
      answer.certain = false;
    
    // For gamma-gamma coincidences, it doesnt matter which axis is used
    if( (x_quantity == Quantity::Energy) && (y_quantity == Quantity::Energy) )
    {
      answer.certain = true;
      answer.reason = "both axes being energy";
    }
  }//if( only one axis can be energy ) / else
  
  answer.usable = true;
  answer.energy = answer.energy_is_x ? x_energy : y_energy;
  answer.energy_text = answer.energy_is_x ? x_text : y_text;
  answer.other_text = answer.energy_is_x ? y_text : x_text;
  if( answer.energy_text.empty() )
    answer.energy_text = energy_hint;
  if( answer.other_text.empty() )
    answer.other_text = other_hint;
  answer.other_quantity = quantity_from_axis_title( answer.other_text );
  
  const Axis &other_axis = answer.energy_is_x ? hist.y : hist.x;
  if( other_axis.time_display )
  {
    answer.other_quantity = Quantity::Time;
    answer.time_unit_given = true;
  }else if( answer.other_quantity == Quantity::Time )
  {
    const Unit unit = unit_from_axis_title( answer.other_text );
    if( unit.quantity == Quantity::Time )
    {
      answer.seconds_per_unit = unit.scale;
      answer.time_unit_given = true;
    }else if( unit.quantity == Quantity::Distance )
    {
      answer.seconds_per_unit = 60.0; // See quantity_from_axis_title(...); is "Time (m)"
      answer.time_unit_given = true;
    }
  }//if( other_axis.time_display ) / else
  
  return answer;
}//AxisChoice choose_energy_axis( const RootHistograms::Histogram &hist )


bool times_from_text( const std::string &text, double &live_time, double &real_time )
{
  live_time = real_time = 0.0;
  
  const vector<Token> tokens = tokenize( text );
  
  const auto word_at = [&tokens]( const size_t index ) -> string {
    return ((index < tokens.size()) && (tokens[index].type == Token::Type::Word)) ? tokens[index].word : string();
  };//word_at lambda
  
  const auto is_type = [&tokens]( const size_t index, const Token::Type type ) -> bool {
    return (index < tokens.size()) && (tokens[index].type == type);
  };//is_type lambda
  
  // Returns zero if not a unit of time
  const auto unit_at = [&word_at]( const size_t index ) -> double {
    const string word = word_at( index );
    if( word == "m" ) // For an axis this would be meters
      return 60.0;
    const UnitName * const unit = word.empty() ? nullptr : find_unit( word );
    return (unit && (unit->quantity == Quantity::Time)) ? unit->scale : 0.0;
  };//unit_at lambda
  
  // Reads "300", "300 s", "1 h 30 min", or "1:30:00"; `index` is moved to after it, and zero is returned if there isnt one.
  //  Dates, ex. "2024-05-31 13:05:00", "31.05.2024 14:00", or "20240531", are not read.
  const auto read_duration = [&]( size_t &index, bool &had_unit ) -> double {
    had_unit = false;
    if( is_type( index, Token::Type::Duration ) )
    {
      had_unit = true;
      return tokens[index++].value;
    }
    
    double total = 0.0;
    while( is_type( index, Token::Type::Number ) )
    {
      const double unit = unit_at( index + 1 );
      if( unit <= 0.0 )
      {
        if( had_unit )
          return total;
        
        const double value = tokens[index++].value;
        const bool maybe_date = (is_type( index, Token::Type::Sign ) || is_type( index, Token::Type::Number )
                                 || is_type( index, Token::Type::Duration ) || ((value > 19000000.0) && (value < 21000000.0)));
        return maybe_date ? 0.0 : value;
      }//if( unit <= 0.0 )
      
      total += unit * tokens[index].value;
      had_unit = true;
      index += 2;
    }//while( there are more numbers )
    
    return total;
  };//read_duration lambda
  
  // Returns how many tokens make up a label for a time, starting at `index`, or zero if there isnt one.
  //  The short ones may be something else, so they also need the time to be next to them; `after_time` is if it is before.
  const bool mentions_live = std::any_of( begin(tokens), end(tokens), []( const Token &token ) -> bool {
    return (token.word == "lt") || (token.word == "live") || (token.word == "livetime") || (token.word == "tlive");
  } );
  
  const auto label_at = [&]( const size_t index, const bool after_time, bool &is_live ) -> size_t {
    static const char * const live_words[] = { "livetime", "tlive" };
    static const char * const real_words[] = { "realtime", "treal", "runtime", "acqtime", "meastime", "tmeas", "walltime", "duration" };
    static const char * const real_adjectives[] = { "real", "run", "acquisition", "acq", "measurement", "measuring", "meas", "counting",
                                                    "count", "wall" };
    
    const string word = word_at( index ), next = word_at( index + 1 );
    
    is_live = (is_one_of( word, live_words ) || (word == "live") || (word == "lt") || ((word == "t") && (next == "live")));
    
    if( is_one_of( word, live_words ) || is_one_of( word, real_words ) )
      return 1;
    if( ((word == "live") || is_one_of( word, real_adjectives )) && (next == "time") )
      return 2;
    if( ((word == "t") && ((next == "live") || (next == "real"))) || (((word == "live") || (word == "real")) && (next == "t")) )
      return 2;
    
    const bool before_time = (is_type( index + 1, Token::Type::Equals ) || is_type( index + 1, Token::Type::Duration )
                              || (is_type( index + 1, Token::Type::Number ) && (unit_at( index + 2 ) > 0.0)));
    if( ((word == "live") || (word == "real")) && (before_time || after_time) )
      return 1;
    
    // "RT" could also be room temperature, so only use if there is a live time as well
    if( ((word == "lt") || ((word == "rt") && mentions_live)) && before_time )
      return 1;
    
    return 0;
  };//label_at lambda
  
  size_t end_last_time = 0;
  for( size_t i = 0; i < tokens.size(); )
  {
    // See if there is a time right before this, for, ex., "300 s live"; it must have a unit
    size_t before_pos = i;
    while( (before_pos >= (end_last_time + 2)) && (unit_at( before_pos - 1 ) > 0.0) && is_type( before_pos - 2, Token::Type::Number ) )
      before_pos -= 2;
    if( (before_pos == i) && (i > end_last_time) && is_type( i - 1, Token::Type::Duration ) )
      before_pos = i - 1;
    
    bool is_live = false;
    const size_t label_length = label_at( i, (before_pos != i), is_live );
    if( !label_length )
    {
      ++i;
      continue;
    }
    
    // "Run time: 13:05:00", or "Acquisition time", is as likely to be when the measurement was started
    const string label = word_at( i );
    const bool maybe_time_of_day = (!is_live && (label != "real") && (label != "realtime") && (label != "treal") && (label != "t")
                                    && (label != "rt") && (label != "duration"));
    i += label_length;
    
    // Between the label and its value there may be a unit, or an equals sign; ex. "live time (s) = 300"
    size_t pos = i;
    double label_unit = 0.0;
    bool has_equals = false;
    const size_t max_between = 4;
    for( ; (pos < tokens.size()) && (pos < (i + max_between)); ++pos )
    {
      const string word = word_at( pos );
      const double unit = unit_at( pos );
      if( unit > 0.0 )
        label_unit = unit;
      else if( is_type( pos, Token::Type::Equals ) )
        has_equals = true;
      else if( (word != "is") && (word != "of") )
        break;
    }//for( things that may be before the value )
    
    bool had_unit = false;
    const bool is_time_of_day = (maybe_time_of_day && is_type( pos, Token::Type::Duration ));
    double value = read_duration( pos, had_unit );
    if( !had_unit && (label_unit > 0.0) )
      value *= label_unit;
    if( is_time_of_day )
      value = 0.0;
    
    if( before_pos != (i - label_length) )
    {
      // Ex. "300 s live time 310 s real time"; better to not use anything, than the wrong time.
      if( (value > 0.0) && !has_equals )
      {
        live_time = real_time = 0.0;
        return false;
      }
      
      if( value <= 0.0 )
      {
        pos = before_pos;
        value = read_duration( pos, had_unit );
        pos = i;
      }
    }//if( there is a time before the label )
    
    // Shorter times are for something else; ex. "pulse duration 300 ns"
    if( (value < ns_min_dwell_time) || (value > ns_max_time) )
      continue;
    
    i = end_last_time = std::max( i, pos );
    double &answer = is_live ? live_time : real_time;
    if( answer <= 0.0 )
      answer = value;
  }//for( loop over tokens )
  
  // The live time can not be longer than the real time, so we must have misunderstood something
  if( (real_time > 0.0) && (live_time > 1.001*real_time) )
    live_time = real_time = 0.0;
  
  return (live_time > 0.0) || (real_time > 0.0);
}//bool times_from_text(...)


std::vector<double> polynomial_from_edges( const std::vector<double> &edges )
{
  const size_t num_edges = edges.size();
  if( num_edges < 3 )
    return vector<double>();
  
  // How far off an edge can be, as a fraction of the width of the narrower of the bins next to it
  const double tolerance = 0.001;
  
  for( size_t order = 1; (order <= 3) && (num_edges > (order + 1)); ++order )
  {
    // Get the polynomial that goes through equally spaced edges, using Newtons divided differences
    const size_t num_points = order + 1;
    vector<double> x( num_points ), diffs( num_points );
    for( size_t i = 0; i < num_points; ++i )
    {
      const size_t index = (i * (num_edges - 1)) / order;
      x[i] = static_cast<double>( index );
      diffs[i] = edges[index];
    }
    
    for( size_t level = 1; level < num_points; ++level )
    {
      for( size_t i = num_points - 1; i >= level; --i )
        diffs[i] = (diffs[i] - diffs[i-1]) / (x[i] - x[i-level]);
    }
    
    // Expand to the usual coefficients: p(x) = d0 + (x - x0)*(d1 + (x - x1)*(d2 + ...))
    vector<double> coefficients( 1, diffs[num_points-1] );
    for( size_t i = num_points - 1; i-- > 0; )
    {
      vector<double> next( coefficients.size() + 1, 0.0 );
      for( size_t j = 0; j < coefficients.size(); ++j )
      {
        next[j+1] += coefficients[j];
        next[j] -= x[i] * coefficients[j];
      }
      next[0] += diffs[i];
      coefficients.swap( next );
    }//for( loop over points )
    
    // The calibration will be kept as floats, so check using these
    bool matches = true;
    for( size_t i = 0; matches && (i < num_edges); ++i )
    {
      double value = 0.0;
      for( size_t j = coefficients.size(); j-- > 0; )
        value = value*static_cast<double>(i) + static_cast<double>( static_cast<float>( coefficients[j] ) );
      
      double width = (i ? (edges[i] - edges[i-1]) : (edges[1] - edges[0]));
      if( (i + 1) < num_edges )
        width = std::min( width, edges[i+1] - edges[i] );
      matches = (fabs( value - edges[i] ) <= (tolerance*width + 1.0E-6*fabs( edges[i] )));
    }//for( size_t i = 0; matches && (i < num_edges); ++i )
    
    if( matches )
      return coefficients;
  }//for( loop over orders of the polynomial )
  
  return vector<double>();
}//std::vector<double> polynomial_from_edges( const std::vector<double> &edges )


size_t num_rows_with_data( const std::vector<double> &row_counts, const std::vector<double> &row_times )
{
  const size_t num_rows = row_counts.size();
  assert( row_times.size() == num_rows );
  if( row_times.size() != num_rows )
    return num_rows;
  
  size_t num_used = num_rows;
  while( num_used && (row_counts[num_used-1] == 0.0) )
    --num_used;
  
  if( !num_used || (num_used == num_rows) )
    return num_rows;
  
  // Compare the last two groups of rows with data, to see how much the rate is decreasing (ex., a source that is decaying away), and
  //  then assume it keeps on doing the same.
  const size_t group_size = std::min( num_used/2, std::max( size_t(10), num_used/10 ) );
  if( group_size < 1 )
    return num_rows;
  
  double empty_time = 0.0, last_counts = 0.0, last_time = 0.0, prev_counts = 0.0, prev_time = 0.0;
  for( size_t i = num_used; i < num_rows; ++i )
    empty_time += row_times[i];
  for( size_t i = 0; i < group_size; ++i )
  {
    const size_t last_row = num_used - 1 - i, prev_row = last_row - group_size;
    last_counts += row_counts[last_row];
    last_time += row_times[last_row];
    prev_counts += row_counts[prev_row];
    prev_time += row_times[prev_row];
  }//for( size_t i = 0; i < group_size; ++i )
  
  if( (last_counts <= 0.0) || (last_time <= 0.0) || (prev_time <= 0.0) )
    return num_rows;
  
  // If nothing had changed, the empty rows would have `last_counts` times (f + f^2 + f^3 + ...), where `f` is the decrease from one
  //  group to the next
  const double num_groups = empty_time / last_time;
  const double decrease = (prev_counts > 0.0) ? ((last_counts/last_time) / (prev_counts/prev_time)) : 1.0;
  const double expected_counts = last_counts * ((decrease > 0.999) ? num_groups
                                                                   : (decrease*(1.0 - std::pow( decrease, num_groups ))/(1.0 - decrease)));
  
  // The probability of no counts, when expecting this many, is 2E-9.
  const double min_expected_counts = 20.0;
  
  return (expected_counts >= min_expected_counts) ? num_used : num_rows;
}//size_t num_rows_with_data(...)
}//namespace RootSpectra


bool SpecFile::load_root_file( const std::string &filename )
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
  
  const bool success = load_from_root( input );
  
  if( success )
    filename_ = filename;
  
  return success;
}//bool load_root_file( const std::string &filename )


bool SpecFile::load_from_root( std::istream &input )
{
  std::unique_lock<std::recursive_mutex> scoped_lock( mutex_ );
  reset();
  
  if( !input.good() )
    return false;
  
  const istream::pos_type orig_pos = input.tellg();
  
  try
  {
    if( !RootHistograms::is_root_file( input ) )
      throw runtime_error( "Not a ROOT file" );
    
    const ConvertedFile file = convert_root_file( input, true );
    
    // Each histogram, or row of a histogram, gets its own sample number.
    int sample_number = 1;
    for( const ConvertedHistogram &hist : file.histograms )
    {
      for( const ConvertedSpectrum &spectrum : hist.spectra )
      {
        shared_ptr<Measurement> meas = make_shared<Measurement>();
        meas->gamma_counts_ = spectrum.counts;
        meas->gamma_count_sum_ = spectrum.count_sum;
        meas->energy_calibration_ = hist.energy_cal;
        meas->live_time_ = spectrum.live_time;
        meas->real_time_ = spectrum.real_time;
        meas->start_time_ = spectrum.start_time;
        meas->title_ = spectrum.title;
        meas->sample_number_ = sample_number++;
        meas->remarks_.push_back( hist.marker_remark );
        
        if( !hist.two_dimensional )
        {
          meas->remarks_.insert( end(meas->remarks_), begin(hist.remarks), end(hist.remarks) );
          meas->parse_warnings_ = hist.warnings;
        }
        
        measurements_.push_back( meas );
      }//for( const ConvertedSpectrum &spectrum : hist.spectra )
    }//for( const ConvertedHistogram &hist : file.histograms )
    
    if( measurements_.empty() )
      throw runtime_error( "No histograms that can be used as spectra" );
    
    remarks_ = file.remarks;
    parse_warnings_ = file.warnings;
    for( const ConvertedHistogram &hist : file.histograms )
    {
      if( hist.two_dimensional )
      {
        remarks_.insert( end(remarks_), begin(hist.remarks), end(hist.remarks) );
        parse_warnings_.insert( end(parse_warnings_), begin(hist.warnings), end(hist.warnings) );
      }
    }//for( const ConvertedHistogram &hist : file.histograms )
    
    cleanup_after_load();
    
    return true;
  }catch( std::exception & )
  {
    reset();
    input.clear();
    input.seekg( orig_pos, ios::beg );
  }//try / catch
  
  return false;
}//bool load_from_root( std::istream &input )
}//namespace SpecUtils
