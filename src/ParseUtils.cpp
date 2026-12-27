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

#include <cmath>
#include <cctype>
#include <string>
#include <limits>
#include <cstdint>
#include <sstream>
#include <algorithm>

#include "SpecUtils/ParseUtils.h"
#include "SpecUtils/StringAlgo.h"


using namespace std;


namespace
{
  /** Replaces the words for degrees, minutes, and seconds, which may be plural, with spaces.

   The "s" of "secs" must not be left, as it would be taken as South, but the "S" of "15.2secS" is South.  "SECS" could be either, so
   is taken as the plural, which means the coordinate will not be used if there is no other direction.
   */
  string remove_deg_min_sec_words( const string &str )
  {
    const string words[] = { "degree", "minute", "second", "deg", "min", "sec" };

    string answer;
    for( size_t pos = 0; pos < str.size(); )
    {
      const string * const word = std::find_if( std::begin(words), std::end(words), [&str,pos]( const string &w ) -> bool {
        return SpecUtils::iequals_ascii( str.substr(pos, w.size()), w );
      } );

      if( word == std::end(words) )
      {
        answer += str[pos];
        ++pos;
        continue;
      }

      answer += ' ';
      pos += word->size();
      const bool has_s = (pos < str.size())
                 && ((str[pos] == 's') || ((str[pos] == 'S') && isupper(static_cast<unsigned char>(str[pos-1]))));
      if( has_s && !SpecUtils::iequals_ascii( str.substr(pos, 5), "south" ) )
        ++pos;
    }//for( size_t pos = 0; pos < str.size(); )

    return answer;
  }//string remove_deg_min_sec_words( const string &str )
}//namespace

namespace SpecUtils
{
std::istream& safe_get_line(std::istream& is, std::string& t)
{
  return safe_get_line( is, t, 0 );
}
  
  
std::istream &safe_get_line( std::istream &is, std::string &t, const size_t maxlength )
{
  //from  http://stackoverflow.com/questions/6089231/getting-std-ifstream-to-handle-lf-cr-and-crlf
  //  adapted by wcjohns
  t.clear();
  
  // The characters in the stream are read one-by-one using a std::streambuf.
  // That is faster than reading them one-by-one using the std::istream.
  // Code that uses streambuf this way must be guarded by a sentry object.
  // The sentry object performs various tasks,
  // such as thread synchronization and updating the stream state.
  std::istream::sentry se( is, true );
  std::streambuf *sb = is.rdbuf();
  
  for( ; !maxlength || (t.length() < maxlength); )
  {
    int c = sb->sbumpc(); //advances pointer to current location by one
    switch( c )
    {
      case '\r':
        c = sb->sgetc();  //does not advance pointer to current location
        if( c == '\n' )
          sb->sbumpc();   //advances pointer to one current location by one
        return is;
        
      case '\n':
        return is;
        
      case EOF:
        is.setstate( ios::eofbit );
        return is;
        
      default:
        t += (char)c;
        
        if( maxlength && (t.length() == maxlength) )
        {
          c = sb->sgetc();    //does not advance pointers current location
          
          if( c == EOF )
          {
            sb->sbumpc();
            is.setstate( ios::eofbit );
          }else
          {
            if( c == '\r' )
            {
              sb->sbumpc();     //advances pointers current location by one
              c = sb->sgetc();  //does not advance pointer to current location
            }
            
            if( c == '\n')
            {
              sb->sbumpc();     //advances pointer to one current location by one
              c = sb->sgetc();  //does not advance pointer to current location
            }
          }
          
          return is;
        }
    }//switch( c )
  }//for(;;)
  
  return is;
}//safe_get_line(...)

// Note: callers may pass the same vector for both `data` and `return_answer` (self-aliasing).
//  This is safe because we build the result in a local `answer` vector and only assign it to
//  `return_answer` at the end, so `data` is fully read before `return_answer` is modified.
//  If you refactor this function to write directly into `return_answer`, you must account for
//  this aliasing or update the call sites.
void expand_counted_zeros( const vector<float> &data, vector<float> &return_answer )
{
  vector<float> answer;
  const size_t ninput = data.size();
  
  // Reserve up to the next power of two, since spectra are almost always a power of two
  //  and this will limit us down to one memory allocation (hopefully)
  //nreserve = pow(2, ceil(log2(nreserve)));
  size_t nreserve = 1;
  while( (nreserve < ninput) && (nreserve < 65536) )
    nreserve *= 2;
  
  answer.reserve( std::max( nreserve, ninput ) );
  
  vector<float>::const_iterator iter;
  for( iter = data.begin(); iter != data.end(); iter++)
  {
    if( (*iter != 0.0f) || (iter+1==data.end()) || (*(iter+1)==0.0f) )
      answer.push_back(*iter);
    else
    {
      iter++;
      
      if( IsNan(*iter) || IsInf(*iter) )
        throw runtime_error( "Invalid counted zeros: inf or NaN number of elements specified" );
      
      if( (*iter) <= 0.5f )
        throw runtime_error( "Invalid counted zeros: less than one number of zeros" );
      
      if( (*iter) > 65537.0f )
        throw runtime_error( "Invalid counted zeros: too large number of zeros" );
      
      const size_t nZeroes = ((iter==data.end()) ? 0u : static_cast<size_t>(floor(*iter + 0.5f)) );
      
      if( (answer.size() + nZeroes) > 131072 )
        throw runtime_error( "Invalid counted zeros: too many total elements" );
      
      for( size_t k = 0; k < nZeroes; ++k )
        answer.push_back( 0.0f );
    }//if( at a non-zero value, the last value, or the next value is zero) / else

    if( answer.size() > 131072 ) //Same limit as EnergyCalibration::sm_max_channels
      throw runtime_error( "Too many total elements when expanding zeros" );
  }//for( iterate over data, iter )
  
  answer.swap( return_answer );
}//vector<float> expand_counted_zeros( const vector<float> &data )
  
  
void compress_to_counted_zeros( const std::vector<float> &input, std::vector<float> &results )
{
  results.clear();
  
  //Previous to 20181120 1E-8 was used, but this caused problems with PCF files
  //  from GADRAS that were not Poisson varied.  FLT_EPSILON is usually 1.19e-7f
  //  which is still to big!  So chose 10*FLT_MIN (FLT_MIN is something 1E-37)
  //  which worked with a GADRAS Db.pcf I checked.
  const float epsilon = 10.0f * std::numeric_limits<float>::min();
  
  
  const size_t nBin = input.size();
  
  for( size_t bin = 0; bin < nBin; ++bin )
  {
    const bool isZero = (fabs(input[bin]) < epsilon);
    
    if( !isZero ) results.push_back( input[bin] );
    else          results.push_back( 0.0f );
    
    if( isZero )
    {
      size_t nBinZeroes = 0;
      while( ( bin < nBin ) && ( fabs( input[bin] ) < epsilon) )
      {
        ++nBinZeroes;
        ++bin;
      }//while more zero bins
      
      results.push_back( static_cast<float>(nBinZeroes) );
      
      if( bin != nBin )
        --bin;
    }//if( input[bin] == 0.0 )
  }//for( size_t bin = 0; bin < input.size(); ++bin )
}//void compress_to_counted_zeros(...)

  
  
double conventional_lat_or_long_str_to_flt( std::string input )
{
  char direction = '\0';
  return conventional_lat_or_long_str_to_flt( input, direction );
}//conventional_lat_or_long_str_to_flt(...)


double conventional_lat_or_long_str_to_flt( std::string input, char &direction )
{
  direction = '\0';
  
  // Turn the degree/minute/second symbols (and any other punctuation) into spaces, but keep the
  //  decimal point, so "25°47\"17.820' N" becomes "25 47 17.820 N".
  for( size_t i = 0; i < input.size(); ++i )
  {
    if( !std::isalnum(static_cast<unsigned char>(input[i])) && (input[i] != '.') )
      input[i] = ' ';
  }
  
  trim( input );
  
  char dir;
  double degress, minutes, seconds;
  const int npar = sscanf( input.c_str(), "%lf %lf %lf %c",
                          &degress, &minutes, &seconds, &dir );
  
  if( npar == 4 )
  {
    const double value = degress + (minutes/60.0) + (seconds/3600.0);
    direction = static_cast<char>( std::toupper( static_cast<unsigned char>(dir) ) );
    switch( direction )
    {
      case 'N': case 'E': return value;
      case 'S': case 'W': return -value;
      default: direction = '\0'; break;
    }
  }//if( npar == 4 )
  
  return -999.9;
}//conventional_lat_or_long_str_to_flt(...)


bool conventional_lat_and_long_strs_to_flt( const std::string &first, const std::string &second, double &lat, double &lon )
{
  char first_dir, second_dir;
  lat = conventional_lat_or_long_str_to_flt( first, first_dir );
  lon = conventional_lat_or_long_str_to_flt( second, second_dir );
  
  const auto is_latitude = []( const char dir ) -> bool { return (dir == 'N') || (dir == 'S'); };
  if( !first_dir || !second_dir || (is_latitude(first_dir) == is_latitude(second_dir)) )
    return false;
  
  if( !is_latitude(first_dir) )
    std::swap( lat, lon );
  
  return (valid_longitude(lon) && valid_latitude(lat));
}//conventional_lat_and_long_strs_to_flt(...)
  
  
bool valid_longitude( const double longitude )
{
  return (!IsNan(longitude)
          && (fabs(static_cast<double>(longitude)) <= 180.0)
          && !IsInf(longitude));
}

  
bool valid_latitude( const double latitude )
{
  return (!IsNan(latitude)
          && (fabs(static_cast<double>(latitude)) <= 90.0)
          && !IsInf(latitude));
}

  
bool parse_deg_min_sec_lat_lon( const char *str, const size_t len,
                                 double &lat, double &lon )
{
  //only tested on MicroRaider files
  //    "25°47\"17.820' N / 80°19\"25.500' W"
  lat = lon = -999.9;
  
  if( !str || !len )
    return false;
  
  const char *end = str + len;
  const char *pos = std::find( str, end, '/' );
  if( pos != end )
  {
    string latstr(str,pos), lonstr(pos+1,end);
    for( size_t i = 0; i < latstr.size(); ++i )
      if( !isalnum(static_cast<unsigned char>(latstr[i])) && latstr[i]!='.' )
        latstr[i] = ' ';
    for( size_t i = 0; i < lonstr.size(); ++i )
      if( !isalnum(static_cast<unsigned char>(lonstr[i])) && lonstr[i]!='.' )
        lonstr[i] = ' ';
    
    latstr = remove_deg_min_sec_words( latstr );
    lonstr = remove_deg_min_sec_words( lonstr );
    ireplace_all( latstr, "  ", " " );
    ireplace_all( lonstr, "  ", " " );
    
    return conventional_lat_and_long_strs_to_flt( latstr, lonstr, lat, lon );
  }//if( pos != end )
  
  return false;
}//bool parse_deg_min_sec_lat_lon(
  
  
int sample_num_from_remark( std::string remark )
{
    SpecUtils::to_lower_ascii(remark);
    size_t pos = remark.find( "survey" );
    
    if( pos == string::npos )
      pos = remark.find( "sample" );
    
    if( pos == string::npos )
    {
      //    cerr << "Remark '" << remark << "'' didnt contain a sample num" << endl;
      return -1;
    }
    
    pos = remark.find_first_not_of( " \t=", pos+6 );
    if( pos == string::npos )
    {
#if( PERFORM_DEVELOPER_CHECKS )
      string msg = "Remark '" + remark + "'' didnt have a integer sample num";
      log_developer_error( __func__, msg.c_str() );
#endif
      return -1;
    }
    
    int num = -1;
    if( !(stringstream(remark.c_str()+pos) >> num) )
    {
#if( PERFORM_DEVELOPER_CHECKS )
      string msg = "ample_num_from_remark(...): Error converting '" + string(remark.c_str()+pos) + "' to int";
      log_developer_error( __func__, msg.c_str() );
#endif
      return -1;
    }//if( cant convert result to int )
    
    return num;
}//int sample_num_from_remark( const std::string &remark )
  

  
float speed_from_remark( std::string remark )
{
  to_lower_ascii( remark );
  size_t pos = remark.find( "speed" );
  
  if (pos != string::npos) 
  {
      pos = remark.find_first_not_of("= \t", pos + 5);
      if (pos == string::npos)
          return 0.0;
  }
  else 
  {
      // try "v="
      pos = remark.find("v=");
      if (pos != string::npos) 
      {
          pos = remark.find_first_not_of(" \t", pos + 2);
          if (pos == string::npos)
            throw runtime_error("not found");
      }
      else 
      {
          // No speed information found in the remark
        throw runtime_error("not found");
      }
  }
  
  const string speedstr = remark.substr( pos );
  
  float speed = 0.0;
  if( !SpecUtils::parse_float( speedstr.c_str(), speedstr.size(), speed) )
  {
#if( PERFORM_DEVELOPER_CHECKS )
    string msg = "speed_from_remark(...): couldn conver to number: '" + speedstr + "' to float";
    log_developer_error( __func__, msg.c_str() );
#endif
    throw runtime_error("invalid speed value ('" + speedstr + "').");
  }//if( !(stringstream(speedstr) >> speed) )
  
  
  for( size_t i = 0; i < speedstr.size(); ++i )
  {
    if( (!isdigit(static_cast<unsigned char>(speedstr[i]))) && (speedstr[i]!=' ') && (speedstr[i]!='\t') && (speedstr[i] != '.'))
    {
      float convertion = 0.0f;
      
      const string unitstr = speedstr.substr( i );
      const size_t unitstrlen = unitstr.size();
      
      if( unitstrlen>=3 && unitstr.substr(0,3) == "m/s" )
        convertion = 1.0f;
      else if( unitstrlen>=3 && unitstr.substr(0,3) == "mph" )
        convertion = 0.44704f;
      else if (unitstrlen >= 4 && unitstr.substr(0, 4) == "cm/s")
          convertion = 0.01f;
      else
      {
#if( PERFORM_DEVELOPER_CHECKS )
        string msg = "speed_from_remark(...): Unknown speed unit: '" + unitstr + "'";
        log_developer_error( __func__, msg.c_str() );
#endif
      }
      
      return convertion*speed;
    }//if( we found the start of the units )
  }//for( size_t i = 0; i < speedstr.size(); ++i )
  
  throw runtime_error("Failed to find speed units.");
}//float speed_from_remark( const std::string &remark )
  
  
  
std::string detector_name_from_remark( const std::string &remark )
{
  //Check for the Gadras convention similar to "Det=Aa1"
  if( SpecUtils::icontains(remark, "det") )
  {
    //Could use a regex here... maybe someday I'll upgrade
    string remarkcopy = remark;
    
    string remarkcopylowercase = remarkcopy;
    SpecUtils::to_lower_ascii( remarkcopylowercase );
    
    size_t pos = remarkcopylowercase.find( "det" );
    if( pos != string::npos )
    {
      remarkcopy = remarkcopy.substr(pos);
      pos = remarkcopy.find_first_of( "= " );
      if( pos != string::npos )
      {
        string det_identifier = remarkcopy.substr(0,pos);
        SpecUtils::to_lower_ascii( det_identifier );
        SpecUtils::trim( det_identifier ); //I dont htink this is necassarry
        if( det_identifier=="det" || det_identifier=="detector"
           || (SpecUtils::levenshtein_distance(det_identifier,"detector") < 3) ) //Allow two typos of "detector"; arbitrary
        {
          remarkcopy = remarkcopy.substr(pos);  //get rid of the "det="
          while( remarkcopy.length() && (remarkcopy[0]==' ' || remarkcopy[0]=='=') )
            remarkcopy = remarkcopy.substr(1);
          pos = remarkcopy.find_first_of( ' ' );
          return remarkcopy.substr(0,pos);
        }
      }
    }
    
  }//if( SpecUtils::icontains(remark, "det") )
  
  
  vector<string> split_contents;
  split( split_contents, remark, ", \t\r\n" );
  
  for( const string &field : split_contents )
  {
    if( (field.length() < 3) ||  !isdigit(static_cast<unsigned char>(field[field.size()-1]))
       || (field.length() > 4) ||  (field[1] != 'a') )
      continue;
    
    if( field[0]!='A' && field[0]!='B' && field[0]!='C' && field[0]!='D' )
      continue;
    
    return field;
  }//for( size_t i = 0; i < split_contents.size(); ++i )
  
  return "";
}//std::string detector_name_from_remark( const std::string &remark )
  

float pos_from_remark_helper( std::string &remark, const string &label )
{
  to_lower_ascii(remark);
  size_t pos = remark.find(label);
  
  if( pos == string::npos )
    throw std::runtime_error( "Not found" );
  
  pos = remark.find_first_not_of(" \t", pos + label.size());
  if( pos == string::npos )
    throw runtime_error( "No characters after '" + label + "'" );
  
  const string dxstr = remark.substr(pos);
  
  float dx = 0.0;
  if (!SpecUtils::parse_float(dxstr.c_str(), dxstr.size(), dx))
  {
#if( PERFORM_DEVELOPER_CHECKS )
    string msg = "dx_from_remark(...): couldnt convert to number: '" + dxstr + "' to float";
    log_developer_error(__func__, msg.c_str());
#endif
    throw std::runtime_error( "'" + dxstr + "' not numeric value."  );
  }
  
  // TODO: check units!
  
  return dx;
}//pos_from_remark_helper(...)


float dx_from_remark( std::string remark )
{
  return pos_from_remark_helper( remark, "dx=" );
}//float dx_from_remark( const std::string &remark )  


float dy_from_remark( std::string remark )
{
  return pos_from_remark_helper( remark, "dy=" );
}//float dy_from_remark( const std::string &remark )  


float dz_from_remark(std::string remark)
{
  return pos_from_remark_helper( remark, "dz=" );
}//float dz_from_remark(std::string remark)


/*
float distance_from_remark( std::string remark )
{
  const char *labels[] = { "@", "d=", "dist=", "distance=", "dist:", "distance:" };
  
  to_lower_ascii(remark);
  ireplace_all(remark, " ", "" );
  
  // TODO: implement this function
}//float distance_from_remark( std::string remark )
*/

std::string distance_from_pcf_title( const std::string &remark )
{
  // This function is pretty sad, at the moment
  
  size_t pos = remark.find("@");
  if( pos == string::npos )
    return "";
  
  pos = remark.find_first_not_of(" \t", pos + 1); //I dont actually think this is necassary
  if( pos == string::npos )
    return "";
  
  stringstream strm( remark.substr(pos) );
  
  double dist;
  if( !(strm >> dist) )
    return "";
  
  string units;
  strm >> units; //not checking!
  
  return std::to_string(dist) + " " + units;
}//std::string distance_from_pcf_title( const std::string &remark )


float dose_units_usvPerH( const char *str, const size_t str_length )
{
  if( !str || !str_length )
    throw runtime_error( "no dose units specified." );
  
  if( icontains( str, str_length, "uSv", 3 )
     || icontains( str, str_length, "\xc2\xb5Sv", 4) )
    return 1.0f;
  
  if( (icontains(str, str_length, "sv", 2) || icontains(str, str_length, "siev", 4))
     && (icontains(str, str_length, "micro",5) || icontains( str, str_length, "\xc2\xb5", 2)
         || (static_cast<uint8_t>(str[0]) == 194)) )
    return 1.0f;
    
  if( icontains( str, str_length, "nSv", 3 ) )
    return 0.001f;
  
  //One sievert equals 100 rem.
  if( icontains( str, str_length, "rem", 3 ) )
  {
    if( icontains( str, str_length, "&#xB5;", 6 )
       || icontains( str, str_length, "uRem", 4 )
       || icontains( str, str_length, "micro", 5 ) ) //micro
      return 0.01f;
    
    if( icontains( str, str_length, "milli", 5 )
       || icontains( str, str_length, "mRem", 4 ) ) //milli
      return 10.0f;
  }//if( str contains "rem" )
  
  throw runtime_error( "Unrecognized dose units '" + std::string(str,str+str_length) + "'" );
}//float dose_units_usvPerH( const char *str )

  
const std::string &convert_n42_instrument_type_from_2006_to_2012( const std::string &classcode )
{
  static const string PortalMonitor = "Portal Monitor";
  static const string SpecPortal = "Spectroscopic Portal Monitor";
  static const string RadionuclideIdentifier = "Radionuclide Identifier";
  static const string PersonalRadiationDetector = "Spectroscopic Personal Radiation Detector"; //hmm, prob not best
  static const string SurveyMeter = "Backpack or Personal Radiation Scanner";
  static const string Spectrometer = "Spectroscopic Personal Radiation Detector";
  
  if( iequals_ascii(classcode, "PortalMonitor") || iequals_ascii(classcode, "PVT Portal") )
    return PortalMonitor;
  else if( iequals_ascii(classcode, "SpecPortal") )
    return SpecPortal;
  else if( iequals_ascii(classcode, "RadionuclideIdentifier") )
    return RadionuclideIdentifier;
  else if( iequals_ascii(classcode, "PersonalRadiationDetector") )
    return PersonalRadiationDetector;
  else if( iequals_ascii(classcode, "SurveyMeter") )
    return SurveyMeter;
  else if( iequals_ascii(classcode, "Spectrometer") )
    return Spectrometer;
  
  return classcode;
}//const std::string &convert_n42_instrument_type_2006_to_2012( const std::string &input )
  
}//namespace SpecUtils
