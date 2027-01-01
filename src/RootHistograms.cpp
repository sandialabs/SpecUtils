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
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <istream>
#include <utility>
#include <algorithm>
#include <stdexcept>

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include <zlib.h>
#endif

#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/RootHistograms.h"

using namespace std;

/*
 The layout of a ROOT file
 -------------------------
 
 All numbers are big-endian.
 
 The file starts with "root", the version, and where the first record is (`fBEGIN`, 100 for files written by ROOT, 64 for
 Geant4).  From there on the file is a series of records, each starting with a header, that is called a "key":
 
   int32   number of bytes of the record, including this header; is negative for unused space
   int16   version of the key; if more than 1000 then the two positions below are 64 bit
   int32   number of bytes of the object, when uncompressed
   uint32  date and time
   int16   number of bytes of this header
   int16   cycle; each time an object of the same name is written this goes up by one
   int32   position of this record
   int32   position of the directory the object is in
   string  class name, name, and title of the object
 
 The first record is of the top directory, which says where the list of what is in the directory is: another record, whose
 contents is the number of objects, followed by the keys of all the objects.  The list is written when the file is closed (or
 saved), so if that didnt happen we have to go through all the records.
 
 Sub-directories are objects of class TDirectory or TDirectoryFile, and have their own list.
 
 The layout of an object
 -----------------------
 
 The parts of an object from each of its base classes are nested; a TH2D is made of
   TH2D{ TH2{ TH1{ TNamed{ TObject, name, title }, TAttLine, TAttFill, TAttMarker, ... }, ... }, bin contents }
 
 Each of these layers starts with a 16 bit version of the class; usually before this is a 32 bit count of the bytes in the
 layer, marked by the bit 0x40000000 being set (so if we dont know the rest of a layer, we can skip to the end of it).  But:
 - Files from Geant4 do not have the byte count for the TH1D, TH2D, TH2, and TH1 layers.  They always have version 3 of TH1, so
   we know the layout.
 - TObject, and arrays of numbers, never have a byte count.
 
 This file was written from looking at what is in files, and from the publicly known layout; it has not had code taken from any
 other implementation.
 */

namespace
{
  // Not enough that a file could use up the memory of a server, but still 64 million bins of a TH2D.
  const size_t ns_max_object_size = 512u * 1024u * 1024u;
  const size_t ns_max_num_cells = 100u * 1000u * 1000u;
  
  // The limits that follow are for a whole file, since a small file can have a lot of objects that are all at the same place in the
  //  file, and that each decompress to something large.
  const uint64_t ns_max_total_object_size = 2048ull * 1024u * 1024u;
  
  // A key takes around 80 bytes, so these are well beyond any sensible file.
  const uint64_t ns_max_key_list_size = 64u * 1024u * 1024u;
  const size_t ns_max_num_keys = 100u * 1000u;
  const size_t ns_max_num_problems = 1000;
  
  // Each object in a directory has the full path of the directory, so this can not be allowed to be very long.
  const size_t ns_max_name_size = 512;
  const size_t ns_max_path_size = 1024;
  
  // When looking through a file that wasnt closed, how many records to look at; trees have a record for each 32 kB or so.
  const size_t ns_max_records_scanned = 5u * 1000u * 1000u;
  
  const int ns_max_directory_depth = 32;
  const int ns_max_list_depth = 8;
  const size_t ns_max_list_objects = 20u * 1000u;
  
  // For all the lists of a file.  An object in a list can be less than 10 bytes, but takes a lot more memory than this once read.
  const size_t ns_max_total_list_objects = 100u * 1000u;
  
  // Text longer than this (ex., a macro, or a configuration saved in the file) is cut off.
  const size_t ns_max_text_size = 4096;
  
  // How much of the text in the file is looked at; is more than the above, as white space is removed.
  const size_t ns_max_raw_text_size = 4 * ns_max_text_size;
  
  // The first part of the headers of records is a fixed size, and nearly always the text also fits in this.
  const size_t ns_typical_key_size = 512;
  
  const uint32_t ns_byte_count_bit = 0x40000000u;
  const uint32_t ns_class_bit      = 0x80000000u;
  const uint32_t ns_new_class_tag  = 0xFFFFFFFFu;
  
  typedef std::shared_ptr<const std::vector<unsigned char>> DataPtr;
  
  
  /** Makes text from the file into valid UTF-8, on a single line, and not too long. */
  string clean_text( const string &input )
  {
    // Text from before UTF-8 was common, will usually be the Western European code page (ex., for "µs", or "°").
    const string text = SpecUtils::cp1252_to_utf8( input );
    
    string answer;
    answer.reserve( text.size() );
    bool space_needed = false;
    for( const char c : text )
    {
      const unsigned char u = static_cast<unsigned char>( c );
      if( (u <= 0x20) || (u == 0x7F) )
      {
        space_needed = !answer.empty();
        continue;
      }
      
      if( space_needed )
        answer += ' ';
      space_needed = false;
      answer += c;
    }//for( const char c : text )
    
    if( answer.size() > ns_max_text_size )
      SpecUtils::utf8_limit_str_size( answer, ns_max_text_size );
    
    return answer;
  }//string clean_text( const string &input )
  
  
  string clean_name( const string &input )
  {
    string name = clean_text( input );
    if( name.size() > ns_max_name_size )
    {
      // Objects are told apart by their names, so end it with a hash (FNV-1a) of the whole name
      uint64_t hash = 14695981039346656037ull;
      for( const char c : input )
        hash = (hash ^ static_cast<unsigned char>( c )) * 1099511628211ull;
      
      char ending[32];
      snprintf( ending, sizeof(ending), "...%016llx", static_cast<unsigned long long>( hash ) );
      SpecUtils::utf8_limit_str_size( name, ns_max_name_size - strlen( ending ) );
      name += ending;
    }//if( the name is too long )
    
    return name;
  }//string clean_name( const string &input )
  
  
  string join_path( const string &directory, const string &name )
  {
    return directory.empty() ? name : (directory + "/" + name);
  }
  
  
  void add_problem( vector<string> &problems, const string &problem )
  {
    if( problems.size() < ns_max_num_problems )
      problems.push_back( problem );
  }
  
  
  size_t value_size( const SpecUtils::RootHistograms::ValueType type )
  {
    using SpecUtils::RootHistograms::ValueType;
    
    switch( type )
    {
      case ValueType::Int8:    return 1;
      case ValueType::Int16:   return 2;
      case ValueType::Int32:   return 4;
      case ValueType::Float32: return 4;
      case ValueType::Int64:   return 8;
      case ValueType::Float64: return 8;
    }//switch( type )
    
    assert( 0 );
    return 8;
  }//size_t value_size( const ValueType type )
  
  
  uint32_t big_endian_32( const unsigned char * const d )
  {
    return (static_cast<uint32_t>(d[0]) << 24) | (static_cast<uint32_t>(d[1]) << 16)
           | (static_cast<uint32_t>(d[2]) << 8) | static_cast<uint32_t>(d[3]);
  }
  
  
  uint64_t big_endian_64( const unsigned char * const d )
  {
    return (static_cast<uint64_t>( big_endian_32(d) ) << 32) | static_cast<uint64_t>( big_endian_32(d + 4) );
  }
  
  
  double big_endian_double( const unsigned char * const d )
  {
    static_assert( sizeof(double) == 8, "A double needs to be 8 bytes" );
    const uint64_t bits = big_endian_64( d );
    double value;
    memcpy( &value, &bits, sizeof(value) );
    return value;
  }
  
  
  /** Reads numbers and text from memory, throwing an exception instead of going past the end. */
  class Reader
  {
  public:
    /** Only the first `limit` bytes of the data are used.  `data` must outlive this object. */
    Reader( const vector<unsigned char> &data, const size_t limit )
    : m_data( data.data() ), m_size( std::min( limit, data.size() ) ), m_pos( 0 )
    {
    }
    
    size_t pos() const { return m_pos; }
    size_t remaining() const { return m_size - m_pos; }
    
    void seek( const size_t pos )
    {
      if( pos > m_size )
        throw runtime_error( "position is past the end of the data" );
      m_pos = pos;
    }
    
    void skip( const size_t num_bytes )
    {
      take( num_bytes );
    }
    
    uint8_t read_uint8()
    {
      return *take( 1 );
    }
    
    int16_t read_int16()
    {
      const unsigned char * const d = take( 2 );
      return static_cast<int16_t>( static_cast<uint16_t>( (static_cast<unsigned>(d[0]) << 8) | d[1] ) );
    }
    
    uint32_t read_uint32()
    {
      return big_endian_32( take( 4 ) );
    }
    
    int32_t read_int32()
    {
      return static_cast<int32_t>( read_uint32() );
    }
    
    uint64_t read_uint64()
    {
      return big_endian_64( take( 8 ) );
    }
    
    double read_double()
    {
      return big_endian_double( take( 8 ) );
    }
    
    /** Text with its length before it; if it is very long, only the first part of it is returned. */
    string read_string()
    {
      size_t length = read_uint8();
      if( length == 255 )
        length = read_uint32();
      const unsigned char * const d = take( length );
      
      if( length > ns_max_raw_text_size )
      {
        // Dont stop in the middle of a UTF-8 character, or the text will no longer be recognized as being UTF-8
        length = ns_max_raw_text_size;
        for( size_t i = 0; (i < 3) && ((d[length] & 0xC0) == 0x80); ++i )
          --length;
      }//if( the text is very long )
      
      return string( reinterpret_cast<const char *>(d), length );
    }
    
    /** Text that ends with a zero; is only used for class names. */
    string read_c_string()
    {
      const size_t max_length = 256;
      string answer;
      while( answer.size() < max_length )
      {
        const char c = static_cast<char>( read_uint8() );
        if( c == '\0' )
          return answer;
        answer += c;
      }
      throw runtime_error( "a class name is too long" );
    }
    
  private:
    const unsigned char *take( const size_t num_bytes )
    {
      if( num_bytes > remaining() )
        throw runtime_error( "data ended unexpectedly" );
      const unsigned char * const answer = m_data + m_pos;
      m_pos += num_bytes;
      return answer;
    }
    
    const unsigned char *m_data;
    size_t m_size;
    size_t m_pos;
  };//class Reader
  
  
  /** The header of a record. */
  struct RawKey
  {
    int64_t num_bytes;      // Including the header
    int64_t object_size;
    size_t header_size;
    int cycle;
    uint64_t position;
    uint64_t directory_position;
    string class_name, name, title;
  };//struct RawKey
  
  
  /** Reads the header, with the number of bytes being allowed to be negative (i.e., unused space) only if so asked; then nothing
   else will be filled out.
   */
  RawKey read_raw_key( Reader &reader, const bool allow_unused = false )
  {
    const size_t start_pos = reader.pos();
    
    RawKey key;
    key.num_bytes = reader.read_int32();
    key.object_size = 0;
    key.header_size = 0;
    key.cycle = 0;
    key.position = key.directory_position = 0;
    
    if( allow_unused && (key.num_bytes <= 0) )
      return key;
    
    const int version = reader.read_int16();
    key.object_size = reader.read_int32();
    reader.read_uint32(); // date and time
    const int header_size = reader.read_int16();
    key.cycle = reader.read_int16();
    
    if( (key.num_bytes <= 0) || (key.object_size < 0) || (header_size <= 0) || (key.num_bytes < header_size) )
      throw runtime_error( "invalid header of an object" );
    key.header_size = static_cast<size_t>( header_size );
    
    if( version > 1000 )
    {
      key.position = reader.read_uint64();
      // The highest 16 bits are used by ROOT for something else
      key.directory_position = reader.read_uint64() & 0x0000FFFFFFFFFFFFull;
    }else
    {
      key.position = reader.read_uint32();
      key.directory_position = reader.read_uint32();
    }
    
    key.class_name = clean_name( reader.read_string() );
    key.name = clean_name( reader.read_string() );
    const string title = reader.read_string();
    
    // Otherwise a lot of (made up) records could share the same long text
    if( (reader.pos() - start_pos) > key.header_size )
      throw runtime_error( "invalid header of an object" );
    
    key.title = clean_text( title );
    
    return key;
  }//RawKey read_raw_key( Reader &reader )
  
  
  SpecUtils::RootHistograms::Key to_key( const RawKey &raw, const string &directory )
  {
    SpecUtils::RootHistograms::Key key;
    key.directory = directory;
    key.name = raw.name;
    key.title = raw.title;
    key.class_name = raw.class_name;
    key.cycle = raw.cycle;
    key.data_offset = raw.position + raw.header_size;
    key.data_size = static_cast<size_t>( raw.num_bytes - static_cast<int64_t>(raw.header_size) );
    key.object_size = static_cast<size_t>( raw.object_size );
    key.header_size = raw.header_size;
    return key;
  }//Key to_key( const RawKey &raw, const string &directory )
  
  
  bool is_directory_class( const string &class_name )
  {
    return (class_name == "TDirectory") || (class_name == "TDirectoryFile");
  }
  
  
  /** The part of a directory that says where the list of what is in it is. */
  struct DirectoryRecord
  {
    int version;
    uint32_t creation_time;
    int32_t num_bytes_keys;
    uint64_t position;
    uint64_t keys_position;
  };//struct DirectoryRecord
  
  // The size, if positions are 64 bit
  const size_t ns_directory_record_size = 42;
  
  
  DirectoryRecord read_directory_record( const vector<unsigned char> &data )
  {
    Reader reader( data, data.size() );
    
    DirectoryRecord record;
    record.version = reader.read_int16();
    record.creation_time = reader.read_uint32();
    reader.read_uint32(); // Time of last change
    record.num_bytes_keys = reader.read_int32();
    reader.read_int32();  // Number of bytes of the name
    if( record.version > 1000 )
    {
      record.position = reader.read_uint64();
      reader.read_uint64(); // Position of parent
      record.keys_position = reader.read_uint64();
    }else
    {
      record.position = reader.read_uint32();
      reader.read_uint32();
      record.keys_position = reader.read_uint32();
    }
    
    if( record.version <= 0 )
      throw runtime_error( "invalid directory" );
    
    return record;
  }//DirectoryRecord read_directory_record( const vector<unsigned char> &data )
  
  
  /** ROOT packs a date and time into 32 bits; returns empty text if not valid. */
  string date_time_to_string( const uint32_t packed )
  {
    const int year = static_cast<int>( packed >> 26 ) + 1995;
    const int month = static_cast<int>( (packed >> 22) & 0xF );
    const int day = static_cast<int>( (packed >> 17) & 0x1F );
    const int hour = static_cast<int>( (packed >> 12) & 0x1F );
    const int minute = static_cast<int>( (packed >> 6) & 0x3F );
    const int second = static_cast<int>( packed & 0x3F );
    
    if( (packed == 0) || (month < 1) || (month > 12) || (day < 1) || (hour > 23) || (minute > 59) || (second > 60) )
      return "";
    
    char buffer[64];
    snprintf( buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d", year, month, day, hour, minute, second );
    return buffer;
  }//string date_time_to_string( const uint32_t packed )
  
  
  /** Adds entries to `keys`, keeping only the highest cycle for each name (and class, since a histogram and a tree may have
   the same name).  `index` is used to find earlier entries.
   */
  template<class KeyType>
  void add_highest_cycle( vector<KeyType> &keys, map<string,size_t> &index, const string &directory, KeyType &&key )
  {
    const string id = directory + '\0' + key.name + '\0' + key.class_name;
    const pair<map<string,size_t>::iterator,bool> pos = index.insert( make_pair( id, keys.size() ) );
    if( pos.second )
      keys.push_back( std::move(key) );
    else if( key.cycle > keys[pos.first->second].cycle )
      keys[pos.first->second] = std::move(key);
  }//void add_highest_cycle(...)
  
  
  /** Decompresses the data of an object.
   
   The data is a series of blocks, each of at most 16 MB when uncompressed, and with a 9 byte header: two characters for the
   algorithm, one byte for the method, and the compressed and uncompressed sizes, as 3 byte little-endian numbers.
   */
  DataPtr decompress( const vector<unsigned char> &input, const size_t output_size )
  {
    const size_t header_size = 9;
    
    shared_ptr<vector<unsigned char>> output = make_shared<vector<unsigned char>>();
    
    // `output_size` is only what the file claims, so we wont allocate memory for it without there being data to back it up
    output->reserve( ((output_size / 16) < input.size()) ? output_size : (16 * input.size()) );
    
    size_t pos = 0;
    while( output->size() < output_size )
    {
      if( (input.size() - pos) < header_size )
        throw runtime_error( "compressed data ended unexpectedly" );
      
      const unsigned char * const header = &(input[pos]);
      const string algorithm( reinterpret_cast<const char *>(header), 2 );
      const size_t block_size = static_cast<size_t>(header[3]) | (static_cast<size_t>(header[4]) << 8)
                                | (static_cast<size_t>(header[5]) << 16);
      const size_t block_output_size = static_cast<size_t>(header[6]) | (static_cast<size_t>(header[7]) << 8)
                                       | (static_cast<size_t>(header[8]) << 16);
      pos += header_size;
      
      if( algorithm == "ZS" )
        throw runtime_error( "is compressed with ZSTD, which is not supported (zlib and LZ4 are)" );
      if( algorithm == "XZ" )
        throw runtime_error( "is compressed with LZMA, which is not supported (zlib and LZ4 are)" );
      if( algorithm == "CS" )
        throw runtime_error( "is compressed with the method of very old ROOT versions, which is not supported" );
      if( (algorithm != "ZL") && (algorithm != "L4") )
        throw runtime_error( "is compressed with an unknown method, or is damaged" );
      
      if( !block_size || !block_output_size || (block_size > (input.size() - pos))
         || (block_output_size > (output_size - output->size())) )
        throw runtime_error( "compressed data is not valid" );
      
      const unsigned char * const block = &(input[pos]);
      const size_t output_pos = output->size();
      
      if( algorithm == "L4" )
      {
        // There is a checksum (xxHash64) of the compressed data before it, that we wont check; its size is included in the block size
        const size_t checksum_size = 8;
        if( block_size <= checksum_size )
          throw runtime_error( "compressed data is not valid" );
        
        output->resize( output_pos + block_output_size );
        if( !SpecUtils::RootHistograms::decompress_lz4_block( block + checksum_size, block_size - checksum_size,
                                                              &((*output)[output_pos]), block_output_size ) )
          throw runtime_error( "LZ4 compressed data is not valid" );
      }else
      {
#if( SpecUtils_ENABLE_URI_SPECTRA )
        output->resize( output_pos + block_output_size );
        uLongf result_size = static_cast<uLongf>( block_output_size );
        const int result = uncompress( &((*output)[output_pos]), &result_size, block, static_cast<uLong>( block_size ) );
        if( (result != Z_OK) || (static_cast<size_t>(result_size) != block_output_size) )
          throw runtime_error( "zlib compressed data is not valid" );
#else
        throw runtime_error( "is compressed with zlib, which this software was built without support for" );
#endif
      }//if( LZ4 ) / else( zlib )
      
      pos += block_size;
    }//while( output->size() < output_size )
    
    return output;
  }//DataPtr decompress( const vector<unsigned char> &input, const size_t output_size )
  
  
  /** What is needed to decode an object, or an object within it. */
  struct ObjectContext
  {
    DataPtr data;
    
    /** Positions given within an object are from the start of its header; see #class_name_at */
    size_t header_size;
    int cycle;
    
    /** How many more objects in lists can be read from the file; is never null. */
    size_t *num_list_objects_left;
  };//struct ObjectContext
  
  
  /** The start of the part of an object that is from one of its (base) classes. */
  struct Layer
  {
    int version;
    
    /** If there was a byte count, so `end` is valid. */
    bool has_end;
    size_t end;
  };//struct Layer
  
  
  Layer read_layer( Reader &reader )
  {
    Layer layer;
    layer.has_end = false;
    layer.end = 0;
    
    if( reader.remaining() >= 6 )
    {
      const size_t start = reader.pos();
      const uint32_t count = reader.read_uint32();
      if( count & ns_byte_count_bit )
      {
        const size_t num_bytes = static_cast<size_t>( count & ~ns_byte_count_bit );
        if( (num_bytes < 2) || (num_bytes > reader.remaining()) )
          throw runtime_error( "invalid byte count" );
        
        layer.has_end = true;
        layer.end = reader.pos() + num_bytes;
        layer.version = reader.read_int16();
        return layer;
      }//if( there is a byte count )
      
      reader.seek( start );
    }//if( there could be a byte count )
    
    layer.version = reader.read_int16();
    return layer;
  }//Layer read_layer( Reader &reader )
  
  
  /** Skips a layer we dont need anything from; this always needs a byte count. */
  void skip_layer( Reader &reader )
  {
    const Layer layer = read_layer( reader );
    if( !layer.has_end )
      throw runtime_error( "unexpected layout" );
    reader.seek( layer.end );
  }//void skip_layer( Reader &reader )
  
  
  void skip_tobject( Reader &reader )
  {
    const uint32_t is_referenced_bit = 0x10;
    
    read_layer( reader );
    reader.read_uint32(); // unique ID
    const uint32_t bits = reader.read_uint32();
    if( bits & is_referenced_bit )
      reader.skip( 2 );
  }//void skip_tobject( Reader &reader )
  
  
  void read_tnamed( Reader &reader, string &name, string &title )
  {
    const Layer layer = read_layer( reader );
    skip_tobject( reader );
    name = clean_name( reader.read_string() );
    title = clean_text( reader.read_string() );
    if( layer.has_end )
      reader.seek( layer.end );
  }//void read_tnamed( Reader &reader, string &name, string &title )
  
  
  /** Reads a TArrayD, or similar. */
  SpecUtils::RootHistograms::NumberArray read_array( Reader &reader, const DataPtr &data,
                                                     const SpecUtils::RootHistograms::ValueType type )
  {
    const int32_t num_values = reader.read_int32();
    const size_t size_each = value_size( type );
    if( (num_values < 0) || (static_cast<size_t>(num_values) > (reader.remaining() / size_each)) )
      throw runtime_error( "invalid length of an array" );
    
    const SpecUtils::RootHistograms::NumberArray answer( data, reader.pos(), static_cast<size_t>(num_values), type );
    reader.skip( static_cast<size_t>(num_values) * size_each );
    return answer;
  }//NumberArray read_array(...)
  
  
  /** Reads if an axis is to be displayed as time, and the format to use.  `reader` is a copy, as we may need to try twice. */
  bool read_time_display( Reader reader, const size_t end, const bool has_second_status, bool &is_time, string &format )
  {
    try
    {
      if( has_second_status )
        reader.skip( 2 );
      const uint8_t flag = reader.read_uint8();
      const string text = reader.read_string();
      if( (flag > 1) || (reader.pos() > end) )
        return false;
      for( const char c : text )
      {
        if( static_cast<unsigned char>(c) < 0x20 )
          return false;
      }
      
      is_time = (flag == 1);
      format = clean_text( text );
      return true;
    }catch( std::exception & )
    {
    }
    
    return false;
  }//bool read_time_display(...)
  
  
  SpecUtils::RootHistograms::Axis read_axis( Reader &reader, const DataPtr &data )
  {
    using SpecUtils::RootHistograms::ValueType;
    using SpecUtils::RootHistograms::NumberArray;
    
    const Layer layer = read_layer( reader );
    if( !layer.has_end )
      throw runtime_error( "unexpected layout of an axis" );
    if( layer.version < 5 )
      throw runtime_error( "was written by a version of ROOT that is too old" );
    
    SpecUtils::RootHistograms::Axis axis;
    string name;
    read_tnamed( reader, name, axis.title );
    skip_layer( reader ); // TAttAxis; colors, fonts, and such
    
    const int32_t num_bins = reader.read_int32();
    axis.num_bins = (num_bins > 0) ? static_cast<size_t>( num_bins ) : size_t(0);
    axis.lower = reader.read_double();
    axis.upper = reader.read_double();
    
    const NumberArray edges = read_array( reader, data, ValueType::Float64 );
    if( edges.size() == (axis.num_bins + 1) )
    {
      axis.edges.resize( edges.size() );
      for( size_t i = 0; i < edges.size(); ++i )
        axis.edges[i] = edges.at( i );
      
      // These should be the same already, but then only one of them needs to be checked when deciding if values are reasonable
      axis.lower = axis.edges.front();
      axis.upper = axis.edges.back();
    }else if( !edges.empty() )
    {
      throw runtime_error( "has inconsistent bin edges" );
    }
    
    // The rest is not essential, so if it isnt as expected we wont worry.
    if( (reader.pos() + 8) <= layer.end )
    {
      reader.skip( 8 ); // The range of bins to display
      
      // ROOT added a second set of status bits here at some version between 6 and 9; so for the ones in question we'll take what
      //  makes sense.
      const bool maybe_second_status = (layer.version > 6);
      if( !maybe_second_status || !read_time_display( reader, layer.end, true, axis.time_display, axis.time_format ) )
        read_time_display( reader, layer.end, false, axis.time_display, axis.time_format );
    }//if( there is enough data for display information )
    
    reader.seek( layer.end );
    
    return axis;
  }//Axis read_axis( Reader &reader )
  
  
  void check_axis( const SpecUtils::RootHistograms::Axis &axis )
  {
    if( axis.num_bins < 1 )
      throw runtime_error( "has an invalid number of bins" );
    
    if( !std::isfinite(axis.lower) || !std::isfinite(axis.upper) || !(axis.lower < axis.upper)
       || !std::isfinite(axis.upper - axis.lower) )
      throw runtime_error( "has an invalid axis range" );
    
    for( size_t i = 0; i < axis.edges.size(); ++i )
    {
      if( !std::isfinite(axis.edges[i]) || (i && !(axis.edges[i-1] < axis.edges[i])) )
        throw runtime_error( "has invalid bin edges" );
    }
  }//void check_axis( const Axis &axis )
  
  
  bool value_type_for_letter( const char letter, SpecUtils::RootHistograms::ValueType &type )
  {
    using SpecUtils::RootHistograms::ValueType;
    
    switch( letter )
    {
      case 'C': type = ValueType::Int8;    return true;
      case 'S': type = ValueType::Int16;   return true;
      case 'I': type = ValueType::Int32;   return true;
      case 'L': type = ValueType::Int64;   return true;  // Only in recent ROOT versions; the class name isnt checked with a file
      case 'F': type = ValueType::Float32; return true;
      case 'D': type = ValueType::Float64; return true;
      default: break;
    }//switch( letter )
    
    return false;
  }//bool value_type_for_letter(...)
  
  
  shared_ptr<SpecUtils::RootHistograms::Histogram> read_histogram( const ObjectContext &context, Reader &reader,
                                                                   const string &class_name )
  {
    using SpecUtils::RootHistograms::Axis;
    using SpecUtils::RootHistograms::ValueType;
    using SpecUtils::RootHistograms::Histogram;
    
    assert( class_name.size() == 4 );
    
    shared_ptr<Histogram> hist = make_shared<Histogram>();
    hist->class_name = class_name;
    hist->cycle = context.cycle;
    hist->num_dimensions = (class_name[2] == '2') ? 2 : 1;
    
    ValueType type = ValueType::Float64;
    if( !value_type_for_letter( class_name[3], type ) )
      throw runtime_error( "unknown type of histogram" );
    
    read_layer( reader ); // TH1D, TH2F, etc.
    
    Layer th2_layer;
    th2_layer.version = 0;
    th2_layer.has_end = false;
    th2_layer.end = 0;
    if( hist->num_dimensions == 2 )
      th2_layer = read_layer( reader );
    
    const Layer th1_layer = read_layer( reader );
    if( th1_layer.version < 2 )
      throw runtime_error( "was written by a version of ROOT that is too old" );
    if( !th1_layer.has_end && (th1_layer.version != 3) )
      throw runtime_error( "unexpected layout" );
    
    read_tnamed( reader, hist->name, hist->title );
    skip_layer( reader ); // TAttLine
    skip_layer( reader ); // TAttFill
    skip_layer( reader ); // TAttMarker
    
    reader.read_int32();  // The total number of bins; we'll check the length of the array of contents instead
    hist->x = read_axis( reader, context.data );
    hist->y = read_axis( reader, context.data );
    read_axis( reader, context.data ); // z-axis
    
    reader.skip( 2*2 );   // How to draw as a bar chart
    hist->entries = reader.read_double();
    reader.skip( 4*8 );   // Sum of weights, of weights squared, and these times x
    reader.skip( 3*8 );   // Maximum and minimum to display, and normalization to display with
    read_array( reader, context.data, ValueType::Float64 ); // Contour levels
    hist->sum_weights_squared = read_array( reader, context.data, ValueType::Float64 );
    
    if( th1_layer.has_end )
    {
      reader.seek( th1_layer.end );
    }else
    {
      // Is from Geant4
      reader.read_string();  // Drawing option
      skip_layer( reader );  // List of functions
    }
    
    if( hist->num_dimensions == 2 )
    {
      if( th2_layer.has_end )
        reader.seek( th2_layer.end );
      else
        reader.skip( 4*8 );  // Scale factor, and sums of weights times y, y*y, and x*y
    }
    
    hist->contents = read_array( reader, context.data, type );
    
    check_axis( hist->x );
    if( hist->num_dimensions == 2 )
      check_axis( hist->y );
    
    // The number of bins of an axis is at most 2^31, so this can not overflow
    const uint64_t num_x_cells = static_cast<uint64_t>( hist->x.num_bins ) + 2;
    const uint64_t num_y_cells = (hist->num_dimensions == 2) ? (static_cast<uint64_t>( hist->y.num_bins ) + 2) : uint64_t(1);
    const uint64_t num_cells = num_x_cells * num_y_cells;
    if( num_cells > ns_max_num_cells )
      throw runtime_error( "has too many bins (the limit is " + std::to_string(ns_max_num_cells) + ")" );
    if( num_cells != hist->contents.size() )
      throw runtime_error( "has " + std::to_string(hist->contents.size()) + " bin contents for "
                           + std::to_string(num_cells) + " bins" );
    
    if( hist->sum_weights_squared.size() != hist->contents.size() )
      hist->sum_weights_squared = SpecUtils::RootHistograms::NumberArray();
    
    return hist;
  }//shared_ptr<Histogram> read_histogram(...)
  
  
  string number_to_text( const double value )
  {
    char buffer[64];
    snprintf( buffer, sizeof(buffer), "%.9g", value );
    return buffer;
  }
  
  
  /** Reads one of the small objects with a number or some text; `name` should be the name the object was saved with.
   
   The layouts of the TParameter and TVectorT classes are from knowledge of ROOT, and have not yet been checked with a file, so we
   check that we end up at the end of the object.
   */
  SpecUtils::RootHistograms::Metadata read_metadata( Reader &reader, const string &class_name, const string &name )
  {
    SpecUtils::RootHistograms::Metadata answer;
    answer.name = name;
    
    if( class_name == "TNamed" )
    {
      string object_name;
      read_tnamed( reader, object_name, answer.value );
      if( answer.name.empty() )
        answer.name = object_name;
      return answer;
    }//if( class_name == "TNamed" )
    
    const Layer layer = read_layer( reader );
    skip_tobject( reader );
    
    if( class_name == "TObjString" )
    {
      answer.value = clean_text( reader.read_string() );
      return answer;
    }//if( class_name == "TObjString" )
    
    if( !layer.has_end )
      throw runtime_error( "unexpected layout" );
    
    // The size of the number will tell us most of what we need to know about its type
    if( SpecUtils::starts_with( class_name, "TParameter<" ) )
    {
      const string object_name = clean_text( reader.read_string() );
      if( answer.name.empty() )
        answer.name = object_name;
      
      const size_t num_bytes = (layer.end > reader.pos()) ? (layer.end - reader.pos()) : size_t(0);
      const bool is_float = (SpecUtils::icontains( class_name, "double" ) || SpecUtils::icontains( class_name, "float" ));
      if( num_bytes == 8 )
      {
        if( is_float )
          answer.value = number_to_text( reader.read_double() );
        else
          answer.value = std::to_string( static_cast<long long>( reader.read_uint64() ) );
      }else if( num_bytes == 4 )
      {
        const uint32_t bits = reader.read_uint32();
        if( is_float )
        {
          float value;
          memcpy( &value, &bits, sizeof(value) );
          answer.value = number_to_text( value );
        }else
        {
          answer.value = std::to_string( static_cast<int32_t>(bits) );
        }
      }else if( num_bytes == 1 )
      {
        answer.value = reader.read_uint8() ? "true" : "false";
      }else
      {
        throw runtime_error( "unexpected layout" );
      }
      
      return answer;
    }//if( a TParameter )
    
    if( SpecUtils::starts_with( class_name, "TVectorT<" ) )
    {
      const int32_t num_values = reader.read_int32();
      reader.read_int32();  // Index of the first value
      if( num_values != 1 )
        return answer;      // We'll leave the text empty; not of use to us.
      
      reader.read_uint8();  // If the array is there
      const size_t num_bytes = (layer.end > reader.pos()) ? (layer.end - reader.pos()) : size_t(0);
      if( num_bytes == 8 )
      {
        answer.value = number_to_text( reader.read_double() );
      }else if( num_bytes == 4 )
      {
        const uint32_t bits = reader.read_uint32();
        float value;
        memcpy( &value, &bits, sizeof(value) );
        answer.value = number_to_text( value );
      }else
      {
        throw runtime_error( "unexpected layout" );
      }
      
      return answer;
    }//if( a TVectorT )
    
    throw runtime_error( "unknown class" );
  }//Metadata read_metadata(...)
  
  
  /** When a class was already used in a list, only the position of its first use is given, instead of its name.
   
   The position is from the start of the header of the object, and points two bytes past the start of the tag.
   */
  string class_name_at( const ObjectContext &context, const uint32_t position )
  {
    if( position < (context.header_size + 2) )
      throw runtime_error( "invalid reference to a class" );
    
    Reader reader( *context.data, context.data->size() );
    reader.seek( position - context.header_size - 2 );
    if( reader.read_uint32() != ns_new_class_tag )
      throw runtime_error( "invalid reference to a class" );
    
    return reader.read_c_string();
  }//string class_name_at(...)
  
  
  void read_object( const ObjectContext &context, Reader &reader, const string &class_name, const string &directory,
                    const string &name, const int depth, SpecUtils::RootHistograms::ReadObjects &result );
  
  
  /** Reads the objects in a list; the position of `reader` is not changed. */
  void read_container( const ObjectContext &context, Reader reader, const string &class_name, const string &path,
                       const int depth, SpecUtils::RootHistograms::ReadObjects &result )
  {
    if( depth >= ns_max_list_depth )
      throw runtime_error( "has too many lists within lists" );
    
    const bool is_array = (class_name == "TObjArray");
    const Layer layer = read_layer( reader );
    if( layer.version < (is_array ? 3 : 4) )
      throw runtime_error( "was written by a version of ROOT that is too old" );
    
    skip_tobject( reader );
    reader.read_string();   // Name; is the same as the object was saved as, or empty
    const int32_t num_objects = reader.read_int32();
    if( is_array )
      reader.read_int32();  // Index of the first object
    if( num_objects < 0 )
      throw runtime_error( "has an invalid number of objects" );
    
    for( int32_t index = 0; index < num_objects; ++index )
    {
      const bool at_file_limit = (*context.num_list_objects_left == 0);
      if( at_file_limit || (static_cast<size_t>(index) >= ns_max_list_objects) )
      {
        add_problem( result.problems, "\"" + path + "\": only the first " + std::to_string(index) + " objects of this list were read"
                                      + (at_file_limit ? (", as the limit for all the lists of a file is "
                                                          + std::to_string(ns_max_total_list_objects)) : string()) );
        return;
      }
      
      const uint32_t first_word = reader.read_uint32();
      if( (first_word == ns_new_class_tag) || (first_word & ns_class_bit) )
        throw runtime_error( "has objects without a size" );
      
      if( first_word & ns_byte_count_bit )
      {
        const size_t object_size = static_cast<size_t>( first_word & ~ns_byte_count_bit );
        if( (object_size < 4) || (object_size > reader.remaining()) )
          throw runtime_error( "has an object with an invalid size" );
        const size_t object_end = reader.pos() + object_size;
        *context.num_list_objects_left -= 1;
        
        string object_class;
        try
        {
          const uint32_t tag = reader.read_uint32();
          if( tag == ns_new_class_tag )
            object_class = reader.read_c_string();
          else if( tag & ns_class_bit )
            object_class = class_name_at( context, (tag & ~ns_class_bit) );
          //else, is a reference to an object that was already read, so we have it already
          
          if( !object_class.empty() )
          {
            Reader object_reader( *context.data, object_end );
            object_reader.seek( reader.pos() );
            read_object( context, object_reader, object_class, path, "", depth + 1, result );
          }
        }catch( std::exception &e )
        {
          add_problem( result.problems, "\"" + path + "\": object " + std::to_string(index)
                                        + (object_class.empty() ? string() : (" (" + clean_text(object_class) + ")"))
                                        + " in this list " + e.what() );
        }//try / catch
        
        reader.seek( object_end );
      }//if( there is an object, and not just a reference to one, or nothing )
      
      if( !is_array )
      {
        // Each object of a TList is followed by text with how to draw it
        size_t option_length = reader.read_uint8();
        if( (option_length == 255) && (layer.version > 4) )
          option_length = reader.read_uint32();
        reader.skip( option_length );
      }//if( !is_array )
    }//for( int32_t index = 0; index < num_objects; ++index )
  }//void read_container(...)
  
  
  /** Reads an object, adding it to `result`.
   
   @param directory The directory (or list) the object is in.
   @param name The name the object was saved with; empty for objects in a list, for which the name is then the one it has itself.
   */
  void read_object( const ObjectContext &context, Reader &reader, const string &class_name, const string &directory,
                    const string &name, const int depth, SpecUtils::RootHistograms::ReadObjects &result )
  {
    using SpecUtils::RootHistograms::Metadata;
    using SpecUtils::RootHistograms::Histogram;
    using SpecUtils::RootHistograms::ObjectKind;
    
    switch( SpecUtils::RootHistograms::object_kind( class_name ) )
    {
      case ObjectKind::Histogram:
      {
        const shared_ptr<Histogram> hist = read_histogram( context, reader, class_name );
        hist->directory = directory;
        if( !name.empty() )
          hist->name = name;
        result.histograms.push_back( hist );
        break;
      }//case ObjectKind::Histogram:
      
      case ObjectKind::Container:
        read_container( context, reader, class_name, (name.empty() ? directory : join_path( directory, name )), depth, result );
        break;
      
      case ObjectKind::Metadata:
      {
        Metadata data = read_metadata( reader, class_name, name );
        data.directory = directory;
        if( !data.value.empty() )
          result.metadata.push_back( data );
        break;
      }//case ObjectKind::Metadata:
      
      case ObjectKind::Other:
        result.other_objects[clean_text(class_name)] += 1;
        break;
    }//switch( kind of object )
  }//void read_object(...)
}//namespace


namespace SpecUtils
{
namespace RootHistograms
{
const size_t sm_max_object_size = ns_max_object_size;
const size_t sm_max_num_cells = ns_max_num_cells;


NumberArray::NumberArray()
  : m_data(), m_offset( 0 ), m_size( 0 ), m_type( ValueType::Float64 )
{
}


NumberArray::NumberArray( const std::shared_ptr<const std::vector<unsigned char>> &data,
                          const size_t offset, const size_t num_values, const ValueType type )
  : m_data( data ), m_offset( offset ), m_size( num_values ), m_type( type )
{
  if( !m_data || (offset > m_data->size()) || (num_values > ((m_data->size() - offset) / value_size(type))) )
    throw runtime_error( "array is not within the data" );
}


size_t NumberArray::size() const
{
  return m_size;
}


bool NumberArray::empty() const
{
  return (m_size == 0);
}


double NumberArray::at( const size_t index ) const
{
  assert( index < m_size );
  if( index >= m_size )
    throw std::out_of_range( "NumberArray::at: invalid index" );
  
  const unsigned char * const d = m_data->data() + m_offset + index*value_size(m_type);
  
  switch( m_type )
  {
    case ValueType::Int8:
      return static_cast<signed char>( *d );
      
    case ValueType::Int16:
      return static_cast<int16_t>( static_cast<uint16_t>( (static_cast<unsigned>(d[0]) << 8) | d[1] ) );
      
    case ValueType::Int32:
      return static_cast<int32_t>( big_endian_32( d ) );
      
    case ValueType::Int64:
      return static_cast<double>( static_cast<int64_t>( big_endian_64( d ) ) );
      
    case ValueType::Float32:
    {
      static_assert( sizeof(float) == 4, "A float needs to be 4 bytes" );
      const uint32_t bits = big_endian_32( d );
      float value;
      memcpy( &value, &bits, sizeof(value) );
      return value;
    }
      
    case ValueType::Float64:
      return big_endian_double( d );
  }//switch( m_type )
  
  assert( 0 );
  return 0.0;
}//double NumberArray::at( const size_t index ) const


Axis::Axis()
  : num_bins( 0 ), lower( 0.0 ), upper( 0.0 ), edges(), title(), time_display( false ), time_format()
{
}


double Axis::edge( const size_t bin ) const
{
  assert( bin <= num_bins );
  
  if( bin < edges.size() )
    return edges[bin];
  
  if( bin >= num_bins )
    return upper;
  
  return lower + (upper - lower)*static_cast<double>(bin)/static_cast<double>(num_bins);
}//double Axis::edge( const size_t bin ) const


bool Axis::uniform() const
{
  return edges.empty();
}


Histogram::Histogram()
  : directory(), name(), title(), class_name(), cycle( 0 ), num_dimensions( 1 ), x(), y(), entries( 0.0 ),
    contents(), sum_weights_squared()
{
}


size_t Histogram::cell( const size_t x_bin, const size_t y_bin ) const
{
  assert( x_bin <= (x.num_bins + 1) );
  assert( (num_dimensions == 2) ? (y_bin <= (y.num_bins + 1)) : (y_bin == 0) );
  return x_bin + (x.num_bins + 2)*y_bin;
}


double Histogram::content( const size_t x_bin, const size_t y_bin ) const
{
  return contents.at( cell( x_bin, y_bin ) );
}


std::string Histogram::path() const
{
  return join_path( directory, name ) + ";" + std::to_string( cycle );
}


Key::Key()
  : directory(), name(), title(), class_name(), cycle( 0 ), data_offset( 0 ), data_size( 0 ), object_size( 0 ), header_size( 0 )
{
}


ObjectKind object_kind( const std::string &class_name )
{
  ValueType type = ValueType::Float64;
  if( (class_name.size() == 4) && ((class_name.compare( 0, 3, "TH1" ) == 0) || (class_name.compare( 0, 3, "TH2" ) == 0))
     && value_type_for_letter( class_name[3], type ) )
    return ObjectKind::Histogram;
  
  // A THashList is saved the same as a TList (from knowledge of ROOT; not checked with a file)
  if( (class_name == "TList") || (class_name == "THashList") || (class_name == "TObjArray") )
    return ObjectKind::Container;
  
  if( (class_name == "TNamed") || (class_name == "TObjString") || SpecUtils::starts_with( class_name, "TParameter<" )
     || (class_name == "TVectorT<double>") || (class_name == "TVectorT<float>") )
    return ObjectKind::Metadata;
  
  return ObjectKind::Other;
}//ObjectKind object_kind( const std::string &class_name )


bool is_root_file( const char * const data, const size_t data_size )
{
  if( !data || (data_size < 12) || (memcmp( data, "root", 4 ) != 0) )
    return false;
  
  // Text files can start with "root" as well, so we'll check that the version, and position of the first record make sense; the
  //  version is less than 16 million, so its first byte will always be zero.
  const unsigned char * const d = reinterpret_cast<const unsigned char *>( data );
  const uint32_t version = big_endian_32( d + 4 );
  const uint32_t first_record = big_endian_32( d + 8 );
  
  return (version >= 10000) && (version < 2000000) && (first_record >= 40) && (first_record <= 65536);
}//bool is_root_file( const char * const data, const size_t data_size )


bool is_root_file( std::istream &input )
{
  if( !input.good() )
    return false;
  
  char data[12] = { '\0' };
  const istream::pos_type orig_pos = input.tellg();
  input.read( data, sizeof(data) );
  const size_t num_read = static_cast<size_t>( input.gcount() );
  input.clear();
  input.seekg( orig_pos );
  
  return is_root_file( data, num_read );
}//bool is_root_file( std::istream &input )


bool decompress_lz4_block( const unsigned char * const input, const size_t input_size,
                           unsigned char * const output, const size_t output_size )
{
  // The data is a series of: a byte with two lengths, bytes to copy to the output, and then how far back in the output there is a
  //  run of bytes to repeat.  The last one ends after the bytes to copy.  If a length is 15, the bytes that follow are added to it,
  //  up to the first one that isnt 255.
  size_t in = 0, out = 0;
  
  // Limiting to a little more than can be valid, so adding to it cant overflow
  const auto read_length = [&in, input, input_size, output_size]( size_t &length ) -> bool {
    if( length != 15 )
      return true;
    
    while( (in < input_size) && (length <= output_size) )
    {
      const unsigned char value = input[in++];
      length += value;
      if( value != 255 )
        return true;
    }
    return false;
  };//read_length lambda
  
  while( in < input_size )
  {
    const unsigned token = input[in++];
    
    size_t num_literal = (token >> 4);
    if( !read_length( num_literal ) || (num_literal > (input_size - in)) || (num_literal > (output_size - out)) )
      return false;
    
    if( num_literal )
      memcpy( output + out, input + in, num_literal );
    in += num_literal;
    out += num_literal;
    
    if( in == input_size )
      return (out == output_size);
    
    if( (input_size - in) < 2 )
      return false;
    const size_t distance = static_cast<size_t>( input[in] ) | (static_cast<size_t>( input[in+1] ) << 8);
    in += 2;
    if( (distance == 0) || (distance > out) )
      return false;
    
    const size_t min_repeat = 4;
    size_t num_repeat = (token & 0x0F);
    if( !read_length( num_repeat ) )
      return false;
    num_repeat += min_repeat;
    if( num_repeat > (output_size - out) )
      return false;
    
    // The repeated run may overlap with what we are writing, so needs to be done a byte at a time
    for( size_t i = 0; i < num_repeat; ++i, ++out )
      output[out] = output[out - distance];
  }//while( in < input_size )
  
  return false;
}//bool decompress_lz4_block(...)


File::File( std::istream &input )
  : m_input( input ),
    m_start( 0 ),
    m_size( 0 ),
    m_version( 0 ),
    m_recovered( false ),
    m_object_bytes_left( ns_max_total_object_size ),
    m_list_bytes_left( ns_max_key_list_size ),
    m_num_entries( 0 ),
    m_num_list_objects_left( ns_max_total_list_objects ),
    m_creation_time(),
    m_keys(),
    m_problems(),
    m_lists_read()
{
  if( !input.good() )
    throw runtime_error( "Could not read from ROOT file" );
  
  m_start = static_cast<std::streamoff>( input.tellg() );
  input.seekg( 0, ios::end );
  const std::streamoff end_pos = static_cast<std::streamoff>( input.tellg() );
  if( !input.good() || (m_start < 0) || (end_pos < m_start) )
    throw runtime_error( "Could not determine the size of the ROOT file" );
  m_size = static_cast<uint64_t>( end_pos - m_start );
  
  const size_t num_header_bytes = 40;
  if( m_size < num_header_bytes )
    throw runtime_error( "File is too small to be a ROOT file" );
  
  const vector<unsigned char> header = read_bytes( 0, num_header_bytes );
  if( !is_root_file( reinterpret_cast<const char *>( header.data() ), header.size() ) )
    throw runtime_error( "Not a ROOT file" );
  
  Reader reader( header, header.size() );
  reader.skip( 4 );
  const int32_t version = reader.read_int32();
  m_version = version % 1000000;
  const bool big_file = (version > 1000000);
  const int32_t first_record = reader.read_int32();
  reader.skip( big_file ? 16 : 8 );  // Positions of the end of the file, and list of free space
  reader.skip( 8 );                  // Size and number of entries of list of free space
  const int32_t num_bytes_name = reader.read_int32();
  
  try
  {
    if( num_bytes_name < 0 )
      throw runtime_error( "invalid header" );
    
    const uint64_t directory_pos = static_cast<uint64_t>( first_record ) + static_cast<uint64_t>( num_bytes_name );
    if( directory_pos >= m_size )
      throw runtime_error( "invalid header" );
    
    const size_t record_size = static_cast<size_t>( std::min( uint64_t(ns_directory_record_size), m_size - directory_pos ) );
    const DirectoryRecord directory = read_directory_record( read_bytes( directory_pos, record_size ) );
    m_creation_time = date_time_to_string( directory.creation_time );
    
    if( (directory.num_bytes_keys <= 0) || !directory.keys_position )
      throw runtime_error( "file was not closed" );
    
    read_key_list( directory.keys_position, "", 0 );
  }catch( std::exception & )
  {
    m_recovered = true;
    m_keys.clear();
    m_problems.clear();
    m_lists_read.clear();
    m_num_entries = 0;
    scan_for_keys( static_cast<uint64_t>( first_record ) );
  }//try / catch
}//File::File( std::istream &input )


int File::version() const
{
  return m_version;
}


std::string File::version_string() const
{
  char buffer[64];
  snprintf( buffer, sizeof(buffer), "%d.%02d/%02d", (m_version / 10000), ((m_version / 100) % 100), (m_version % 100) );
  return buffer;
}


const std::string &File::creation_time() const
{
  return m_creation_time;
}


bool File::was_recovered() const
{
  return m_recovered;
}


const std::vector<Key> &File::keys() const
{
  return m_keys;
}


const std::vector<std::string> &File::problems() const
{
  return m_problems;
}


std::vector<unsigned char> File::read_bytes( const uint64_t offset, const size_t num_bytes )
{
  if( (offset > m_size) || (num_bytes > (m_size - offset)) )
    throw runtime_error( "is past the end of the file" );
  
  vector<unsigned char> answer( num_bytes );
  if( !num_bytes )
    return answer;
  
  m_input.clear();
  m_input.seekg( m_start + static_cast<std::streamoff>( offset ), ios::beg );
  m_input.read( reinterpret_cast<char *>( &(answer[0]) ), static_cast<std::streamsize>( num_bytes ) );
  if( static_cast<size_t>( m_input.gcount() ) != num_bytes )
    throw runtime_error( "could not be read from the file" );
  
  return answer;
}//vector<unsigned char> read_bytes( const uint64_t offset, const size_t num_bytes )


void File::read_key_list( const uint64_t offset, const std::string &directory, const int depth )
{
  if( depth > ns_max_directory_depth )
    throw runtime_error( "there are too many directories within directories" );
  
  if( !m_lists_read.insert( offset ).second )
    throw runtime_error( "the directory is within itself" );
  
  if( offset >= m_size )
    throw runtime_error( "the list of objects is past the end of the file" );
  
  const vector<unsigned char> header_data
                        = read_bytes( offset, static_cast<size_t>( std::min( uint64_t(ns_typical_key_size), m_size - offset ) ) );
  
  // We only need the sizes from the header, which are at the beginning, so it doesnt matter if the names dont fit in what we read
  Reader header_reader( header_data, header_data.size() );
  const int64_t num_bytes = header_reader.read_int32();
  header_reader.skip( 2 + 4 + 4 );
  const int64_t header_size = header_reader.read_int16();
  if( (header_size <= 0) || (num_bytes <= header_size) )
    throw runtime_error( "the list of objects is not valid" );
  
  const uint64_t list_size = static_cast<uint64_t>( num_bytes - header_size );
  if( list_size > m_list_bytes_left )
    throw runtime_error( "there are too many objects in the file" );
  m_list_bytes_left -= list_size;
  
  const vector<unsigned char> data = read_bytes( offset + static_cast<uint64_t>(header_size), static_cast<size_t>(list_size) );
  Reader reader( data, data.size() );
  const int32_t num_keys = reader.read_int32();
  if( num_keys < 0 )
    throw runtime_error( "the list of objects is not valid" );
  
  vector<RawKey> entries;
  map<string,size_t> index;
  string list_problem;
  try
  {
    for( int32_t i = 0; (i < num_keys) && (entries.size() <= ns_max_num_keys); ++i )
      add_highest_cycle( entries, index, "", read_raw_key( reader ) );
  }catch( std::exception &e )
  {
    // If this is the main list of the file, it is better to look through the file for everything there is.
    if( depth == 0 )
      throw;
    add_problem( m_problems, "Some of the objects in the directory \"" + directory + "\" were lost: " + e.what() );
  }//try / catch
  
  for( const RawKey &entry : entries )
  {
    if( m_num_entries >= ns_max_num_keys )
    {
      add_problem( m_problems, "There are too many objects in the file; only the first "
                               + std::to_string(ns_max_num_keys) + " are used." );
      return;
    }
    m_num_entries += 1;
    
    if( !is_directory_class( entry.class_name ) )
    {
      m_keys.push_back( to_key( entry, directory ) );
      continue;
    }
    
    const string path = join_path( directory, entry.name );
    try
    {
      if( path.size() > ns_max_path_size )
        throw runtime_error( "its name is too long" );
      
      const uint64_t record_pos = entry.position + entry.header_size;
      if( record_pos >= m_size )
        throw runtime_error( "it is past the end of the file" );
      
      const size_t record_size = static_cast<size_t>( std::min( uint64_t(ns_directory_record_size), m_size - record_pos ) );
      const DirectoryRecord record = read_directory_record( read_bytes( record_pos, record_size ) );
      
      // An empty directory may not have a list
      if( record.keys_position )
        read_key_list( record.keys_position, path, depth + 1 );
    }catch( std::exception &e )
    {
      add_problem( m_problems, "The directory \"" + path + "\" could not be read: " + e.what() );
    }//try / catch
  }//for( const RawKey &entry : entries )
}//void read_key_list(...)


void File::scan_for_keys( const uint64_t first_record )
{
  // The names of directories, by the position of their record, which is what the objects in them refer to
  map<uint64_t,string> directories;
  directories[first_record] = "";
  
  map<string,size_t> index;
  uint64_t pos = first_record;
  
  for( size_t num_records = 0; (num_records < ns_max_records_scanned) && (m_keys.size() < ns_max_num_keys); ++num_records )
  {
    if( (pos >= m_size) || ((m_size - pos) < 4) )
      break;
    
    RawKey key;
    try
    {
      const uint64_t num_available = m_size - pos;
      vector<unsigned char> data = read_bytes( pos, static_cast<size_t>( std::min( uint64_t(ns_typical_key_size), num_available ) ) );
      
      try
      {
        Reader reader( data, data.size() );
        key = read_raw_key( reader, true );
      }catch( std::exception & )
      {
        // The name and title may be long; the size of the header is given by a 16 bit number.
        data = read_bytes( pos, static_cast<size_t>( std::min( uint64_t(32768), num_available ) ) );
        Reader reader( data, data.size() );
        key = read_raw_key( reader, true );
      }//try / catch
    }catch( std::exception & )
    {
      break;
    }//try / catch
    
    if( key.num_bytes == 0 )
      break;
    
    if( key.num_bytes < 0 )
    {
      pos += static_cast<uint64_t>( -key.num_bytes );
      continue;
    }
    
    if( static_cast<uint64_t>( key.num_bytes ) > (m_size - pos) )
      break; // The file ends within this record
    
    // The parts of trees, and records with information about the file itself, are not of interest
    const bool skip_record = ((key.class_name == "TBasket") || (key.class_name == "RBlob") || (key.class_name == "TFile")
                              || (key.name == "StreamerInfo") || (key.position != pos));
    if( !skip_record )
    {
      const map<uint64_t,string>::const_iterator parent = directories.find( key.directory_position );
      const string directory = (parent == end(directories)) ? string() : parent->second;
      
      if( is_directory_class( key.class_name ) )
      {
        // The list of what is in a directory also has the class name of a directory; but only the directory will have its own
        //  position in it.
        try
        {
          const uint64_t record_pos = pos + key.header_size;
          const size_t record_size = static_cast<size_t>( std::min( uint64_t(ns_directory_record_size), m_size - record_pos ) );
          const DirectoryRecord record = read_directory_record( read_bytes( record_pos, record_size ) );
          const string path = join_path( directory, key.name );
          if( (record.position == pos) && (path.size() <= ns_max_path_size) )
            directories[pos] = path;
        }catch( std::exception & )
        {
        }
      }else
      {
        add_highest_cycle( m_keys, index, directory, to_key( key, directory ) );
      }//if( a directory ) / else
    }//if( !skip_record )
    
    pos += static_cast<uint64_t>( key.num_bytes );
  }//for( loop over records )
}//void scan_for_keys( const uint64_t first_record )


std::shared_ptr<const std::vector<unsigned char>> File::object_data( const Key &key )
{
  if( key.object_size > ns_max_object_size )
    throw runtime_error( "is too large (" + std::to_string( key.object_size / (1024*1024) ) + " MB)" );
  
  if( !key.object_size || !key.data_size )
    throw runtime_error( "is empty" );
  
  if( key.object_size > m_object_bytes_left )
    throw runtime_error( "was not read, as there is too much data in the file" );
  m_object_bytes_left -= key.object_size;
  
  // As ROOT does, the data is only taken to be compressed if smaller
  if( key.data_size >= key.object_size )
    return make_shared<vector<unsigned char>>( read_bytes( key.data_offset, key.object_size ) );
  
  return decompress( read_bytes( key.data_offset, key.data_size ), key.object_size );
}//object_data( const Key &key )


ReadObjects File::read( const Key &key )
{
  ReadObjects result;
  
  try
  {
    ObjectContext context;
    context.data = object_data( key );
    context.header_size = key.header_size;
    context.cycle = key.cycle;
    context.num_list_objects_left = &m_num_list_objects_left;
    
    Reader reader( *context.data, context.data->size() );
    read_object( context, reader, key.class_name, key.directory, key.name, 0, result );
  }catch( std::exception &e )
  {
    // `std::bad_alloc` and `std::length_error` also end up here
    result.problems.push_back( "\"" + join_path( key.directory, key.name ) + ";" + std::to_string(key.cycle) + "\" ("
                               + clean_text(key.class_name) + ") " + e.what() );
  }//try / catch
  
  return result;
}//ReadObjects read( const Key &key )
}//namespace RootHistograms
}//namespace SpecUtils
