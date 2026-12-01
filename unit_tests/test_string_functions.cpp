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

#include <string>
#include <vector>
#include <random>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdlib.h>
#ifndef _WIN32
#include <unistd.h>
#endif


#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#include "SpecUtils/Filesystem.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/ParseUtils.h"

using namespace std;


// I couldnt quite figure out how to access command line arguments
//  from doctest, so we'll just work around it a bit.
vector<string> g_cl_args;


int main(int argc, char** argv)
{
  for( int i = 0; i < argc; ++i )
    g_cl_args.push_back( argv[i] );
  
  return doctest::Context(argc, argv).run();
}


TEST_CASE( "testUtilityStringFunctions" ) {

  string indir;
  //indir = "/Users/wcjohns/rad_ana/SpecUtils/unit_tests/";
  for( size_t i = 1; (i+1) < g_cl_args.size(); ++i )
  {
    if( g_cl_args[i] == string("--indir") )
      indir = g_cl_args[i+1];
  }
  
  string test_in_file, test_out_file;
  const string potential_input_paths[] = { ".", indir,
    "..",
    "../..",
    "../unit_tests",
    "../../unit_tests"
    "../testing/",
    "../../testing/",
    "../../../testing/"
  };
  for( const string dir : potential_input_paths )
  {
    const string potential = SpecUtils::append_path( dir, "test_data/txt/test_string_functions_input.txt" );
    if( SpecUtils::is_file(potential) )
    {
      test_in_file = potential;
      test_out_file = SpecUtils::append_path( dir, "test_data/txt/test_string_functions_output.txt" );
    }
  }
  
  if( test_in_file.empty() )
    throw runtime_error( "Could not find 'test_string_functions_input.txt'"
                         " - you may need to specify the '--indir' command line argument" );
    
  // read in file containing utf8 encoded inputs
  ifstream utf8_input;
  utf8_input.open( test_in_file.c_str(), ios::in | ios::binary );
  if( !utf8_input.is_open() )
    throw std::runtime_error( "Can not open file " + test_in_file );
  
  string line;
  vector<string> tests, correctOutput;
  while( SpecUtils::safe_get_line(utf8_input, line)  )
    tests.emplace_back( std::move(line) );
  

  // read in file containing expected outputs
  ifstream utf8_output;
  utf8_output.open( test_out_file.c_str(), ios::in | ios::binary );
  if( !utf8_input.is_open() )
    throw std::runtime_error( "Can not open file " + test_out_file );
  
  while( SpecUtils::safe_get_line(utf8_output, line)  )
    correctOutput.emplace_back( std::move(line) );
  
  REQUIRE_GT( tests.size(), 0 );
  REQUIRE_GT( correctOutput.size(), 0 );
  
  
  //At the beggining of every line of test_string_functions_input.txt and
  //  test_string_functions_output.txt there is a number followed by a space
  //  indicating which function to test.
  
  size_t index1 = 0; // index of tests vector
  size_t index2 = 0; // index of correctOutput vector

  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "1" );
    
    string test = tests[index1].substr(2);
    SpecUtils::trim(test);
    CHECK_EQ(test, correctOutput[index2].substr(2));
    index1++; index2++;
  }while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0, 1) == "1" );
  
  // test empty string
  string s = "";
  SpecUtils::trim(s);
  CHECK_EQ(s, "");
  
  // test string with only whitespace
  s = "   ";
  SpecUtils::trim(s);
  CHECK_EQ(s, "");


  // tests for SpecUtils::to_lower(string &input) - 2 in text files
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "2" );
    
    string test = tests[index1].substr(2);
    
    //Currently there are non-ascii strings in the test data - skip them for now
    if( SpecUtils::utf8_str_len(test.c_str(),test.size()) == test.size() )
    {
      SpecUtils::to_lower_ascii(test);
      CHECK_EQ(test, correctOutput[index2].substr(2));
    }
    
    index1++; index2++;
  }while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0, 1) == "2" );
  
  
  // ASCII tests
  s = "     ";
  SpecUtils::to_lower_ascii(s);
  CHECK_EQ(s, "     ");
  s = "";
  SpecUtils::to_lower_ascii(s);
  CHECK_EQ(s, "");
  
  // tests for all printable ASCII characters
  string allASCII;
  for( int i = 32; i < 126; ++i )
    allASCII += (char)i;
  
  string correctAllASCII;
  for( int i = 32; i < 126; ++i)
  {
    if(i>64 && i<91)
      correctAllASCII += (char)(i+32);
    else
      correctAllASCII += (char)i;
  }
  
  SpecUtils::to_lower_ascii(allASCII);
  CHECK_EQ(allASCII, correctAllASCII);
  
  // tests for ASCII escape characters
  s = '\t';
  string correctS;
  correctS = '\t';
  SpecUtils::to_lower_ascii(s);
  CHECK_EQ(s, correctS);
  
  s = '\n';
  correctS = '\n';
  SpecUtils::to_lower_ascii(s);
  CHECK_EQ(s, correctS);
  
  s = '\r';
  correctS = '\r';
  SpecUtils::to_lower_ascii(s);
  CHECK_EQ(s, correctS);
  
  // test of ASCII string of random lenth and random characters
  random_device r;
  mt19937 m1(r());
  uniform_real_distribution<double> dist1(1, 100);
  mt19937 m2(r());
  uniform_real_distribution<double> dist2(1, 255);
  int random_length = (int)dist1(m1);
  
  string random_ASCII;
  string correct_random_ASCII;
  for(int i = 0; i < random_length; ++i )
  {
    int random = dist2(m2);
    random_ASCII += (char)(random);
    if(random>64 && random<91)
      correct_random_ASCII += (char)(random+32);
    else
      correct_random_ASCII += (char)(random);
  }
  
  SpecUtils::to_lower_ascii(random_ASCII);
  CHECK_EQ(random_ASCII, correct_random_ASCII);
  
  
  // test for SpecUtils::to_upper_ascii(string &input)
  // 3 in text files
  // string &input is found in testUtilityStringFunctions.txt
  // expected output is found in testUtilityStringFunctionsOutput.txt
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "3" );
    
    string test = tests[index1].substr(2);
    
    //Currently there are non-ascii strings in the test data - skip them for now
    if( SpecUtils::utf8_str_len(test.c_str(),test.size()) == test.size() )
    {
      SpecUtils::to_upper_ascii(test);
      CHECK_EQ(test, correctOutput[index2].substr(2));
    }
    
    index1++; index2++;
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0, 1) == "3");
  
  
  s = "     ";
  SpecUtils::to_upper_ascii(s);
  CHECK_EQ(s, "     ");
  
  s= "";
  SpecUtils::to_upper_ascii(s);
  CHECK_EQ(s, "");
  
  // test of all printable ASCII characters
  allASCII = "";
  for( int i = 32; i < 126; ++i )
    allASCII+= (char)i;
  
  correctAllASCII = "";
  for(int i = 32; i < 126; ++i)
  {
    if( i > 96 && i < 123)
      correctAllASCII += (char)(i-32);
    else
      correctAllASCII += (char)i;
  }
  SpecUtils::to_upper_ascii(allASCII);
  CHECK_EQ(allASCII, correctAllASCII);
  
  // tests for ASCII escape characters
  s = '\t';
  correctS = '\t';
  SpecUtils::to_upper_ascii(s);
  CHECK_EQ(s, correctS);
  
  s = '\n';
  correctS = '\n';
  SpecUtils::to_upper_ascii(s);
  CHECK_EQ(s, correctS);
  
  s = '\r';
  correctS = '\r';
  SpecUtils::to_upper_ascii(s);
  CHECK_EQ(s, correctS);
  
  // test for ASCII string of random length with random characters
  random_length = (int)dist1(m1);

  random_ASCII = "";
  correct_random_ASCII = "";
  for( int i = 0; i < random_length; ++i)
  {
    int random = dist2(m2);
    
    random_ASCII += (char)(random);
    if(random>96 && random<123) {
      correct_random_ASCII += (char)(random-32);
    }
    else
      correct_random_ASCII += (char)(random);
  }//
  SpecUtils::to_upper_ascii(random_ASCII);
  CHECK_EQ(random_ASCII, correct_random_ASCII);
  
  // tests for SpecUtils::iequals_ascii(const char *str, const char *test)
  // 4 in text file
  // each *str is tested with two *test with the first expected to pass and second to fail
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "4" );
    
    string message;
    string test = tests[index1].substr(2);
    
    if( SpecUtils::utf8_str_len(test.c_str(),test.size()) == test.size() )
    {
      message = test + "  " + correctOutput[index2].substr(2);
      CHECK_MESSAGE(SpecUtils::iequals_ascii(test.c_str(), correctOutput[index2].substr(2).c_str()), message);
    }
    
    index2++;
    
    if( SpecUtils::utf8_str_len(test.c_str(),test.size()) == test.size() )
    {
      message = test + "  " + correctOutput[index2].substr(2);
      CHECK_MESSAGE(!SpecUtils::iequals_ascii(test.c_str(), correctOutput[index2].substr(2).c_str()), message);
    }
    
    index1++;
    index2++;
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0, 1) == "4");
  
  s = "    ";
  string q;
  CHECK( !SpecUtils::iequals_ascii(s.c_str(), q.c_str()) );
  
  // tests for SpecUtils::contains(const string &line, const char *label)
  // 5 in text file
  // each &line is tested with two *label with the first expected to pass and second to fail
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "5" );
    
    string teststr = tests[index1].substr(2);
    string substr = correctOutput[index2].substr(2);
    string message = "Test string is '" + teststr + "', and searching for substring '" + substr + "' (should find)";
    CHECK_MESSAGE(SpecUtils::contains(teststr, substr.c_str()), message);
    index2++;
    substr = correctOutput[index2];
    message = "Test string is '" + teststr + "', and searching for substring '" + substr + "' (should NOT find)";
    CHECK_MESSAGE(!SpecUtils::contains(teststr, substr.c_str()), message);
    index2++; index1++;
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0,1) == "5" );
  
  const char *e = "";
  CHECK( !SpecUtils::contains(q, e) );


  // tests for SpecUtils::icontains(string &line, const char *label)
  // 6 in text file
  // each &line is tested with two *label with the first expected to pass and second to fail
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "6" );
    
    string teststr = tests[index1].substr(2);
    string substr = correctOutput[index2].substr(2);
    string message = "Line being searched is '" + teststr + "', with substring '" + correctOutput[index2] + "' (should find)";
    CHECK_MESSAGE(SpecUtils::icontains(teststr, substr.c_str()), message);
    index2++;
    substr = correctOutput[index2].substr(2);
    message = "Line being searched is '" + teststr + "', with substring '" + correctOutput[index2] + "' (should NOT find)";
    CHECK_MESSAGE(!SpecUtils::icontains(teststr, substr.c_str()), message);
    index2++; index1++;
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0,1) == "6");
  
  
  // Make sure searches for empty substrings return false
  CHECK( !SpecUtils::icontains( "TestLine", "" ) );
  CHECK( !SpecUtils::icontains( string("TestLine"), "" ) );
  CHECK( !SpecUtils::contains( "TestLine", "" ) );
  CHECK( !SpecUtils::contains( string("TestLine"), "" ) );
  
  CHECK( !SpecUtils::istarts_with( string("TestLine"), "" ) );
  CHECK( !SpecUtils::istarts_with( string("TestLine"), string("") ) );
  CHECK( !SpecUtils::starts_with( string("TestLine"), "" ) );
  CHECK( !SpecUtils::iends_with( string("TestLine"), string("") ) );
  
  CHECK_EQ( SpecUtils::ifind_substr_ascii( string("TestLine"), ""), string::npos );

  // tests for SpecUtils::starts_with(string &line, const char* label)
  // 7 in text file
  // each &line is test with two *label with the first expected to pass and second to fail
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "7" );
    
    string test = tests[index1].substr(2);
    string message = test + "  " + correctOutput[index2];
    CHECK_MESSAGE(SpecUtils::starts_with(test, correctOutput[index2].substr(2).c_str()), message);
    index2++;
    message = test + "  " + correctOutput[index2];
    CHECK_MESSAGE(!SpecUtils::starts_with(test, correctOutput[index2].substr(2).c_str()), message);
    index1++; index2++;
  }while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0,1) == "7");


  // tests for SpecUtils::split(vector<string> &resutls, string &input, const char *delims)
  // 8 in text file
  do
  {
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "8" );
    
    string input = tests[index1].substr(2);
    index1++;
    string delims = tests[index1];
    index1++;
    
    vector<string> results;
    SpecUtils::split(results, input, delims.c_str());
    int expected_length = atoi(correctOutput[index2].substr(2).c_str());
    int length = (int)(results.size());
    CHECK_EQ(expected_length, length);
    index2++;
    for(int i=0; i<length; i++) {
      CHECK_EQ(results[i], correctOutput[index2].substr(2));
      index2++;
    }
    results.clear();
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0,1) == "8");
  
  
  string input = "hello how are you doing 543 342 ";
  string originalInput = input;
  const char* delims = "";
  vector<string> results;
  SpecUtils::split(results, input, delims);
  CHECK(results.size() == 1);
  CHECK_EQ(results[0], input);

  SpecUtils::split( results, ",,,hello how are,,", ", " );
  CHECK_EQ(results.size(), 3);
  CHECK_EQ(results[0], "hello");
  CHECK_EQ(results[1], "how");
  CHECK_EQ(results[2], "are");
  
  SpecUtils::split( results, ",,,hello how are,,", "," );
  CHECK_EQ(results.size(), 1);
  CHECK_EQ(results[0], "hello how are");
  
  SpecUtils::split( results, ",hello,,  how     are  ", ", " );
  CHECK_EQ(results.size(), 3);
  CHECK_EQ(results[0], "hello");
  CHECK_EQ(results[1], "how");
  CHECK_EQ(results[2], "are");
  
  SpecUtils::split( results, ", hello,,  how     are  ", " ;" );
  CHECK_EQ(results.size(), 4);
  CHECK_EQ(results[0], ",");
  CHECK_EQ(results[1], "hello,,");
  CHECK_EQ(results[2], "how");
  CHECK_EQ(results[3], "are");
  
  
  SpecUtils::split( results, "hello, how, are,", "," );
  CHECK_EQ(results.size(), 3);
  CHECK_EQ(results[0], "hello");
  CHECK_EQ(results[1], " how");
  CHECK_EQ(results[2], " are");
  
  input = "hello how are you doing 543 342 ";
  SpecUtils::split_no_delim_compress( results, input, "" );
  CHECK(results.size() == 1);
  CHECK_EQ(results[0], input);

  input = "hello how are you doing 543 342 ";
  SpecUtils::split_no_delim_compress( results, input, "," );
  CHECK(results.size() == 1);
  CHECK_EQ(results[0], input);

  input = ",,,hello how are you doing 543 342 ,,";
  SpecUtils::split_no_delim_compress( results, input, "," );
  CHECK(results.size() == 6);
  CHECK(results[0].empty());
  CHECK(results[1].empty());
  CHECK(results[2].empty());
  CHECK_EQ(results[3], "hello how are you doing 543 342 ");
  CHECK(results[4].empty());
  CHECK(results[5].empty());


  input = ",A, AAA";
  SpecUtils::split_no_delim_compress( results, input, ", " );
  CHECK(results.size() == 4);
  CHECK(results[0].empty());
  CHECK_EQ(results[1], "A");
  CHECK(results[2].empty());
  CHECK_EQ(results[3], "AAA");

  input = ",A, AAA ";
  SpecUtils::split_no_delim_compress( results, input, ", " );
  CHECK( results.size() == 5 );
  CHECK_EQ( results[3], "AAA" );
  CHECK( results[4].empty() );
    

  // tests for SpecUtils::ireplace_all(string &input, const char *pattern, const char *replacement)
  // 9 in text file
  do
  {
    //Failed to replace '\x5f\x54' with '\x54' in '\x20\xffffffff\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\xffffff9b\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x54\x54\x3c\x50\x4d\x54'.
	  //Expected: '\x20\xffffffff\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\xffffff9b\x54\x54\x3c\x50\x4d\x54' (length 21)
	  //Got:      '\x20\xffffffff\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x25\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\xffffff9b\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x5f\x54\x54\x3c\x50\x4d\x54' (length 3e).

  
    REQUIRE_LT( index1, tests.size() );
    REQUIRE_LT( index2, correctOutput.size() );
    REQUIRE_EQ( tests[index1].substr(0,1), correctOutput[index2].substr(0,1) );
    REQUIRE_EQ( tests[index1].substr(0,1), "9" );
    
    string input = tests[index1].substr(2);
    index1++;
    string pattern = tests[index1].substr(2);
    index1++;
    string replacement = tests[index1].substr(2);
    index1++;
    SpecUtils::ireplace_all(input, pattern.c_str(), replacement.c_str());
    CHECK_EQ(input, correctOutput[index2].substr(2));
    index2++;
  } while( (index1 < tests.size()) && (index2 < correctOutput.size()) && tests[index1].substr(0,1) == "9" );
  
  
  //istarts_with
  //iends_with
  //starts_with
  //erase_any_character

  
  
}

TEST_CASE( "checkIFind" )
{
  string corpus = "Hello Dude";
  const char *substr = "dude";
  size_t correct_substr_pos = 6;
  size_t substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "Dude";
  substr = "Dude";
  correct_substr_pos = 0;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  
  corpus = "Dude what";
  substr = "Dude";
  correct_substr_pos = 0;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "Dude  what";
  substr = "  ";
  correct_substr_pos = 4;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  
  corpus = "Dude what";
  substr = "--";
  correct_substr_pos = std::string::npos;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  
  corpus = "--";
  substr = "---";
  correct_substr_pos = std::string::npos;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);

  corpus = "-a--";
  substr = "---";
  correct_substr_pos = std::string::npos;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);

  corpus = "-a--";
  substr = "-";
  correct_substr_pos = 0;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "-a--";
  substr = "--";
  correct_substr_pos = 2;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  
  corpus = "A";
  substr = "a";
  correct_substr_pos = 0;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "Aa";
  substr = "a";
  correct_substr_pos = 0;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "A - BEACh";
  substr = "bEACH";
  correct_substr_pos = 4;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "shor";
  substr = "LongerString";
  correct_substr_pos = string::npos;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
  
  corpus = "12345";
  substr = "23";
  correct_substr_pos = 1;
  substr_pos = SpecUtils::ifind_substr_ascii(corpus, substr);
  CHECK_EQ(substr_pos, correct_substr_pos);
}//TEST_CASE( checkIFind )



TEST_CASE( "testPrintCompact" )
{
  using namespace std;
  
//   auto printtest = [](float energy, size_t prec ){
//   cout << "assert( SpecUtils::printCompact(" << std::setprecision(7) << energy << ","
//   << prec << ") == \"" << SpecUtils::printCompact( energy, prec ) << "\" );" << endl;
//   };
//
//   cout << endl << endl;
//
//   printtest( 0.00000001, 2 );
//   printtest( 0.00001, 7 );
//   printtest( 0.00001, 1 );
//   printtest( 1.0001, 3 );
//   printtest( 1.0001, 4 );
//   printtest( 1.0001, 5 );
//   printtest( 1.0001, 6 );
//   printtest( 100000, 2 );
//   printtest( 80999, 2 );
//   printtest( 89999, 2 );
//   printtest( 99999, 2 );
//   printtest( 100000, 8 );
//   printtest( 100000000, 2 );
//   printtest( 1.2345, 1 );
//   printtest( 1.2345, 2 );
//   printtest( 1.2345, 3 );
//   printtest( 1.2345, 4 );
//   printtest( 1.2345, 5 );
//   printtest( 1.2345, 6 );
//   printtest( 1.2345, 7 );
//   printtest( 1234.5, 4 );
//   printtest( 1234.5, 5 );
//   printtest( 1235.5, 4 );
//   printtest( 1235.5, 5 );
//   printtest( -1234.5, 5 );
//
//   printtest( 999.9, 2 );
//   printtest( 999.9, 3 );
//   printtest( 999.9, 4 );
//   printtest( 999.9, 5 );
//
//   printtest( 0.9999, 1 );
//   printtest( 0.9999, 2 );
//   printtest( 0.9999, 3 );
//   printtest( 0.9999, 4 );
//
//   printtest( 0.998, 3 );
//   printtest( 0.998, 2 );
//   printtest( 0.998, 1 );
//
//   printtest( -0.998, 3 );
//   printtest( -0.998, 2 );
//   printtest( -0.998, 1 );
//
//   printtest( 1.998, 1 );
//   printtest( 1.998, 2 );
//   printtest( 1.998, 3 );
//   printtest( 1.998, 4 );
//
//   printtest( -1.998, 1 );
//   printtest( -1.998, 2 );
//   printtest( -1.998, 3 );
//   printtest( -1.998, 4 );
//
//
//   printtest( 0.00998, 1 );
//   printtest( 0.00998, 2 );
//   printtest( 0.00998, 3 );
//   printtest( 0.00998, 4 );
//   printtest( 0.00998, 5 );
//   printtest( 0.00998, 6 );
//
//   cout << endl << endl;
//
  CHECK( SpecUtils::printCompact(1e-08,2) == "1E-8" );
  CHECK( SpecUtils::printCompact(1e-05,7) == "1E-5" );
  CHECK( SpecUtils::printCompact(1e-05,1) == "1E-5" );
  CHECK( SpecUtils::printCompact(1.0001,3) == "1" );
  CHECK( SpecUtils::printCompact(1.0001,4) == "1" );
  CHECK( SpecUtils::printCompact(1.0001,5) == "1.0001" );
  CHECK( SpecUtils::printCompact(1.0001,6) == "1.0001" );
  CHECK( SpecUtils::printCompact(100000,2) == "1E5" );
  CHECK( SpecUtils::printCompact(80999,2) == "80999" );
  CHECK( SpecUtils::printCompact(89999,2) == "9E4" );
  CHECK( SpecUtils::printCompact(99999,2) == "1E5" );
  CHECK( SpecUtils::printCompact(100000,8) == "1E5" );
  CHECK( SpecUtils::printCompact(1e+08,2) == "1E8" );
  CHECK( SpecUtils::printCompact(1.2345,1) == "1" );
  CHECK( SpecUtils::printCompact(1.2345,2) == "1.2" );
  CHECK( SpecUtils::printCompact(1.2345,3) == "1.23" );
  CHECK( SpecUtils::printCompact(1.2345,4) == "1.234" );
  CHECK( SpecUtils::printCompact(1.2345,5) == "1.2345" );
  CHECK( SpecUtils::printCompact(1.2345,6) == "1.2345" );
  CHECK( SpecUtils::printCompact(1.2345,7) == "1.2345" );
  CHECK( SpecUtils::printCompact(1234.5,4) == "1234" );
  CHECK( SpecUtils::printCompact(1234.5,5) == "1234.5" );
  CHECK( SpecUtils::printCompact(1235.5,4) == "1236" );
  CHECK( SpecUtils::printCompact(1235.5,5) == "1235.5" );
  CHECK( SpecUtils::printCompact(-1234.5,5) == "-1234.5" );
  CHECK( SpecUtils::printCompact(999.9,2) == "1E3" );
  CHECK( SpecUtils::printCompact(999.9,3) == "1E3" );
  CHECK( SpecUtils::printCompact(999.9,4) == "999.9" );
  CHECK( SpecUtils::printCompact(999.9,5) == "999.9" );
  CHECK( SpecUtils::printCompact(0.9999,1) == "1" );
  CHECK( SpecUtils::printCompact(0.9999,2) == "1" );
  CHECK( SpecUtils::printCompact(0.9999,3) == "1" );
  CHECK( SpecUtils::printCompact(0.9999,4) == "0.9999" );
  CHECK( SpecUtils::printCompact(0.998,3) == "0.998" );
  CHECK( SpecUtils::printCompact(0.998,2) == "1" );
  CHECK( SpecUtils::printCompact(0.998,1) == "1" );
  CHECK( SpecUtils::printCompact(-0.998,3) == "-0.998" );
  CHECK( SpecUtils::printCompact(-0.998,2) == "-1" );
  CHECK( SpecUtils::printCompact(-0.998,1) == "-1" );
  CHECK( SpecUtils::printCompact(1.998,1) == "2" );
  CHECK( SpecUtils::printCompact(1.998,2) == "2" );
  CHECK( SpecUtils::printCompact(1.998,3) == "2" );
  CHECK( SpecUtils::printCompact(1.998,4) == "1.998" );
  CHECK( SpecUtils::printCompact(-1.998,1) == "-2" );
  CHECK( SpecUtils::printCompact(-1.998,2) == "-2" );
  CHECK( SpecUtils::printCompact(-1.998,3) == "-2" );
  CHECK( SpecUtils::printCompact(-1.998,4) == "-1.998" );
  CHECK( SpecUtils::printCompact(0.00998,1) == "0.01" );
  CHECK( SpecUtils::printCompact(0.00998,2) == "0.01" );
  CHECK( SpecUtils::printCompact(0.00998,3) == "0.00998" );
  CHECK( SpecUtils::printCompact(0.00998,4) == "0.00998" );
  CHECK( SpecUtils::printCompact(0.00998,5) == "0.00998" );
  CHECK( SpecUtils::printCompact(0.00998,6) == "0.00998" );
  CHECK( SpecUtils::printCompact(std::numeric_limits<double>::infinity(),6) == "inf" );
  CHECK( SpecUtils::printCompact(std::numeric_limits<double>::quiet_NaN(),6) == "nan" );
  
  auto check_range = []( const double lower, const double upper ){
    const size_t nchecks = 100;
    std::default_random_engine generator;
    std::uniform_real_distribution<double> flt_distribution(lower,upper);
    std::uniform_int_distribution<size_t> int_distribution(1,9);
    
    for( size_t i = 0; i < nchecks; ++i )
    {
      const double number = flt_distribution(generator);
      const size_t nsig = int_distribution(generator);
      const string strval = SpecUtils::printCompact( number, nsig );
      
      double readinval;
      const int nread = sscanf( strval.c_str(), "%lf", &readinval );
      CHECK( nread == 1 );
      
      const double eps = 0.5 * std::pow(10.0, -(nsig - 1)) * fabs(number);

     //Example: if number is 1.2345E12 --> 1234.5E9, printed to 4 sig figs, then eps is 0.5*1.2345E9

      CHECK( fabs( fabs(number) - fabs(readinval) ) <= eps );
      CHECK( (number==0.0 || readinval==0.0 || (std::signbit(number) == std::signbit(readinval))) );
    }
  };//check_range(...)
  
  check_range(-1.0,1.0);
  check_range(-2.1,2.1);
  check_range(-1000000.0,10000000.0);
  check_range(-1.0E32,1.0E32);
}//void testPrintCompact()


TEST_CASE( "testValidUtf8" )
{
  using namespace SpecUtils;
  
  // Valid UTF-8 strings
  const char* valid_utf8_strings[] = {
    "Hello, World!",               // Basic ASCII
    "Привет",                       // Cyrillic
    "こんにちは",                   // Japanese
    "😊",                           // Emoji
    "\xE2\x9C\x94",                // Check mark (U+2714)
    "\xF0\x9F\x98\x81",            // Grinning face (U+1F600)
    "\xE2\x82\xAC",                // Euro sign (U+20AC)
    "\xF0\x9F\x8C\x90",            // Earth globe (U+1F30D)
    "\xF0\x9F\x92\xA9",            // Money bag (U+1F4B0)
  };
  
  for (const auto& str : valid_utf8_strings) {
    CHECK(valid_utf8(str, std::strlen(str)));
  }
  
  // Invalid UTF-8 strings
  const char* invalid_utf8_strings[] = {
    "\x80",                         // Invalid start byte
    "\xC3\x28",                     // Invalid continuation byte
    "\xE2\x82\x28",                 // Invalid continuation byte
    "\xF0\x28\x8C\x28",             // Invalid continuation byte
    "\xF0\x9F\x98\x28",             // Invalid continuation byte
    "\xC3\xA9\xC3\x28",             // Mixed valid and invalid
    "\xE2\x82\xAC\xE2\x28",         // Mixed valid and invalid
    "\xF0\x9F\x92\xA9\xF0\x28",     // Mixed valid and invalid
  };
  
  for (const auto& str : invalid_utf8_strings) {
    CHECK(!valid_utf8(str, std::strlen(str)));
  }
  
  
  // Edge cases
  CHECK(valid_utf8("", 0)); // Empty string
  CHECK(valid_utf8("\xC2\xA9", 2)); // Single valid UTF-8 character (©)
  CHECK(!valid_utf8("\xC2", 1)); // Incomplete multibyte sequence
  CHECK(!valid_utf8("\xE2\x82", 2)); // Incomplete multibyte sequence
  CHECK(!valid_utf8("\xF0\x9F\x98", 3)); // Incomplete multibyte sequence
  
  // Large valid UTF-8 string
  std::string large_valid_utf8(10000, 'a'); // A large string of 'a's
  CHECK(valid_utf8(large_valid_utf8.c_str(), large_valid_utf8.size()));
  
  // Large invalid UTF-8 string
  std::string large_invalid_utf8(10000, '\x80'); // A large string of invalid bytes
  CHECK(!valid_utf8(large_invalid_utf8.c_str(), large_invalid_utf8.size()));
}//TEST_CASE( "testValidUtf8" )


TEST_CASE( "testCp1251ToUtf8" )
{
  using namespace SpecUtils;

  // Genuine cp1251-encoded "Привет" (single bytes 0xCF 0xF0 0xE8 0xE2 0xE5 0xF2) - this is
  // NOT valid UTF-8, so it should be converted to the correct UTF-8 encoding.
  const std::string privet_cp1251 = "\xCF\xF0\xE8\xE2\xE5\xF2";
  const std::string privet_utf8   = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"; // "Привет"
  CHECK_EQ( cp1251_to_utf8( privet_cp1251 ), privet_utf8 );

  // Input that is ALREADY valid UTF-8 (with non-ASCII bytes) must be passed through
  // unchanged, otherwise it would be double-encoded / corrupted.
  CHECK_EQ( cp1251_to_utf8( privet_utf8 ), privet_utf8 );
  CHECK_EQ( cp1251_to_utf8( "こんにちは" ), std::string("こんにちは") );
  CHECK_EQ( cp1251_to_utf8( "\xE2\x82\xAC" ), std::string("\xE2\x82\xAC") ); // Euro sign U+20AC

  // Pure ASCII is identical under either interpretation.
  CHECK_EQ( cp1251_to_utf8( "Detector 1" ), std::string("Detector 1") );

  // Empty string.
  CHECK_EQ( cp1251_to_utf8( std::string() ), std::string() );

  // A single high cp1251 byte is not valid UTF-8 on its own, so it is still converted.
  // cp1251 0xC0 -> U+0410 (Cyrillic capital A) -> UTF-8 0xD0 0x90.
  CHECK_EQ( cp1251_to_utf8( "\xC0" ), std::string("\xD0\x90") );
}//TEST_CASE( "testCp1251ToUtf8" )


TEST_CASE( "testCp1252ToUtf8" )
{
  using namespace SpecUtils;

  // Spanish text from a Genie 2000 CNF: "configuración", "días" in Windows-1252
  CHECK_EQ( cp1252_to_utf8( "configuraci\xF3n" ), std::string("configuraci\xC3\xB3n") );
  CHECK_EQ( cp1252_to_utf8( "7 d\xED" "as" ), std::string("7 d\xC3\xAD" "as") );

  // 0x80-0x9F differ from ISO-8859-1: 0x80 is the Euro sign, 0x93/0x94 curly quotes
  CHECK_EQ( cp1252_to_utf8( "\x80" "5" ), std::string("\xE2\x82\xAC" "5") );
  CHECK_EQ( cp1252_to_utf8( "\x93" "a" "\x94" ), std::string("\xE2\x80\x9C" "a" "\xE2\x80\x9D") );

  // The five undefined bytes become U+FFFD
  CHECK_EQ( cp1252_to_utf8( "\x81" ), std::string("\xEF\xBF\xBD") );

  // Valid UTF-8, including ASCII, and empty strings are unchanged
  CHECK_EQ( cp1252_to_utf8( "configuraci\xC3\xB3n" ), std::string("configuraci\xC3\xB3n") );
  CHECK_EQ( cp1252_to_utf8( "\xE2\x82\xAC" ), std::string("\xE2\x82\xAC") );
  CHECK_EQ( cp1252_to_utf8( "Detector 1" ), std::string("Detector 1") );
  CHECK_EQ( cp1252_to_utf8( std::string() ), std::string() );
}//TEST_CASE( "testCp1252ToUtf8" )
