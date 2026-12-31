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
#include <chrono>
#include <ostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <climits>
#include <float.h>

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"


#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/ParseUtils.h"

using namespace std;


/*
TEST_CASE( "Time float parse"  )
{
  ifstream file( "float_benchmark.csv" );
	
  assert( file.is_open() );
  
  vector<string> lines;
  size_t nchars = 0;
  string line;
  while( SpecUtils::safe_get_line(file, line) )
  {
    nchars += line.size();
    lines.push_back( line );
  }
  
  cout << "Read in " << lines.size() << " lines, and " << nchars << " bytes." << endl;
  
  const size_t ntimes = 100;
  
  std::chrono::high_resolution_clock::duration total_dur{};
  for( const string &val : lines )
  {
    const auto start = std::chrono::high_resolution_clock::now();
    for( size_t i = 0; i < ntimes; ++i )
    {
			vector<float> float_vals;
      SpecUtils::split_to_floats( val.c_str(), val.size(), float_vals );
    }
    const auto end = std::chrono::high_resolution_clock::now();
    
    total_dur += end - start;
  }//for( const string &val : lines )
  
  cout << "Took: " << std::chrono::duration_cast<std::chrono::milliseconds>(total_dur).count() << " ms to parse all the input." << endl;
}//TEST_CASE( time_float_parse  )
*/

#define CHECK_FRACTIONALLY_NEAR(a,b,c) do{ CHECK( fabs(a-b) <= c*std::max(fabs(a),fabs(b)) ); }while(0);
#define CHECK_NEAR(a,b,c) do{ CHECK( fabs(a-b) <= fabs(c) ); }while(0);

TEST_CASE( "split_to_floats"  )
{
	string input_string1= "5.5 4.5 3.5,34000000,1.23456,1.234567,1.2345678,1.23456789,.1,.01,.001,.0001,.00001,.000001,.0000001,.00000001";
	const vector<float> comparison_vector1{5.5f, 4.5f, 3.5f,34000000.0f,1.23456f,1.234567f,1.2345678f,1.23456789f,0.1f,0.01f,0.001f,0.0001f,0.00001f,0.000001f,0.0000001f,0.00000001f};
	vector<float> output_vector1, alt_output_vector1;
	SpecUtils::split_to_floats( input_string1, output_vector1 );
  cout << "STarting" << endl;
	SpecUtils::split_to_floats( &(input_string1[0]), alt_output_vector1, " ,\r\n\t", false );
  cout << "Ending" << endl;
  
  REQUIRE_EQ( output_vector1.size(), comparison_vector1.size() );
  REQUIRE_EQ( alt_output_vector1.size(), comparison_vector1.size() );
  
	for( int i = 0; i < output_vector1.size(); ++i )
	{
    CHECK_FRACTIONALLY_NEAR( comparison_vector1[i], output_vector1[i], 0.000001 );
	}

	for( int i = 0; i < alt_output_vector1.size(); ++i )
	{
    CHECK_FRACTIONALLY_NEAR( comparison_vector1[i], alt_output_vector1[i], 0.000001 );
  }
}


TEST_CASE( "parse_float" )
{
	const string good_input_strs[] = {
    "3.2", "-3.2", "+3.2", " 3.2 ", "\t\t\t\t3.2",
    "3.2\t ", "3.2\n", "\n3.2", "3.2 somestr", ".2",
    "2.", "+.2", "-.2", "1.23", "1.23E-6",
    "1.24E+4", "1.24E6", "1.24E06", "+1.24E+06", "+1.24E-06",
    "-1.24E-06", "1.2.3", "12. somestr", "12.somestr", "1.1E0",
    "-1.1E1", "+0.0", "-0", ".2Eeee", ".2E0eee",
    "-.22222E3", "13.2\0", "  3.22 \0\0", "3.2\08"
  };
  
	const float good_input_vals[] =  {
    3.2f, -3.2f, +3.2f, 3.2f, 3.2f,
    3.2f, 3.2f, 3.2f, 3.2f, .2f,
    2.0f, +.2f, -.2f, 1.23f, 1.23E-6f,
    1.24E+4f, 1.24E6f, 1.24E06f, +1.24E+06f, +1.24E-06f,
    -1.24E-06f, 1.2f, 12.0f, 12.0f, 1.1f,
    -11.0f, 0.0f, 0.0f, 0.2f, 0.2f,
    -222.22f, 13.2f, 3.22f, 3.2f
  };
	const string bad_input_strs[] = {"", "aa", "a2.3", "?+1.2", "somestr 3.4", "-\03.2", "- 99" };
	
	const size_t num_good_input_strs = sizeof(good_input_strs) / sizeof(good_input_strs[0]);
	const size_t num_good_inputs_vals = sizeof(good_input_vals) / sizeof(good_input_vals[0]);
	const size_t num_bad_inputs_strs = sizeof(bad_input_strs) / sizeof(bad_input_strs[0]);
	
  REQUIRE_EQ( num_good_input_strs, num_good_inputs_vals );
	
	
	for( size_t i = 0; i < num_good_input_strs; ++i )
	{
		float result;
		const string &s = good_input_strs[i];
		const bool ok = SpecUtils::parse_float( s.c_str(), s.size(), result );
		CHECK_MESSAGE( ok, "Failed to parse '" << s << " to a float'" );
		//CHECK_SMALL( result - good_input_vals[i], 0.00001*good_input_vals[i] )
    CHECK_FRACTIONALLY_NEAR( result, good_input_vals[i], 0.0001 );
	}

  for( size_t i = 0; i < num_bad_inputs_strs; ++i )
	{
		float result;
		const string &s = bad_input_strs[i];
		const bool ok = SpecUtils::parse_float( s.c_str(), s.size(), result );
		CHECK_MESSAGE( !ok, "Parsed '" << s << "' and got " << result << " when shouldnt have" );
		CHECK_EQ(result,0.0f);
	}
	
	
	{ 
		float result;
		const char *txt = "3.2";
	  bool ok = SpecUtils::parse_float( txt, strlen(txt)-1, result );
    CHECK( ok );
	  CHECK_EQ( result, 3.0f );
		
		ok = SpecUtils::parse_float( txt, strlen(txt)-2, result );
	  CHECK( (ok && result == 3.0f) );
		
		txt = "  +3.256 ";
	  ok = SpecUtils::parse_float( txt, strlen(txt)-3, result );
    CHECK( ok );
	  CHECK_EQ( result, 3.2f );
		
		txt = "\t0.2";
	  ok = SpecUtils::parse_float( txt, strlen(txt)-1, result );
    CHECK( ok );
    CHECK_EQ( result, 0.0f );
	}
	
	{
		float result;
	  bool ok = SpecUtils::parse_float( NULL, 0, result );
	  CHECK( !ok );
	}
	
}

/*
TEST_CASE( "check_multi_dots"  )
{
  // As of 20240307, these checks wont pass.
  bool ok;
  vector<float> results;
  const char *input;
  size_t inputlen;

  input = "661.7,-0.1.7,9.3";
  inputlen = strlen( input );
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( !ok );
  CHECK_EQ( results.size(), 2 );

  ok = SpecUtils::split_to_floats( input, results, ", ", false );
  CHECK( !ok );
  CHECK_EQ( results.size(), 2 );
}
*/


TEST_CASE( "check_trailing_characters"  )
{
  bool ok;
  vector<float> results;
  const char *input;
  size_t inputlen;

  input = "9.9, 88.3, 0, 10, 0.0, 9, -1 0 0.0 0,  1 , \t\n";
  inputlen = strlen( input );
  
  vector<float> good_input_vals{ 9.9, 88.3, 0, 10, 0.0, 9, -1, 0, 0.0, 0, 1 };
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );
  

  ok = SpecUtils::split_to_floats( input, results, " ,\t\n", false );
  CHECK( ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );


  input = "9.9 0.0 0 1 abs";
  inputlen = strlen( input );
  good_input_vals = vector<float>{ 9.9, 0.0, 0, 1 };
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( !ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );

  ok = SpecUtils::split_to_floats( input, results, " ", false );
  CHECK( !ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );
  
  
  input = "9.9 0.0 0 1 -";
  inputlen = strlen( input );
  good_input_vals = vector<float>{ 9.9, 0.0, 0, 1 };
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( !ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );

  ok = SpecUtils::split_to_floats( input, results, " ", false );
  CHECK( !ok );

  input = "9.9 0.0 0 1 +";
  inputlen = strlen( input );
  good_input_vals = vector<float>{ 9.9, 0.0, 0, 1 };
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( !ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );

  ok = SpecUtils::split_to_floats( input, results, " ", false );
  CHECK( !ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );

  input = "9.9 0.0 0 1 ";
  inputlen = strlen( input );
  good_input_vals = vector<float>{ 9.9, 0.0, 0, 1 };
  ok = SpecUtils::split_to_floats( input, inputlen, results );

  CHECK( ok );
  CHECK_EQ( results.size(), good_input_vals.size() );
  for( size_t i = 0; i < good_input_vals.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );
}

TEST_CASE( "text directly after a number" )
{
  // All of the parsing implementations should give the same answers for these; only a delimiter, or the start of another
  //  number, can come directly after a number.  Hexadecimal is not supported.
  struct Input
  {
    const char *text;
    bool ok;
    vector<float> values;
  };

  const vector<Input> inputs{
    { "3.0xyz",     false, {3.0f} },
    { "1 2x 3",     false, {1.0f, 2.0f} },
    { "1 2 3x",     false, {1.0f, 2.0f, 3.0f} },
    { "1;2",        false, {1.0f} },
    { "0x10",       false, {0.0f} },
    { "1e2f 2",     false, {100.0f} },
    { "3.0 keV",    false, {3.0f} },
    { "3.0.5",      true,  {3.0f, 0.5f} },
    { "3-2",        true,  {3.0f, -2.0f} },
    { "1.5-2E1 3",  true,  {1.5f, -20.0f, 3.0f} },
    { "5. 6",       true,  {5.0f, 6.0f} }
  };

  for( const Input &input : inputs )
  {
    const string text = input.text;
    CAPTURE( text );

    vector<float> results;
    CHECK_EQ( SpecUtils::split_to_floats( text, results ), input.ok );
    CHECK( results == input.values );

    results.clear();
    CHECK_EQ( SpecUtils::split_to_floats( text.c_str(), text.size(), results ), input.ok );
    CHECK( results == input.values );

    results.clear();
    CHECK_EQ( SpecUtils::split_to_floats( text.c_str(), results, " ,\t\r\n", false ), input.ok );
    CHECK( results == input.values );
  }//for( const Input &input : inputs )
}//TEST_CASE( "text directly after a number" )


TEST_CASE( "check non-null termination"  )
{
  //Make sure `split_to_floats` that takes in string length actually obeys length, and not
  //  null-termination.
  
  bool ok;
  vector<float> results;
  const char *input;
  size_t inputlen;
  
  input = "1 +2 3 4 5 6 7 8 9 10";
  vector<float> good_input_vals{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f };
  
  inputlen = 8;
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( ok );
  CHECK_EQ( results.size(), 4 );
  for( size_t i = 0; i < results.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );
  
  inputlen = 9;
  ok = SpecUtils::split_to_floats( input, inputlen, results );
  CHECK( ok );
  CHECK_EQ( results.size(), 4 );
  for( size_t i = 0; i < results.size(); ++i )
    CHECK_NEAR( results[i], good_input_vals[i], fabs(good_input_vals[i])*0.000001 );
}//TEST_CASE( "check non-null termination"  )


TEST_CASE( "leading delimiters" )
{
  // All float-parsing backends (boost, strtod, from_chars, fast_float) should skip leading
  //  delimiters, and a leading '+'; e.g., IEC 1455 lines, and ARAM "<channels> 0 0 ..." elements.
  vector<float> results;
  string input = " 93398.112000  93444.690000  1024";
  bool ok = SpecUtils::split_to_floats( input.c_str(), input.size(), results );
  CHECK( ok );
  REQUIRE_EQ( results.size(), 3 );
  CHECK_EQ( results[0], 93398.112f );
  CHECK_EQ( results[1], 93444.69f );
  CHECK_EQ( results[2], 1024.0f );

  input = "\t\r\n, +5 6,-7";
  ok = SpecUtils::split_to_floats( input.c_str(), input.size(), results );
  CHECK( ok );
  REQUIRE_EQ( results.size(), 3 );
  CHECK_EQ( results[0], 5.0f );
  CHECK_EQ( results[1], 6.0f );
  CHECK_EQ( results[2], -7.0f );

  input = "  +.5";
  ok = SpecUtils::split_to_floats( input.c_str(), input.size(), results );
  CHECK( ok );
  REQUIRE_EQ( results.size(), 1 );
  CHECK_EQ( results[0], 0.5f );

  // Only delimiters is valid, but gives no values
  input = " \t ";
  ok = SpecUtils::split_to_floats( input.c_str(), input.size(), results );
  CHECK( ok );
  CHECK( results.empty() );

  // Leading delimiters followed by text is still invalid
  input = "  abc 1";
  ok = SpecUtils::split_to_floats( input.c_str(), input.size(), results );
  CHECK( !ok );
  CHECK( results.empty() );

  vector<int> int_results;
  vector<long long> ll_results;
  input = "  +7, 8\t-9";
  ok = SpecUtils::split_to_ints( input.c_str(), input.size(), int_results );
  CHECK( ok );
  ok = SpecUtils::split_to_long_longs( input.c_str(), input.size(), ll_results );
  CHECK( ok );
  REQUIRE_EQ( int_results.size(), 3 );
  REQUIRE_EQ( ll_results.size(), 3 );
  CHECK_EQ( int_results[0], 7 );
  CHECK_EQ( int_results[1], 8 );
  CHECK_EQ( int_results[2], -9 );
  CHECK_EQ( ll_results[0], 7LL );
  CHECK_EQ( ll_results[2], -9LL );
}//TEST_CASE( "leading delimiters" )


TEST_CASE( "split_to_floats_cambio_fix"  )
{
  const char *input = "9.9, 88.3, 0, 10, 0.0, 9, -1 0 0.0 0,0,  1";

  vector<float> with_fix, without_fix;
  const bool with_fix_ok
  = SpecUtils::split_to_floats( input, with_fix, " ,\r\n\t", true );

  const bool without_fix_ok
  = SpecUtils::split_to_floats( input, without_fix, " ,\r\n\t", false );

  CHECK( with_fix_ok );
  CHECK( without_fix_ok );

  CHECK_EQ( with_fix.size(), 12 );
  CHECK_EQ( without_fix.size(), 12 );

  CHECK_EQ( with_fix[2], 0.0f );
  CHECK_EQ( without_fix[2], 0.0f );

  CHECK_EQ( with_fix[3], 10.0f );
  CHECK_EQ( without_fix[3], 10.0f );

  CHECK_EQ( with_fix[4], FLT_MIN );
  CHECK_EQ( without_fix[4], 0.0f );

  CHECK_EQ( with_fix[5], 9.0f );
  CHECK_EQ( without_fix[5], 9.0f );

  CHECK_EQ( with_fix[6], -1.0f );
  CHECK_EQ( without_fix[6], -1.0f );

  CHECK_EQ( with_fix[7], 0.0f );
  CHECK_EQ( without_fix[7], 0.0f );

  CHECK_EQ( with_fix[8], FLT_MIN );
  CHECK_EQ( without_fix[8], 0.0f );

  CHECK_EQ( with_fix[9], 0.0f );
  CHECK_EQ( without_fix[9], 0.0f );

  CHECK_EQ( with_fix[10], 0.0f );
  CHECK_EQ( without_fix[10], 0.0f );

  CHECK_EQ( with_fix[11], 1.0f );
  CHECK_EQ( without_fix[11], 1.0f );
}


TEST_CASE( "shouldnt_parse_any_floats"  )
{
  const char *input_strings[]
   = {
       "     Energy, Data",
       "TSA,12/7/2011,53:30.3,No Slot,,NB,1,1,1,1"
   };
  const size_t nstr = sizeof(input_strings) / sizeof(input_strings[0]);

  for( size_t i = 0; i < nstr; ++i )
  {
    vector<float> results, alt_results;
    string input_string = input_strings[i];

    bool success = SpecUtils::split_to_floats( input_string, results );
//    CHECK_EQ( success, false );
    CHECK_EQ( results.size(), 0 );

    success = SpecUtils::split_to_floats( &(input_string[0]), alt_results, " ,\r\n\t",false);
//    CHECK_EQ( success, false );
    CHECK_EQ( alt_results.size(), 0 );
  }
}


TEST_CASE( "split_to_floats2"  )
{
	string input_string2= "5.5, 4.5, 3.5";
	float temp2[] = {5.5, 4.5, 3.5};
	vector<float> output_vector2,alt_output_vector2;
	vector<float> comparison_vector2(temp2,temp2+3);
	SpecUtils::split_to_floats(input_string2,output_vector2);
	SpecUtils::split_to_floats(&(input_string2[0]),alt_output_vector2," ,\r\n\t",false);

  for(int i = 0; i < output_vector2.size(); ++i )
	{
		CHECK_EQ(comparison_vector2[i],output_vector2[i]);
	}

  for( int i = 0; i < alt_output_vector2.size(); ++i )
	{
		CHECK_EQ(comparison_vector2[i],alt_output_vector2[i]);
	}
}


TEST_CASE( "split_to_floats3"  )
{
  bool success;
  string input_string3= "0 1 2 3 0 1 2 3 0.0 1.0 2.0 3.0 0.0 1.0 2.0 3.0";
	float temp3[] = {0,1,2,3,0.0,1.0,2.0,3.0,0,1,2,3,0.0,1.0,2.0,3.0};
  const size_t temp3_len = sizeof(temp3)/sizeof(temp3[0]);

	vector<float> output_vector3,alt_output_vector3;
	vector<float> comparison_vector3(temp3,temp3+16);
	success = SpecUtils::split_to_floats(input_string3,output_vector3);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string3[0]),alt_output_vector3," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector3.size(), temp3_len );
  CHECK_EQ( alt_output_vector3.size(), temp3_len );

	for( int i = 0; i < output_vector3.size(); ++i )
	{
		CHECK_EQ(comparison_vector3[i],output_vector3[i]);
	}

	for( int i = 0; i < alt_output_vector3.size(); ++i )
	{
		CHECK_EQ(comparison_vector3[i],alt_output_vector3[i]);
	}


  string input_string4= "1.11 2.22 3.33 4.44 5.55";
	float temp4[] = {1.11, 2.22, 3.33, 4.44, 5.55};
  const size_t temp4_len = sizeof(temp4)/sizeof(temp4[0]);

	vector<float> output_vector4,alt_output_vector4;
	vector<float> comparison_vector4(temp4,temp4+5);
	success = SpecUtils::split_to_floats(input_string4,output_vector4);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string4[0]),alt_output_vector4," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector4.size(), temp4_len );
  CHECK_EQ( alt_output_vector4.size(), temp4_len );

	for( int i = 0; i < output_vector4.size(); ++i)
	{
		CHECK_EQ(comparison_vector4[i],output_vector4[i]);
	}

  for( int i=0; i < alt_output_vector4.size(); ++i )
	{
		CHECK_EQ(comparison_vector4[i],alt_output_vector4[i]);
	}


  string input_string5= "5.512345 4.512345 3.512345";
	float temp5[] = {5.512345f, 4.512345f, 3.512345f};
  const size_t temp5_len = sizeof(temp5)/sizeof(temp5[0]);

	vector<float> output_vector5,alt_output_vector5;
	vector<float> comparison_vector5(temp5,temp5+3);
	success = SpecUtils::split_to_floats(input_string5,output_vector5);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string5[0]),alt_output_vector5," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector5.size(), temp5_len );
  CHECK_EQ( alt_output_vector5.size(), temp5_len );


	for( int i = 0; i < output_vector5.size(); ++i )
	{
		CHECK_EQ(comparison_vector5[i],output_vector5[i]);
	}

	for (int i=0;i<alt_output_vector5.size();++i)
	{
		CHECK_EQ(comparison_vector5[i],alt_output_vector5[i]);
	}

  string input_string6= "5.5 1.234567";
	float temp6[] = {5.5f, 1.234567f};
  const size_t temp6_len = sizeof(temp6)/sizeof(temp6[0]);

	vector<float> output_vector6,alt_output_vector6;
	vector<float> comparison_vector6(temp6,temp6+2);
	success = SpecUtils::split_to_floats(input_string6,output_vector6);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string6[0]),alt_output_vector6," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector6.size(), temp6_len );
  CHECK_EQ( alt_output_vector6.size(), temp6_len );

	for( int i = 0; i < output_vector6.size(); ++i )
	{
		CHECK_EQ(comparison_vector6[i],output_vector6[i]);
	}

	for( int i = 0; i < alt_output_vector6.size(); ++i )
	{
		CHECK_EQ(comparison_vector6[i],alt_output_vector6[i]);
	}

  string input_string7= "5.5       4.67";
	float temp7[] = {5.5f, 4.67f};
  const size_t temp7_len = sizeof(temp7)/sizeof(temp7[0]);

	vector<float> output_vector7,alt_output_vector7;
	vector<float> comparison_vector7(temp7,temp7+2);
	success = SpecUtils::split_to_floats(input_string7,output_vector7);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string7[0]),alt_output_vector7," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector7.size(), temp7_len );
  CHECK_EQ( alt_output_vector7.size(), temp7_len );

  for( int i=0; i < output_vector7.size(); ++i )
	{
		CHECK_EQ(comparison_vector7[i],output_vector7[i]);
	}

	for( int i = 0; i < alt_output_vector7.size(); ++i )
	{
		CHECK_EQ(comparison_vector7[i],alt_output_vector7[i]);
	}

  string input_string8= "5.5,4.5,,3.5,,,,,2.5";
	float temp8[] = {5.5, 4.5, 3.5, 2.5};
  const size_t temp8_len = sizeof(temp8)/sizeof(temp8[0]);

	vector<float> output_vector8,alt_output_vector8;
	vector<float> comparison_vector8(temp8,temp8+4);
	success = SpecUtils::split_to_floats(input_string8,output_vector8);
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string8[0]),alt_output_vector8," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector8.size(), temp8_len );
  CHECK_EQ( alt_output_vector8.size(), temp8_len );

	for( int i = 0; i < output_vector8.size(); ++i )
	{
		CHECK_EQ(comparison_vector8[i],output_vector8[i]);
	}

	for( int i = 0; i < alt_output_vector8.size(); ++i )
	{
		CHECK_EQ(comparison_vector8[i],alt_output_vector8[i]);
	}

  //Note that the value before the decimal point must be smaller than 4294967296

  string input_string9= "-5.5 -4.5 -3.5,-3000000000,4294967000,5.0E9,-1.23456,-1.234567,-1.2345678,-1.23456789,-.1,-.01,-.001,-.0001,-.00001,-.000001,-.0000001,-.00000001,0,0.0,0.00,00.00,00.000,000.0000";
	float temp9[] = {-5.5f, -4.5f, -3.5f,-3000000000.0f,4294967000.0f,5.0E9f,-1.23456f,-1.234567f,-1.2345678f,-1.23456789f,-.1f,-.01f,-.001f,-.0001f,-.00001f,-.000001f,-.0000001f,-.00000001f,0.0f,0.0f,0.0f,0.0f,0.0f,0.0f };
  const size_t temp9_len = sizeof(temp9)/sizeof(temp9[0]);

	vector<float> output_vector9, alt_output_vector9;

	success = SpecUtils::split_to_floats( input_string9, output_vector9 );
  CHECK_EQ( success, true );
	SpecUtils::split_to_floats(&(input_string9[0]),alt_output_vector9," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector9.size(), temp9_len );
  CHECK_EQ( alt_output_vector9.size(), temp9_len );

  for(int i=0; i < output_vector9.size();++i)
	{
		CHECK_EQ(temp9[i],output_vector9[i]);
	}

	for (int i=0;i<alt_output_vector9.size();++i)
	{
		CHECK_EQ(temp9[i],alt_output_vector9[i]);
	}

  string input_string10= "2.5\r3.5\r4.5\r\n5.5\t6.5 +123,+1.23,-123,-1.23,-100,-1000,-10000,-100000,-1000000,-10000000,-100000000,-1000000000,-0,-0.0,-0.00,-0.000,-0.0,,0,1             2, 1\n\n\n\n2,1\r\r\r\r2,1\t\t\t\t2";
	float temp10[] = {2.5f,3.5f,4.5f,5.5f,6.5f,123.0f,1.23f,-123.0f,-1.23f,-100.0f,-1000.0f,-10000.0f,-100000.0f,-1000000.0f,-10000000.0f,-100000000.0f,-1000000000.0f,-0.0f,-0.0f,-0.00f,-0.0f,0.0f,+0.0f,1.0f,2.0f,1.0f,2.0f,1.0f,2.0f,1.0f,2.0f};
  const size_t temp10_len = sizeof(temp10) / sizeof(temp10[0]);

	vector<float> output_vector10,alt_output_vector10;
	vector<float> comparison_vector10(temp10,temp10+31);
	success = SpecUtils::split_to_floats( input_string10, output_vector10 );
  CHECK_EQ( success, true );

	success = SpecUtils::split_to_floats(&(input_string10[0]),alt_output_vector10," ,\r\n\t",false);
  CHECK_EQ( success, true );

  CHECK_EQ( output_vector10.size(), temp10_len);
  CHECK_EQ( alt_output_vector10.size(), temp10_len);

	for( int i = 0; i < output_vector10.size(); ++i )
	{
		CHECK_EQ(comparison_vector10[i],output_vector10[i]);
	}

	for (int i=0;i<alt_output_vector10.size();++i)
	{
		CHECK_EQ(comparison_vector10[i],alt_output_vector10[i]);
	}
}


TEST_CASE( "split_to_floats4"  )
{
  string input_string11= "1 2 3";
	const float temp11[] = { 1.0f, 2.0f, 3.0f };
	vector<float> output_vector11, alt_output_vector11;
	vector<float> comparison_vector11(temp11,temp11+3);
	SpecUtils::split_to_floats(input_string11,output_vector11);

	SpecUtils::split_to_floats(&(input_string11[0]),alt_output_vector11," ,\r\n\t",false);

  for(int i = 0; i < output_vector11.size(); ++i )
	{
		CHECK_EQ(comparison_vector11[i],output_vector11[i]);
	}

	for( int i = 0; i < alt_output_vector11.size(); ++i )
	{
		CHECK_EQ(comparison_vector11[i],alt_output_vector11[i]);
	}
}


TEST_CASE( "split_to_floats5"  )
{
  string input_string12= "1200.25\n3556 22222222";
	float temp12[] = {1200.25,3556,22222222};
	vector<float> output_vector12,alt_output_vector12;
	vector<float> comparison_vector12(temp12,temp12+3);
	SpecUtils::split_to_floats(input_string12,output_vector12);
	SpecUtils::split_to_floats(input_string12.c_str(),
		input_string12.length(),alt_output_vector12);

	for(int i=0; i < output_vector12.size();++i)
	{
		CHECK_EQ( comparison_vector12[i], output_vector12[i] );
	}

	for (int i=0;i<alt_output_vector12.size();++i)
	{
		CHECK_EQ( comparison_vector12[i], alt_output_vector12[i] );
	}
}


TEST_CASE( "split_to_floats6"  )
{
	string input_string13= "1.2e3,4.5e0,4.55e1,-1.2e3,-4.5e0,-4.55e1";
	float temp13[] = {1200,4.5,45.5,-1200,-4.5,-45.5};
	vector<float> output_vector13,alt_output_vector13;
	vector<float> comparison_vector13(temp13,temp13+6);
	SpecUtils::split_to_floats(input_string13,output_vector13);
	SpecUtils::split_to_floats(&(input_string13[0]),alt_output_vector13," ,\r\n\t",false);

  for( int i = 0; i < output_vector13.size(); ++i)
	{
		CHECK_EQ(comparison_vector13[i],output_vector13[i]);
	}

  for (int i=0;i<alt_output_vector13.size();++i)
	{
		CHECK_EQ(comparison_vector13[i],alt_output_vector13[i]);
	}
}

/*
TEST_CASE( "split_to_floats7"  )
{
  string input_string14= "\"1.23\", 1";
	float temp14[] = {1.23f,1.0f};
	vector<float> output_vector14,alt_output_vector14;
	vector<float> comparison_vector14(temp14,temp14+2);
	SpecUtils::split_to_floats(input_string14,output_vector14);
	SpecUtils::split_to_floats(&(input_string14[0]),alt_output_vector14," ,\r\n\t",false);
	for( int i = 0; i < output_vector14.size(); ++i )
	{
		CHECK_EQ(comparison_vector14[i],output_vector14[i]);
	}

	for( int i = 0; i < alt_output_vector14.size(); ++i )
	{
		CHECK_EQ(comparison_vector14[i],alt_output_vector14[i]);
	}
}


TEST_CASE( "split_to_floats8"  )
{
    string input_string15= "'1.23', 1";
	float temp15[] = {(float)1.23,(float)1};
	vector<float> output_vector15,alt_output_vector15;
	vector<float> comparison_vector15(temp15,temp15+2);
	SpecUtils::split_to_floats(input_string15,output_vector15);
	SpecUtils::split_to_floats(&(input_string15[0]),alt_output_vector15," ,\r\n\t",false);
	for(int i=1; i < output_vector15.size();++i)
	{
		CHECK_EQ(comparison_vector15[i],output_vector15[i]);

	}
	for (int i=0;i<alt_output_vector15.size();++i)
	{
		CHECK_EQ(comparison_vector15[i],alt_output_vector15[i]);
	}
}
*/

TEST_CASE( "split_to_ints"  )
{
//start of testing split_to_ints
    //if the function encounters a decimal point "." or any letter "e" (for exponents) at any location in the string, the operation exits
    //testing if 1000e-2 works or not, need to check all forms of (num)e(exponent)
    //1e1 =10 does not work
    //(1e1)=10 does not work
    //4.0 =4 does not work
    //upper int limit for function is 2147483647
    //1+1 is seen the same as 1,+1
    //(1+1)=2 breaks the function
    //(1)=1 breaks the function
  string input_string16= "1,2 3  \t4\r5\n6,,,,,7,8,9,10";
 	int temp16[] = {1,2,3,4,5,6,7,8,9,10};
	vector<int> output_vector16;
  vector<long long> output_vector16_ll;
	vector<int> comparison_vector16(temp16,temp16+10);
  bool ok = SpecUtils::split_to_ints(&(input_string16[0]),input_string16.size(),output_vector16);
  CHECK( ok );
  ok = SpecUtils::split_to_long_longs(&(input_string16[0]),input_string16.size(),output_vector16_ll);
  CHECK( ok );
  
  REQUIRE_EQ( output_vector16.size(), comparison_vector16.size() );
  REQUIRE_EQ( output_vector16_ll.size(), comparison_vector16.size() );
  
	for( size_t i=0; i < output_vector16.size(); ++i )
	{
		CHECK_EQ( comparison_vector16[i], output_vector16[i]);
    CHECK_EQ( comparison_vector16[i], output_vector16_ll[i]);
	}

  string input_string17= "11 45 67,678,67,,1,123,400,450\t56\r45\n11,000006,2147483646,2147483647,11";
 	int temp17[] = {11,45,67,678,67,1,123,400,450,56,45,11,6,2147483646,2147483647,11};
	vector<int> output_vector17;
  vector<long long> output_vector17_ll;
	vector<int> comparison_vector17(temp17,temp17+16);
  ok = SpecUtils::split_to_ints(&(input_string17[0]),input_string17.size(),output_vector17);
  CHECK( ok );
  ok = SpecUtils::split_to_long_longs(&(input_string17[0]),input_string17.size(),output_vector17_ll);
  CHECK( ok );
  
  REQUIRE_EQ( output_vector17.size(), comparison_vector17.size() );
  REQUIRE_EQ( output_vector17_ll.size(), comparison_vector17.size() );
  
	for( size_t i = 0; i < output_vector17.size(); ++i )
	{
		CHECK_EQ( comparison_vector17[i], output_vector17[i] );
    CHECK_EQ( output_vector17_ll[i], output_vector17[i] );
	}

  string input_string19= "1,+5,+0,-0,-1,-2,-300,0000000,1,1,11";
 	int temp19[] = {1,5,0,0,-1,-2,-300,0,1,1,11};
	vector<int> output_vector19;
  vector<long long> output_vector19_ll;
	vector<int> comparison_vector19(temp19,temp19+11);
	
  ok = SpecUtils::split_to_ints( &(input_string19[0]), input_string19.size(), output_vector19 );
  CHECK( ok );
  ok = SpecUtils::split_to_long_longs( &(input_string19[0]), input_string19.size(), output_vector19_ll );
  CHECK( ok );

  REQUIRE_EQ( output_vector19.size(), comparison_vector19.size() );
  REQUIRE_EQ( output_vector19_ll.size(), comparison_vector19.size() );
  
  for( size_t i = 1; i < output_vector19.size(); ++i )
	{
		CHECK_EQ( comparison_vector19[i], output_vector19[i] );
    CHECK_EQ( comparison_vector19[i], output_vector19_ll[i] );
	}

  // `long long` is guaranteed to be at least 64 bit, with range [-9223372036854775808, 9223372036854775807]
  const string input_string20 = "-9223372036854775808 0 9223372036854775807";
  const vector<long long> comparison_vector20{ -9223372036854775807LL, 0LL, 9223372036854775807LL };
  vector<long long> output_vector20;
  ok = SpecUtils::split_to_long_longs( &(input_string20[0]), input_string20.size(), output_vector20 );
  CHECK( ok );
  REQUIRE_EQ( output_vector20.size(), comparison_vector20.size() );
  for( size_t i = 1; i < output_vector20.size(); ++i )
  {
    CHECK_EQ( comparison_vector20[i], output_vector20[i] );
  }
  
  
  const string input_string21 = "0 1 2 aa";
  vector<int> output_vector21;
  vector<long long> output_vector21_ll;
  ok = SpecUtils::split_to_long_longs( &(input_string21[0]), input_string21.size(), output_vector21_ll );
  CHECK( !ok );
  ok = SpecUtils::split_to_ints( &(input_string21[0]), input_string21.size(), output_vector21 );
  CHECK( !ok );
  
}//TEST_CASE( "split_to_ints"  )


TEST_CASE( "parse_int/float/double" )
{
  // `SpecUtils::parse_int(...)`, `parse_float`, and `parse_double` ignore leading whitespace
  //  and trailing characters.
  
  std::string input = "50";
  int int_result;
  bool ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 50 );
  
  ok = SpecUtils::parse_int( &(input[0]), 1, int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 5 );
  
  input = "50 ";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 50 );
  
  ok = SpecUtils::parse_int( &(input[0]), 2, int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 50 );
  
  input = "-25";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, -25 );
  
  input = "-25";
  ok = SpecUtils::parse_int( &(input[0]), 2, int_result );
  CHECK( ok );
  CHECK_EQ( int_result, -2 );
  
  input = "0";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 0 );
  
  input = "-0";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 0 );
  
  input = "+0";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 0 );
  
  input = " 5";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 5 );
  
  input = "   +5";
  ok = SpecUtils::parse_int( &(input[0]), input.size(), int_result );
  CHECK( ok );
  CHECK_EQ( int_result, 5 );
  
  float float_result;
  double double_result;
  
  input = " 5";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 5.0f );
  CHECK_EQ( double_result, 5.0 );
  
  
  input = "5.00001";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 5.00001f );
  CHECK_EQ( double_result, 5.00001 );
  
  input = "+5.1";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 5.1f );
  CHECK_EQ( double_result, 5.1 );
  
  
  input = "-5.1";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, -5.1f );
  CHECK_EQ( double_result, -5.1 );
  
  input = "0";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 0.0f );
  CHECK_EQ( double_result, 0.0 );
  
  
  input = "+0.0000";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 0.0f );
  CHECK_EQ( double_result, 0.0 );
  
  input = "-0.0000";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 0.0f );
  CHECK_EQ( double_result, 0.0 );
  
  input = "+1.200E-3";
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, 1.200E-3f );
  CHECK_EQ( double_result, 1.200E-3 );
  
  
  
  input = std::to_string( std::numeric_limits<float>::max() );
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ok );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( float_result, std::numeric_limits<float>::max() );
  
  // When using boost::spirit to parse doubles, the very last digit of the parsed result may
  //  not be rounded correctly - we'll allow for it, I guess, by just testing down to floating point precision
  //string:              340282346638528859811704183484516925440.000000
  //Parsed double:      3.402823466385288e+38  //Note: std::numeric_limits<double>::digits10==15 (i.e., 15 decimal digits of accuracy)
  CHECK_EQ( static_cast<float>(double_result), std::numeric_limits<float>::max() );
  
  double double_input = std::numeric_limits<float>::max();
  double_input *= 10.0;
  input = std::to_string( double_input );
  ok = SpecUtils::parse_float( &(input[0]), input.size(), float_result );
  CHECK( ((ok && (std::isinf)(float_result)) || !ok) );
  ok = SpecUtils::parse_double( &(input[0]), input.size(), double_result );
  CHECK( ok );
  CHECK_EQ( static_cast<float>(0.1*double_result), std::numeric_limits<float>::max() );  //Just test to float precision - see note above
}//TEST_CASE( "parse_int/float/double" )

