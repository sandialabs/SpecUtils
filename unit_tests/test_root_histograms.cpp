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
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <stdexcept>

#if( SpecUtils_ENABLE_URI_SPECTRA )
#include <zlib.h>
#endif

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "SpecUtils/DateTime.h"
#include "SpecUtils/SpecFile.h"
#include "SpecUtils/Filesystem.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/SpecFile_root.h"
#include "SpecUtils/RootHistograms.h"
#include "SpecUtils/EnergyCalibration.h"

using namespace std;

namespace RH = SpecUtils::RootHistograms;
namespace RS = SpecUtils::RootSpectra;

/* So we dont need to have binary files in the repository, the ROOT files used for the tests are written here, by a small writer that
 has the options needed to cover the different variants of the format.
 
 The layout this writes was checked against files written by ROOT, uproot, and Geant4.
 */
namespace
{
  /** Big-endian output. */
  struct Bytes
  {
    string data;
    
    void u8( const unsigned v ) { data += static_cast<char>( static_cast<unsigned char>( v & 0xFF ) ); }
    void u16( const unsigned v ) { u8( v >> 8 ); u8( v ); }
    void u32( const uint32_t v ) { u16( v >> 16 ); u16( v & 0xFFFF ); }
    void u64( const uint64_t v ) { u32( static_cast<uint32_t>( v >> 32 ) ); u32( static_cast<uint32_t>( v & 0xFFFFFFFFu ) ); }
    void f64( const double v ) { uint64_t b; memcpy( &b, &v, 8 ); u64( b ); }
    void f32( const float v ) { uint32_t b; memcpy( &b, &v, 4 ); u32( b ); }
    void raw( const string &s ) { data += s; }
    
    void str( const string &s )
    {
      if( s.size() < 255 )
      {
        u8( static_cast<unsigned>( s.size() ) );
      }else
      {
        u8( 255 );
        u32( static_cast<uint32_t>( s.size() ) );
      }
      data += s;
    }
    
    /** Starts a layer; returns what to pass to #end_layer. */
    size_t begin_layer( const int version, const bool byte_count = true )
    {
      const size_t pos = data.size();
      if( byte_count )
        u32( 0 );
      u16( static_cast<unsigned>( version ) );
      return pos;
    }
    
    void end_layer( const size_t pos, const bool byte_count = true )
    {
      if( byte_count )
        set_u32( pos, static_cast<uint32_t>( data.size() - pos - 4 ) | 0x40000000u );
    }
    
    void set_u32( const size_t pos, const uint32_t v )
    {
      Bytes b;
      b.u32( v );
      data.replace( pos, 4, b.data );
    }
    
    void set_u64( const size_t pos, const uint64_t v )
    {
      Bytes b;
      b.u64( v );
      data.replace( pos, 8, b.data );
    }
    
    void object() { u16( 1 ); u32( 0 ); u32( 0x03000000 ); }
    
    void named( const string &name, const string &title )
    {
      const size_t layer = begin_layer( 1 );
      object();
      str( name );
      str( title );
      end_layer( layer );
    }
    
    /** A layer that isnt used when reading. */
    void filler( const size_t num_bytes )
    {
      const size_t layer = begin_layer( 2 );
      data += string( num_bytes, '\x07' );
      end_layer( layer );
    }
  };//struct Bytes
  
  
  struct AxisSpec
  {
    size_t num_bins;
    double lower, upper;
    string title;
    vector<double> edges;
    bool time_display;
    string time_format;
    
    AxisSpec( const size_t n = 1, const double lo = 0.0, const double hi = 1.0, const string &t = "" )
      : num_bins( n ), lower( lo ), upper( hi ), title( t ), edges(), time_display( false ), time_format() {}
  };//struct AxisSpec
  
  
  struct HistSpec
  {
    string class_name, name, title;
    AxisSpec x, y;
    vector<double> contents; // Including under and overflow
    vector<double> sumw2;
    
    /** Contents of zero. */
    HistSpec( const string &cls, const string &nm, const string &t, const AxisSpec &x_axis, const AxisSpec &y_axis = AxisSpec() )
      : class_name( cls ), name( nm ), title( t ), x( x_axis ), y( y_axis )
    {
      contents.resize( (x.num_bins + 2) * ((class_name[2] == '2') ? (y.num_bins + 2) : 1), 0.0 );
    }
    
    double &cell( const size_t ix, const size_t iy = 0 ) { return contents[ix + (x.num_bins + 2)*iy]; }
  };//struct HistSpec
  
  
  /** A spectrum with an exponential continuum and a peak; whole numbers of counts. */
  double spectrum_counts( const size_t channel, const size_t num_channels )
  {
    const double x = static_cast<double>( channel ) / static_cast<double>( num_channels );
    return std::floor( 200.0*exp( -8.0*x ) + 100.0*exp( -0.5*pow( (x - 0.3)/0.01, 2.0 ) ) );
  }
  
  
  HistSpec make_1d( const string &cls, const string &name, const string &title, const AxisSpec &x, const string &y_title = "Counts" )
  {
    HistSpec h( cls, name, title, x, AxisSpec( 1, 0.0, 1.0, y_title ) );
    for( size_t i = 0; i < x.num_bins; ++i )
      h.cell( i + 1 ) = spectrum_counts( i, x.num_bins );
    return h;
  }
  
  
  HistSpec make_2d( const string &cls, const string &name, const string &title, const AxisSpec &x, const AxisSpec &y, const bool energy_is_x )
  {
    HistSpec h( cls, name, title, x, y );
    for( size_t ix = 0; ix < x.num_bins; ++ix )
    {
      for( size_t iy = 0; iy < y.num_bins; ++iy )
      {
        const size_t channel = energy_is_x ? ix : iy, row = energy_is_x ? iy : ix;
        h.cell( ix + 1, iy + 1 ) = std::floor( spectrum_counts( channel, energy_is_x ? x.num_bins : y.num_bins )/10.0 )
                                   + ((channel == (row % 10)) ? 1.0 : 0.0); // So the rows are not all the same
      }
    }
    return h;
  }
  
  
  void write_axis( Bytes &b, const AxisSpec &axis, const string &name, const bool geant4 )
  {
    const size_t layer = b.begin_layer( geant4 ? 6 : 10 );
    b.named( name, axis.title );
    b.filler( 36 );
    b.u32( static_cast<uint32_t>( axis.num_bins ) );
    b.f64( axis.lower );
    b.f64( axis.upper );
    b.u32( static_cast<uint32_t>( axis.edges.size() ) );
    for( const double edge : axis.edges )
      b.f64( edge );
    b.u32( 0 );
    b.u32( 0 );
    if( !geant4 )
      b.u16( 0 );
    b.u8( axis.time_display ? 1 : 0 );
    b.str( axis.time_format );
    if( !geant4 )
    {
      b.u32( 0 ); // labels
      b.u32( 0 ); // modified labels
    }
    b.end_layer( layer );
  }//void write_axis(...)
  
  
  string histogram_object( const HistSpec &h, const bool geant4 )
  {
    const bool counts = !geant4;
    const bool is_2d = (h.class_name[2] == '2');
    
    Bytes b;
    const size_t outer = b.begin_layer( 3, counts );
    const size_t th2 = is_2d ? b.begin_layer( geant4 ? 3 : 5, counts ) : 0;
    const size_t th1 = b.begin_layer( geant4 ? 3 : 8, counts );
    b.named( h.name, h.title );
    b.filler( 6 );
    b.filler( 4 );
    b.filler( 8 );
    b.u32( static_cast<uint32_t>( h.contents.size() ) );
    write_axis( b, h.x, "xaxis", geant4 );
    write_axis( b, h.y, "yaxis", geant4 );
    write_axis( b, AxisSpec(), "zaxis", geant4 );
    b.u16( 250 );
    b.u16( 500 );
    b.f64( 12345.0 ); // entries
    for( size_t i = 0; i < 7; ++i )
      b.f64( -1111.0 );
    b.u32( 0 ); // contours
    b.u32( static_cast<uint32_t>( h.sumw2.size() ) );
    for( const double v : h.sumw2 )
      b.f64( v );
    b.str( "" ); // option
    {
      const size_t list = b.begin_layer( 5 );
      b.object();
      b.str( "" );
      b.u32( 0 );
      b.end_layer( list );
    }
    if( !geant4 )
    {
      b.u32( 0 );  // buffer size
      b.u8( 0 );
      b.u32( 0 );
      b.u32( 2 );
    }
    b.end_layer( th1, counts );
    if( is_2d )
    {
      for( size_t i = 0; i < 4; ++i )
        b.f64( 1.0 );
      b.end_layer( th2, counts );
    }
    
    b.u32( static_cast<uint32_t>( h.contents.size() ) );
    for( const double v : h.contents )
    {
      switch( h.class_name[3] )
      {
        case 'C': b.u8( static_cast<unsigned>( static_cast<int>( v ) ) ); break;
        case 'S': b.u16( static_cast<unsigned>( static_cast<int>( v ) ) ); break;
        case 'I': b.u32( static_cast<uint32_t>( static_cast<int32_t>( v ) ) ); break;
        case 'L': b.u64( static_cast<uint64_t>( static_cast<int64_t>( v ) ) ); break;
        case 'F': b.f32( static_cast<float>( v ) ); break;
        case 'D': b.f64( v ); break;
        default: throw runtime_error( "unknown class" );
      }//switch( h.class_name[3] )
    }//for( const double v : h.contents )
    b.end_layer( outer, counts );
    
    return b.data;
  }//string histogram_object( const HistSpec &h, const bool geant4 )
  
  
  string named_object( const string &name, const string &title )
  {
    Bytes b;
    b.named( name, title );
    return b.data;
  }
  
  
  string parameter_object( const string &name, const double value )
  {
    Bytes b;
    const size_t layer = b.begin_layer( 2 );
    b.object();
    b.str( name );
    b.f64( value );
    b.end_layer( layer );
    return b.data;
  }
  
  
  /** An object in a list; its class is given by name for the first of each class, and then by the position of that. */
  struct ListItem
  {
    string class_name;
    string object;
  };
  
  string list_object( const vector<ListItem> &items, const size_t header_size, const bool is_array )
  {
    Bytes b;
    map<string,uint32_t> tags;
    const size_t layer = b.begin_layer( is_array ? 3 : 5 );
    b.object();
    b.str( "" );
    b.u32( static_cast<uint32_t>( items.size() ) + 1 );
    if( is_array )
      b.u32( 0 );
    for( const ListItem &item : items )
    {
      const size_t count_pos = b.data.size();
      b.u32( 0 );
      if( tags.count( item.class_name ) )
      {
        b.u32( tags[item.class_name] | 0x80000000u );
      }else
      {
        tags[item.class_name] = static_cast<uint32_t>( b.data.size() + header_size + 2 );
        b.u32( 0xFFFFFFFFu );
        b.raw( item.class_name );
        b.u8( 0 );
      }
      b.raw( item.object );
      b.set_u32( count_pos, static_cast<uint32_t>( b.data.size() - count_pos - 4 ) | 0x40000000u );
      if( !is_array )
        b.str( "HIST" );
    }//for( const ListItem &item : items )
    
    // And a null pointer
    b.u32( 0 );
    if( !is_array )
      b.str( "" );
    
    b.end_layer( layer );
    return b.data;
  }//string list_object(...)
  
  
  /** A simple LZ4 compressor, that only uses repeats of a single byte; enough to test the parts of the format. */
  string compress_lz4( const string &input )
  {
    string answer;
    const auto add_length = [&answer]( size_t length ){
      for( ; length >= 255; length -= 255 )
        answer += '\xFF';
      answer += static_cast<char>( static_cast<unsigned char>( length ) );
    };
    
    size_t literal_start = 0, pos = 0;
    while( pos < input.size() )
    {
      size_t run_end = pos + 1;
      while( (run_end < input.size()) && (input[run_end] == input[pos]) )
        ++run_end;
      
      // One byte to be repeated, at least four repeats, and at least five literals at the end
      if( ((run_end - pos) < 8) || ((run_end + 8) > input.size()) )
      {
        pos = run_end;
        continue;
      }
      
      const size_t num_literal = pos + 1 - literal_start;
      const size_t num_repeat = run_end - pos - 1 - 4;
      answer += static_cast<char>( static_cast<unsigned char>( (std::min( num_literal, size_t(15) ) << 4) | std::min( num_repeat, size_t(15) ) ) );
      if( num_literal >= 15 )
        add_length( num_literal - 15 );
      answer += input.substr( literal_start, num_literal );
      answer += '\x01';
      answer += '\0';
      if( num_repeat >= 15 )
        add_length( num_repeat - 15 );
      
      literal_start = pos = run_end;
    }//while( pos < input.size() )
    
    const size_t num_literal = input.size() - literal_start;
    answer += static_cast<char>( static_cast<unsigned char>( std::min( num_literal, size_t(15) ) << 4 ) );
    if( num_literal >= 15 )
      add_length( num_literal - 15 );
    answer += input.substr( literal_start );
    
    return answer;
  }//string compress_lz4( const string &input )
  
  
  enum class Compression{ None, Zlib, Lz4, Zstd };
  
  string compress_object( const string &object, const Compression compression )
  {
    if( compression == Compression::None )
      return object;
    
    // ROOT uses blocks of 16 MB, but smaller ones are just as valid
    const size_t block_size = 100000;
    string answer;
    for( size_t pos = 0; pos < object.size(); pos += block_size )
    {
      const string block = object.substr( pos, block_size );
      string compressed, tag;
      switch( compression )
      {
        case Compression::None:
          break;
        
        case Compression::Zlib:
        {
#if( SpecUtils_ENABLE_URI_SPECTRA )
          uLongf size = compressBound( static_cast<uLong>( block.size() ) );
          vector<Bytef> buffer( size );
          if( compress( buffer.data(), &size, reinterpret_cast<const Bytef *>( block.data() ), static_cast<uLong>( block.size() ) ) != Z_OK )
            throw runtime_error( "failed to compress" );
          compressed.assign( reinterpret_cast<const char *>( buffer.data() ), size );
#endif
          tag = "ZL\x08";
          break;
        }
        
        case Compression::Lz4:
          compressed = string( 8, 'c' ) + compress_lz4( block ); // The checksum isnt checked
          tag = "L4\x01";
          break;
        
        case Compression::Zstd:
          compressed = "not really";
          tag = "ZS\x01";
          break;
      }//switch( compression )
      
      answer += tag;
      for( const size_t size : { compressed.size(), block.size() } )
      {
        for( size_t i = 0; i < 3; ++i )
          answer += static_cast<char>( static_cast<unsigned char>( (size >> (8*i)) & 0xFF ) );
      }
      answer += compressed;
    }//for( loop over blocks )
    
    return answer;
  }//string compress_object(...)
  
  
  class RootWriter
  {
  public:
    explicit RootWriter( const bool geant4 = false, const bool big_file = false )
      : m_geant4( geant4 ), m_big_file( big_file ), m_compression( Compression::None )
    {
      m_directories.push_back( Directory() );
    }
    
    void set_compression( const Compression compression ) { m_compression = compression; }
    
    /** Returns the index of the directory; the main directory is index zero. */
    size_t add_directory( const size_t parent, const string &name )
    {
      Directory dir;
      dir.parent = parent;
      dir.name = name;
      m_directories.push_back( dir );
      Object object;
      object.directory = parent;
      object.class_name = m_geant4 ? "TDirectory" : "TDirectoryFile";
      object.name = name;
      object.cycle = 1;
      object.is_directory = m_directories.size() - 1;
      m_objects.push_back( object );
      return m_directories.size() - 1;
    }
    
    void add_object( const size_t directory, const string &class_name, const string &name, const string &title, const string &data,
                     const int cycle = 1 )
    {
      Object object;
      object.directory = directory;
      object.class_name = class_name;
      object.name = name;
      object.title = title;
      object.data = data;
      object.cycle = cycle;
      object.is_directory = 0;
      m_objects.push_back( object );
    }
    
    void add_histogram( const HistSpec &hist, const size_t directory = 0, const int cycle = 1 )
    {
      add_object( directory, hist.class_name, hist.name, hist.title, histogram_object( hist, m_geant4 ), cycle );
    }
    
    size_t header_size( const string &class_name, const string &name, const string &title ) const
    {
      Bytes b;
      b.str( class_name );
      b.str( name );
      b.str( title );
      return b.data.size() + 18 + (m_big_file ? 16 : 8);
    }
    
    /** Writes the file.
     
     @param closed If false, there wont be the lists of what is in each directory, like when the program writing the file crashed.
     */
    string write( const bool closed = true )
    {
      const size_t first_record = m_geant4 ? 64 : 100;
      const string file_name = "test.root";
      
      m_out = Bytes();
      m_out.raw( string( first_record, '\0' ) );
      
      // The main directory; its record has the name again before the directory information
      Bytes names;
      names.str( file_name );
      names.str( "" );
      const size_t dir_size = 18 + (m_big_file ? 24 : 12);
      const size_t main_header_size = header_size( "TFile", file_name, "" );
      m_directories[0].position = first_record;
      write_key( m_out, main_header_size + names.data.size() + dir_size, names.data.size() + dir_size, 1, first_record, 0, "TFile", file_name, "" );
      m_out.raw( names.data );
      write_directory( 0, 0 );
      
      for( Object &object : m_objects )
      {
        object.position = m_out.data.size();
        const uint64_t dir_position = m_directories[object.directory].position;
        const size_t head_size = header_size( object.class_name, object.name, object.title );
        if( object.is_directory )
        {
          object.object_size = object.data_size = dir_size;
          write_key( m_out, head_size + dir_size, dir_size, 1, object.position, dir_position, object.class_name, object.name, object.title );
          m_directories[object.is_directory].position = object.position;
          write_directory( object.is_directory, dir_position );
        }else
        {
          string data = compress_object( object.data, m_compression );
          if( (m_compression != Compression::Zstd) && (data.size() >= object.data.size()) )
            data = object.data;
          object.object_size = object.data.size();
          object.data_size = data.size();
          write_key( m_out, head_size + data.size(), object.object_size, object.cycle, object.position, dir_position,
                     object.class_name, object.name, object.title );
          m_out.raw( data );
        }
      }//for( Object &object : m_objects )
      
      for( size_t i = 0; closed && (i < m_directories.size()); ++i )
      {
        Bytes list;
        uint32_t num_keys = 0;
        for( const Object &object : m_objects )
          num_keys += (object.directory == i);
        list.u32( num_keys );
        for( const Object &object : m_objects )
        {
          if( object.directory == i )
            write_key( list, header_size( object.class_name, object.name, object.title ) + object.data_size, object.object_size,
                       object.cycle, object.position, m_directories[i].position, object.class_name, object.name, object.title );
        }
        
        const string class_name = i ? "TDirectoryFile" : "TFile";
        const size_t position = m_out.data.size();
        const size_t num_bytes = header_size( class_name, m_directories[i].name, "" ) + list.data.size();
        write_key( m_out, num_bytes, list.data.size(), 1, position, m_directories[i].position, class_name, m_directories[i].name, "" );
        m_out.raw( list.data );
        
        const size_t record = m_directories[i].record_position;
        m_out.set_u32( record + 10, static_cast<uint32_t>( num_bytes ) );
        if( m_big_file )
          m_out.set_u64( record + 18 + 16, position );
        else
          m_out.set_u32( record + 18 + 8, static_cast<uint32_t>( position ) );
        m_directories[i].list_position = position;
      }//for( loop over directories )
      
      Bytes header;
      header.raw( "root" );
      header.u32( (m_geant4 ? 40000 : 62804) + (m_big_file ? 1000000 : 0) );
      header.u32( static_cast<uint32_t>( first_record ) );
      if( m_big_file )
      {
        header.u64( m_out.data.size() );
        header.u64( 0 );
      }else
      {
        header.u32( static_cast<uint32_t>( m_out.data.size() ) );
        header.u32( 0 );
      }
      header.u32( 0 );
      header.u32( 0 );
      header.u32( static_cast<uint32_t>( main_header_size + names.data.size() ) );
      m_out.data.replace( 0, header.data.size(), header.data );
      
      return m_out.data;
    }//string write( const bool closed )
    
    /** Where in the file the position of the list of a directory is; valid after calling #write */
    size_t list_pointer_position( const size_t directory ) const
    {
      return m_directories[directory].record_position + 18 + (m_big_file ? 16 : 8);
    }
    
    uint64_t list_position( const size_t directory ) const { return m_directories[directory].list_position; }
    
  private:
    struct Directory
    {
      size_t parent;
      string name;
      uint64_t position;
      size_t record_position;
      uint64_t list_position;
      Directory() : parent( 0 ), name( "test.root" ), position( 0 ), record_position( 0 ), list_position( 0 ) {}
    };//struct Directory
    
    struct Object
    {
      size_t directory;
      string class_name, name, title, data;
      int cycle;
      size_t is_directory; // Index of directory, or zero if something else
      uint64_t position;
      size_t object_size, data_size;
      Object() : directory( 0 ), cycle( 1 ), is_directory( 0 ), position( 0 ), object_size( 0 ), data_size( 0 ) {}
    };//struct Object
    
    void write_key( Bytes &b, const size_t num_bytes, const size_t object_size, const int cycle, const uint64_t position,
                    const uint64_t dir_position, const string &class_name, const string &name, const string &title ) const
    {
      b.u32( static_cast<uint32_t>( num_bytes ) );
      b.u16( m_big_file ? 1004 : 4 );
      b.u32( static_cast<uint32_t>( object_size ) );
      b.u32( 1302001921u );
      b.u16( static_cast<unsigned>( header_size( class_name, name, title ) ) );
      b.u16( static_cast<unsigned>( cycle ) );
      if( m_big_file )
      {
        b.u64( position );
        b.u64( dir_position );
      }else
      {
        b.u32( static_cast<uint32_t>( position ) );
        b.u32( static_cast<uint32_t>( dir_position ) );
      }
      b.str( class_name );
      b.str( name );
      b.str( title );
    }//void write_key(...)
    
    /** Without where its list is, as we dont know that yet. */
    void write_directory( const size_t index, const uint64_t parent_position )
    {
      m_directories[index].record_position = m_out.data.size();
      m_out.u16( m_big_file ? 1005 : 5 );
      m_out.u32( 1302001921u ); // 2014-06-13 15:36:01
      m_out.u32( 1302001921u );
      m_out.u32( 0 );
      m_out.u32( 0 );
      if( m_big_file )
      {
        m_out.u64( m_directories[index].position );
        m_out.u64( parent_position );
        m_out.u64( 0 );
      }else
      {
        m_out.u32( static_cast<uint32_t>( m_directories[index].position ) );
        m_out.u32( static_cast<uint32_t>( parent_position ) );
        m_out.u32( 0 );
      }
    }//void write_directory(...)
    
    bool m_geant4, m_big_file;
    Compression m_compression;
    vector<Directory> m_directories;
    vector<Object> m_objects;
    Bytes m_out;
  };//class RootWriter
  
  
  bool load( SpecUtils::SpecFile &spec, const string &data )
  {
    stringstream strm( data, ios::in | ios::binary );
    return spec.load_from_root( strm );
  }
  
  SpecUtils::RootFileSummary summarize( const string &data )
  {
    stringstream strm( data, ios::in | ios::binary );
    return SpecUtils::summarize_root_file( strm );
  }
  
  string join( const vector<string> &lines )
  {
    string answer;
    for( const string &line : lines )
      answer += line + "\n";
    return answer;
  }
  
  AxisSpec kev_axis( const size_t n = 1024 ) { return AxisSpec( n, 0.0, 3000.0, "Energy [keV]" ); }
  
  
  /** Checks the spectra are the rows (or columns) of the histogram. */
  void check_rows( const SpecUtils::SpecFile &spec, HistSpec hist, const bool energy_is_x, const size_t num_rows )
  {
    REQUIRE_EQ( spec.num_measurements(), num_rows );
    const size_t num_channels = energy_is_x ? hist.x.num_bins : hist.y.num_bins;
    size_t num_wrong = 0;
    for( size_t row = 0; row < num_rows; ++row )
    {
      const shared_ptr<const SpecUtils::Measurement> meas = spec.measurement_at_index( row );
      REQUIRE( meas );
      REQUIRE( meas->gamma_counts() );
      REQUIRE_EQ( meas->gamma_counts()->size(), num_channels );
      CHECK_EQ( meas->sample_number(), static_cast<int>( row + 1 ) );
      
      double sum = 0.0;
      for( size_t i = 0; i < num_channels; ++i )
      {
        const double expected = energy_is_x ? hist.cell( i + 1, row + 1 ) : hist.cell( row + 1, i + 1 );
        num_wrong += ((*meas->gamma_counts())[i] != static_cast<float>( expected ));
        sum += expected;
      }
      CHECK_EQ( meas->gamma_count_sum(), doctest::Approx( sum ) );
    }//for( size_t row = 0; row < num_rows; ++row )
    CHECK_EQ( num_wrong, 0 );
  }//void check_rows(...)
}//namespace


TEST_CASE( "Decode all types and layouts" )
{
  for( const bool geant4 : { false, true } )
  {
    for( const bool big_file : { false, true } )
    {
      for( const string type : { "C", "S", "I", "L", "F", "D" } )
      {
        for( const string dimension : { "TH1", "TH2" } )
        {
          CAPTURE( geant4 );
          CAPTURE( big_file );
          CAPTURE( dimension + type );
          
          const AxisSpec x( 5, -1.5, 3.5, "x title" ), y( 3, 10.0, 16.0, "y title" );
          HistSpec hist( dimension + type, "hist", "The title", x, y );
          for( size_t i = 0; i < hist.contents.size(); ++i )
            hist.contents[i] = 100.0 - 7.0*static_cast<double>( i ); // Includes negative numbers
          hist.sumw2 = hist.contents;
          
          RootWriter writer( geant4, big_file );
          writer.add_histogram( hist );
          
          stringstream strm( writer.write(), ios::in | ios::binary );
          RH::File file( strm );
          CHECK_FALSE( file.was_recovered() );
          CHECK_EQ( file.version_string(), (geant4 ? "4.00/00" : "6.28/04") );
          CHECK_EQ( file.creation_time(), "2014-06-13 15:36:01" );
          CHECK_EQ( join( file.problems() ), "" );
          REQUIRE_EQ( file.keys().size(), 1 );
          
          const RH::ReadObjects objects = file.read( file.keys()[0] );
          CHECK_EQ( join( objects.problems ), "" );
          REQUIRE_EQ( objects.histograms.size(), 1 );
          const RH::Histogram &h = *objects.histograms[0];
          CHECK_EQ( h.class_name, dimension + type );
          CHECK_EQ( h.path(), "hist;1" );
          CHECK_EQ( h.title, "The title" );
          CHECK_EQ( h.entries, 12345.0 );
          CHECK_EQ( h.num_dimensions, ((dimension == "TH2") ? 2 : 1) );
          CHECK_EQ( h.x.title, "x title" );
          CHECK_EQ( h.y.title, "y title" );
          CHECK_EQ( h.x.num_bins, 5 );
          CHECK_EQ( h.x.edge( 0 ), -1.5 );
          CHECK_EQ( h.x.edge( 1 ), doctest::Approx( -0.5 ) );
          CHECK_EQ( h.x.edge( 5 ), 3.5 );
          REQUIRE_EQ( h.contents.size(), hist.contents.size() );
          REQUIRE_EQ( h.sum_weights_squared.size(), hist.contents.size() );
          for( size_t i = 0; i < hist.contents.size(); ++i )
          {
            // C is only one byte
            const double expected = (type == "C") ? static_cast<double>( static_cast<signed char>( static_cast<int>( hist.contents[i] ) ) )
                                                  : hist.contents[i];
            CHECK_EQ( h.contents.at( i ), expected );
            CHECK_EQ( h.sum_weights_squared.at( i ), hist.contents[i] );
          }
          if( dimension == "TH2" )
            CHECK_EQ( h.content( 2, 3 ), h.contents.at( 2 + 7*3 ) );
        }//for( loop over dimensions )
      }//for( loop over types )
    }//for( const bool big_file : { false, true } )
  }//for( const bool geant4 : { false, true } )
}//TEST_CASE( "Decode all types and layouts" )


TEST_CASE( "LZ4 decompression" )
{
  mt19937 gen( 1234 );
  for( const size_t size : { size_t(1), size_t(14), size_t(15), size_t(16), size_t(300), size_t(5000), size_t(70000) } )
  {
    // Runs of the same value, of various lengths
    string input;
    while( input.size() < size )
      input += string( 1 + (gen() % ((gen() % 4) ? 5 : 700)), static_cast<char>( gen() % 7 ) );
    input.resize( size );
    
    const string compressed = compress_lz4( input );
    vector<unsigned char> output( size );
    CHECK( RH::decompress_lz4_block( reinterpret_cast<const unsigned char *>( compressed.data() ), compressed.size(), output.data(), size ) );
    CHECK( (memcmp( output.data(), input.data(), size ) == 0) );
    
    // Truncated input, or a different expected size, must fail, and not go past the end of the output
    CHECK_FALSE( RH::decompress_lz4_block( reinterpret_cast<const unsigned char *>( compressed.data() ), compressed.size() - 1, output.data(), size ) );
    if( size > 1 )
      CHECK_FALSE( RH::decompress_lz4_block( reinterpret_cast<const unsigned char *>( compressed.data() ), compressed.size(), output.data(), size - 1 ) );
  }//for( loop over sizes )
  
  // Overlapping repeat of more than one byte: "abc" + 9 bytes from 3 back, then "xyzzy"
  const unsigned char overlap[] = { 0x35, 'a', 'b', 'c', 0x03, 0x00, 0x50, 'x', 'y', 'z', 'z', 'y' };
  unsigned char output[17];
  REQUIRE( RH::decompress_lz4_block( overlap, sizeof(overlap), output, sizeof(output) ) );
  CHECK_EQ( string( reinterpret_cast<const char *>( output ), sizeof(output) ), "abcabcabcabcxyzzy" );
  
  // Repeat from before the start
  const unsigned char bad[] = { 0x15, 'a', 0x02, 0x00, 0x50, 'x', 'y', 'z', 'z', 'y' };
  CHECK_FALSE( RH::decompress_lz4_block( bad, sizeof(bad), output, 15 ) );
}//TEST_CASE( "LZ4 decompression" )


TEST_CASE( "Compression" )
{
  const HistSpec hist = make_1d( "TH1D", "hEnergy", "A spectrum", kev_axis( 16384 ) );
  
  for( const Compression compression : { Compression::None, Compression::Zlib, Compression::Lz4, Compression::Zstd } )
  {
    CAPTURE( static_cast<int>( compression ) );
    
    RootWriter writer;
    writer.set_compression( compression );
    writer.add_histogram( hist );
    const string data = writer.write();
    
    bool supported = (compression != Compression::Zstd);
    string name = "ZSTD";
#if( !SpecUtils_ENABLE_URI_SPECTRA )
    if( compression == Compression::Zlib )
    {
      supported = false;
      name = "zlib";
    }
#endif
    
    SpecUtils::SpecFile spec;
    CHECK_EQ( load( spec, data ), supported );
    if( supported )
    {
      REQUIRE_EQ( spec.num_measurements(), 1 );
      const vector<float> &counts = *spec.measurement_at_index( 0 )->gamma_counts();
      REQUIRE_EQ( counts.size(), 16384 );
      size_t num_wrong = 0;
      for( size_t i = 0; i < counts.size(); ++i )
        num_wrong += (counts[i] != static_cast<float>( spectrum_counts( i, counts.size() ) ));
      CHECK_EQ( num_wrong, 0 );
    }else
    {
      // Tells the user why
      const SpecUtils::RootFileSummary summary = summarize( data );
      CHECK_EQ( summary.num_histograms, 1 );
      CHECK_EQ( summary.num_usable, 0 );
      CHECK( SpecUtils::contains( join( summary.problems ), name.c_str() ) );
    }//if( supported ) / else
  }//for( loop over compression types )
}//TEST_CASE( "Compression" )


TEST_CASE( "Directories, cycles, and lists" )
{
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1D", "h1", "First", kev_axis() ) );
  HistSpec old_cycle = make_1d( "TH1D", "h1", "Older", kev_axis() );
  writer.add_histogram( make_1d( "TH1D", "h1", "Newest", kev_axis() ), 0, 3 );
  writer.add_histogram( old_cycle, 0, 2 );
  const size_t dir = writer.add_directory( 0, "run12" );
  const size_t sub_dir = writer.add_directory( dir, "det 3" );
  writer.add_histogram( make_1d( "TH1F", "h2", "In sub directory", kev_axis( 2048 ) ), sub_dir );
  writer.add_histogram( make_1d( "TH1I", "h3", "In directory", kev_axis( 512 ) ), dir );
  
  const vector<ListItem> items = {
    ListItem{ "TH1D", histogram_object( make_1d( "TH1D", "inList1", "List 1", kev_axis() ), false ) },
    ListItem{ "TNamed", named_object( "operator", "Marie" ) },
    ListItem{ "TH1D", histogram_object( make_1d( "TH1D", "inList2", "List 2", kev_axis() ), false ) },
    ListItem{ "TSomething", named_object( "other", "" ) },
    ListItem{ "TNamed", named_object( "comment", "#gamma" ) }
  };
  writer.add_object( dir, "TList", "aList", "", list_object( items, writer.header_size( "TList", "aList", "" ), false ) );
  writer.add_object( 0, "TObjArray", "anArray", "", list_object( items, writer.header_size( "TObjArray", "anArray", "" ), true ) );
  writer.add_object( 0, "TTree", "events", "", "not read" );
  
  const string data = writer.write();
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, data ) );
  
  const vector<SpecUtils::RootHistogramSamples> hists = SpecUtils::root_histogram_samples( spec );
  vector<string> paths;
  for( const SpecUtils::RootHistogramSamples &hist : hists )
  {
    paths.push_back( hist.path );
    CHECK_FALSE( hist.two_dimensional );
    CHECK_EQ( hist.sample_numbers.size(), 1 );
  }
  
  const vector<string> expected = { "h1;3", "run12/det 3/h2;1", "run12/h3;1", "run12/aList/inList1;1", "run12/aList/inList2;1",
                                    "anArray/inList1;1", "anArray/inList2;1" };
  CHECK_EQ( join( paths ), join( expected ) );
  CHECK_EQ( spec.measurement_at_index( 0 )->title(), "Newest" );
  CHECK_EQ( spec.measurement_at_index( 1 )->num_gamma_channels(), 2048 );
  
  // The same title is used in both lists, so has where it is from added
  CHECK_EQ( spec.measurement_at_index( 3 )->title(), "List 1 (run12/aList/inList1;1)" );
  CHECK_EQ( spec.measurement_at_index( 2 )->title(), "In directory" );
  
  // Metadata
  CHECK( SpecUtils::contains( join( spec.remarks() ), "\"run12/aList/operator\": Marie" ) );
  CHECK( SpecUtils::contains( join( spec.remarks() ), "\xCE\xB3" ) );
  
  // A different spectrum each, so not a time series, even with more than 5 spectra of one second each
  CHECK_FALSE( spec.passthrough() );
  
  const SpecUtils::RootFileSummary summary = summarize( data );
  CHECK( summary.is_root_file );
  CHECK_EQ( summary.num_trees, 1 );
  CHECK_EQ( summary.num_histograms, 7 );
  CHECK_EQ( summary.num_usable, 7 );
  CHECK_EQ( summary.other_objects.at( "TSomething" ), 2 );
  
  // The same file, but as if the program writing it crashed; all cycles are still there, but only the last should be used.
  SpecUtils::SpecFile recovered;
  REQUIRE( load( recovered, writer.write( false ) ) );
  CHECK_EQ( recovered.num_measurements(), spec.num_measurements() );
  set<string> recovered_paths;
  for( const SpecUtils::RootHistogramSamples &hist : SpecUtils::root_histogram_samples( recovered ) )
    recovered_paths.insert( hist.path );
  CHECK( (recovered_paths == set<string>( begin(expected), end(expected) )) );
  CHECK( SpecUtils::contains( join( recovered.parse_warnings() ), "not closed" ) );
}//TEST_CASE( "Directories, cycles, and lists" )


TEST_CASE( "Damaged directories" )
{
  for( const bool big_file : { false, true } )
  {
    RootWriter writer( false, big_file );
    writer.add_histogram( make_1d( "TH1D", "h1", "First", kev_axis() ) );
    const size_t dir = writer.add_directory( 0, "a" );
    const size_t sub_dir = writer.add_directory( dir, "b" );
    writer.add_histogram( make_1d( "TH1D", "h2", "Second", kev_axis() ), sub_dir );
    const string good = writer.write();
    
    // Have the inner directory say its list is that of one it is within
    for( const size_t target : { size_t(0), dir } )
    {
      Bytes data;
      data.data = good;
      if( big_file )
        data.set_u64( writer.list_pointer_position( sub_dir ), writer.list_position( target ) );
      else
        data.set_u32( writer.list_pointer_position( sub_dir ), static_cast<uint32_t>( writer.list_position( target ) ) );
      
      SpecUtils::SpecFile spec;
      REQUIRE( load( spec, data.data ) );
      CHECK_EQ( spec.num_measurements(), 1 );
      CHECK( SpecUtils::contains( join( spec.parse_warnings() ), "a/b" ) );
    }//for( loop over directories )
  }//for( const bool big_file : { false, true } )
}//TEST_CASE( "Damaged directories" )


TEST_CASE( "One dimensional histograms" )
{
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1F", "hEnergy", "Cs137 live time: 300 s", kev_axis() ) );
  writer.add_histogram( make_1d( "TH1I", "hMeV", "LaBr3, live time 90 s, real time 100 s", AxisSpec( 1024, 0.0, 3.0, "E_{dep} (MeV)" ) ) );
  writer.add_histogram( make_1d( "TH1D", "noUnits", "^{60}Co", AxisSpec( 512, 0.0, 2.5, "Energy" ) ) );
  writer.add_histogram( make_1d( "TH1D", "channels", "Raw", AxisSpec( 4096, 0.0, 4096.0, "ADC" ) ) );
  writer.add_histogram( make_1d( "TH1D", "axesInTitle", "Main;E_{#gamma} [keV];Counts", AxisSpec( 256, 0.0, 2000.0 ), "" ) );
  
  HistSpec weighted = make_1d( "TH1D", "weighted", "Weighted", kev_axis() );
  weighted.sumw2 = weighted.contents;
  for( double &value : weighted.sumw2 )
    value *= 4.0;
  writer.add_histogram( weighted );
  
  HistSpec overflow = make_1d( "TH1D", "overflow", "Overflow", kev_axis() );
  double sum = 0.0;
  for( const double value : overflow.contents )
    sum += value;
  overflow.cell( 1025 ) = sum;
  writer.add_histogram( overflow );
  
  // Not spectra
  writer.add_histogram( make_1d( "TH1D", "hTime", "", AxisSpec( 100, 0.0, 200.0 ) ) );
  writer.add_histogram( make_1d( "TH1D", "eff", "", kev_axis(), "Efficiency" ) );
  writer.add_histogram( make_1d( "TH1D", "few", "", AxisSpec( 63, 0.0, 200.0, "Energy [keV]" ) ) );
  writer.add_histogram( HistSpec( "TH1D", "empty", "", kev_axis() ) );
  HistSpec not_a_number = make_1d( "TH1D", "nan", "", kev_axis() );
  not_a_number.cell( 5 ) = std::numeric_limits<double>::quiet_NaN();
  writer.add_histogram( not_a_number );
  
  const string data = writer.write();
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, data ) );
  REQUIRE_EQ( spec.num_measurements(), 7 );
  CHECK_FALSE( spec.passthrough() );
  
  const auto meas = [&spec]( const size_t index ) -> const SpecUtils::Measurement & { return *spec.measurement_at_index( index ); };
  
  CHECK_EQ( meas(0).title(), "Cs137 live time: 300 s" );
  CHECK_EQ( meas(0).live_time(), 300.0f );
  CHECK_EQ( meas(0).real_time(), 300.0f );
  CHECK_EQ( meas(0).gamma_energy_max(), doctest::Approx( 3000.0 ) );
  CHECK_EQ( meas(0).energy_calibration_model(), SpecUtils::EnergyCalType::Polynomial );
  CHECK( meas(0).parse_warnings().empty() );
  CHECK_EQ( SpecUtils::root_histogram_remark( meas(0) ), "ROOT histogram: TH1F \"hEnergy;1\"" );
  
  CHECK_EQ( meas(1).live_time(), 90.0f );
  CHECK_EQ( meas(1).real_time(), 100.0f );
  CHECK_EQ( meas(1).gamma_energy_max(), doctest::Approx( 3000.0 ) );
  CHECK( SpecUtils::contains( join( meas(1).remarks() ), "E_dep (MeV)" ) );
  
  CHECK_EQ( meas(2).title(), "60Co" );
  CHECK_EQ( meas(2).live_time(), 1.0f );
  CHECK_EQ( meas(2).gamma_energy_max(), doctest::Approx( 2500.0 ) );
  CHECK( SpecUtils::contains( join( meas(2).parse_warnings() ), "MeV" ) );
  
  CHECK_EQ( meas(3).gamma_energy_max(), doctest::Approx( 4096.0 ) );
  CHECK( SpecUtils::contains( join( meas(3).parse_warnings() ), "energy calibration" ) );
  
  CHECK_EQ( meas(4).title(), "Main" );
  CHECK_EQ( meas(4).gamma_energy_max(), doctest::Approx( 2000.0 ) );
  CHECK( meas(4).parse_warnings().empty() );
  
  CHECK( SpecUtils::contains( join( meas(5).parse_warnings() ), "weighted" ) );
  CHECK( SpecUtils::contains( join( meas(6).parse_warnings() ), "50% of the contents" ) );
  
  // The reasons for not using the others
  const string warnings = join( spec.parse_warnings() );
  for( const char * const name : { "\"hTime;1\"", "\"eff;1\"", "\"few;1\"", "\"empty;1\"", "\"nan;1\"" } )
  {
    CAPTURE( name );
    CHECK( SpecUtils::contains( warnings, name ) );
  }
  CHECK_FALSE( SpecUtils::contains( warnings, "\"weighted;1\"" ) );
}//TEST_CASE( "One dimensional histograms" )


TEST_CASE( "Live time from other objects" )
{
  RootWriter writer;
  const size_t run1 = writer.add_directory( 0, "run1" );
  const size_t run2 = writer.add_directory( 0, "run2" );
  const size_t run3 = writer.add_directory( 0, "run3" );
  writer.add_histogram( make_1d( "TH1D", "h", "Run 1", kev_axis() ), run1 );
  writer.add_histogram( make_1d( "TH1D", "h", "Run 2", kev_axis() ), run2 );
  writer.add_histogram( make_1d( "TH1D", "h", "Run 3", kev_axis() ), run3 );
  writer.add_object( run1, "TParameter<double>", "LiveTime", "", parameter_object( "LiveTime", 600.0 ) );
  writer.add_object( 0, "TNamed", "info", "", named_object( "info", "Live time: 2 h; real time: 2.5 h" ) );
  
  // Cant tell which one of these is the right one
  writer.add_object( run3, "TParameter<double>", "liveTime", "", parameter_object( "liveTime", 10.0 ) );
  writer.add_object( run3, "TParameter<double>", "LiveTime", "", parameter_object( "LiveTime", 20.0 ) );
  
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, writer.write() ) );
  REQUIRE_EQ( spec.num_measurements(), 3 );
  CHECK_EQ( spec.measurement_at_index( 0 )->live_time(), 600.0f );
  CHECK_EQ( spec.measurement_at_index( 0 )->real_time(), 600.0f );
  CHECK_EQ( spec.measurement_at_index( 1 )->live_time(), 7200.0f );
  CHECK_EQ( spec.measurement_at_index( 1 )->real_time(), 9000.0f );
  CHECK_EQ( spec.measurement_at_index( 2 )->live_time(), 1.0f );
  
  // The live time can not be longer than the real time, so we cant trust either
  RootWriter contradicting;
  contradicting.add_histogram( make_1d( "TH1D", "h", "", kev_axis() ) );
  contradicting.add_object( 0, "TParameter<double>", "live_time", "", parameter_object( "live_time", 300.0 ) );
  contradicting.add_object( 0, "TParameter<double>", "real_time", "", parameter_object( "real_time", 200.0 ) );
  REQUIRE( load( spec, contradicting.write() ) );
  CHECK_EQ( spec.measurement_at_index( 0 )->live_time(), 1.0f );
  CHECK_EQ( spec.measurement_at_index( 0 )->real_time(), 1.0f );
}//TEST_CASE( "Live time from other objects" )


TEST_CASE( "Two dimensional histograms" )
{
  for( const bool energy_is_x : { true, false } )
  {
    for( const bool geant4 : { true, false } )
    {
      CAPTURE( energy_is_x );
      CAPTURE( geant4 );
      
      // One minute bins, that wouldnt be recognized as a time series otherwise
      const AxisSpec energy = kev_axis( 512 ), time( 40, 0.0, 40.0, "Time [min]" );
      HistSpec hist = make_2d( "TH2D", "hist", "Energy and time", energy_is_x ? energy : time, energy_is_x ? time : energy, energy_is_x );
      
      RootWriter writer( geant4 );
      writer.add_histogram( hist );
      SpecUtils::SpecFile spec;
      REQUIRE( load( spec, writer.write() ) );
      check_rows( spec, hist, energy_is_x, 40 );
      CHECK( spec.passthrough() );
      CHECK_EQ( spec.gamma_real_time(), doctest::Approx( 2400.0 ) );
      CHECK_EQ( spec.measurement_at_index( 3 )->real_time(), 60.0f );
      CHECK_EQ( spec.measurement_at_index( 3 )->live_time(), 60.0f );
      CHECK_EQ( spec.measurement_at_index( 3 )->gamma_energy_max(), doctest::Approx( 3000.0 ) );
      CHECK_EQ( spec.measurement_at_index( 3 )->title(), "Energy and time" );
      CHECK( SpecUtils::is_special( spec.measurement_at_index( 3 )->start_time() ) );
      CHECK_EQ( join( spec.parse_warnings() ), "" );
      
      // All rows share the energy calibration
      CHECK_EQ( spec.measurement_at_index( 0 )->energy_calibration(), spec.measurement_at_index( 39 )->energy_calibration() );
    }//for( const bool geant4 : { true, false } )
  }//for( const bool energy_is_x : { true, false } )
  
  SUBCASE( "Time axis longer than the measurement" )
  {
    HistSpec hist = make_2d( "TH2F", "h", "", AxisSpec( 100, 0.0, 100.0, "Time [s]" ), kev_axis( 512 ), false );
    for( size_t row = 60; row < 100; ++row )
    {
      for( size_t i = 0; i < 512; ++i )
        hist.cell( row + 1, i + 1 ) = 0.0;
    }
    RootWriter writer;
    writer.add_histogram( hist );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    check_rows( spec, hist, false, 60 );
    CHECK( SpecUtils::contains( join( spec.remarks() ), "the last 40 of the 100 time bins are empty" ) );
  }
  
  SUBCASE( "Angle" )
  {
    const HistSpec hist = make_2d( "TH2F", "h", "", AxisSpec( 36, 0.0, 180.0, "#theta (deg)" ), kev_axis( 512 ), false );
    RootWriter writer;
    writer.add_histogram( hist );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    CHECK( spec.passthrough() );
    REQUIRE_EQ( spec.num_measurements(), 36 );
    CHECK_EQ( spec.measurement_at_index( 6 )->title(), "\xCE\xB8 (deg) = 30 to 35" );
    CHECK_EQ( spec.measurement_at_index( 6 )->real_time(), 1.0f );
  }
  
  SUBCASE( "Bins too short to be a dwell time" )
  {
    const HistSpec hist = make_2d( "TH2F", "h", "Die-away", AxisSpec( 50, 0.0, 1000.0, "Time [#mus]" ), kev_axis( 512 ), false );
    RootWriter writer;
    writer.add_histogram( hist );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    REQUIRE_EQ( spec.num_measurements(), 50 );
    CHECK_EQ( spec.measurement_at_index( 6 )->live_time(), 1.0f );
    CHECK( SpecUtils::contains( join( spec.parse_warnings() ), "too short" ) );
  }
  
  SUBCASE( "Dates" )
  {
    // 2020-01-01 00:00:00 is 1577836800
    AxisSpec time( 10, 1577836800.0, 1577836800.0 + 600.0 );
    RootWriter writer;
    writer.add_histogram( make_2d( "TH2F", "h", "", time, kev_axis( 512 ), false ) );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    REQUIRE_EQ( spec.num_measurements(), 10 );
    CHECK_EQ( spec.measurement_at_index( 1 )->real_time(), 60.0f );
    CHECK_EQ( SpecUtils::to_extended_iso_string( spec.measurement_at_index( 1 )->start_time() ).substr( 0, 19 ), "2020-01-01T00:01:00" );
    
    // The same, but relative to a date given in the format
    AxisSpec relative( 10, 0.0, 600.0 );
    relative.time_display = true;
    relative.time_format = "%H:%M%F2020-01-01 00:00:00";
    RootWriter relative_writer;
    relative_writer.add_histogram( make_2d( "TH2F", "h", "", relative, kev_axis( 512 ), false ) );
    SpecUtils::SpecFile relative_spec;
    REQUIRE( load( relative_spec, relative_writer.write() ) );
    REQUIRE_EQ( relative_spec.num_measurements(), 10 );
    CHECK_EQ( SpecUtils::to_extended_iso_string( relative_spec.measurement_at_index( 1 )->start_time() ).substr( 0, 19 ), "2020-01-01T00:01:00" );
  }
  
  SUBCASE( "Dates of time axes without an offset" )
  {
    // If the format doesnt have a date, ROOT takes the axis to be relative to the start of 1995; but it is also common for the values to
    //  be since 1970.  The test files say they were created 2014-06-13 15:36:01.
    const double start_1995 = 788918400.0, start_2014 = 1401580800.0; // 2014-06-01 00:00:00
    const auto first_start_time = [&]( const double lower, const bool expect_warning ) -> string {
      AxisSpec time( 10, lower, lower + 600.0 );
      time.time_display = true;
      time.time_format = "%H:%M";
      RootWriter writer;
      writer.add_histogram( make_2d( "TH2F", "h", "", time, kev_axis( 512 ), false ) );
      SpecUtils::SpecFile spec;
      REQUIRE( load( spec, writer.write() ) );
      REQUIRE_EQ( spec.num_measurements(), 10 );
      CHECK_EQ( spec.measurement_at_index( 0 )->real_time(), 60.0f );
      CHECK_EQ( SpecUtils::contains( join( spec.parse_warnings() ), "1995" ), expect_warning );
      const SpecUtils::time_point_t start = spec.measurement_at_index( 0 )->start_time();
      return SpecUtils::is_special( start ) ? string() : SpecUtils::to_extended_iso_string( start ).substr( 0, 19 );
    };//first_start_time lambda
    
    CHECK_EQ( first_start_time( start_2014 - start_1995, true ), "2014-06-01T00:00:00" );
    CHECK_EQ( first_start_time( start_2014, false ), "2014-06-01T00:00:00" );
    CHECK_EQ( first_start_time( 0.0, false ), "" ); // Just the time since the start of the measurement
  }
  
  SUBCASE( "Few rows" )
  {
    // For three rows it is more useful to step through them, and this may also be a file with a foreground, background, and secondary
    RootWriter writer;
    writer.add_histogram( make_2d( "TH2F", "h", "", AxisSpec( 3, 0.0, 3.0, "Detector" ), kev_axis( 512 ), false ) );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    CHECK_EQ( spec.num_measurements(), 3 );
    CHECK_FALSE( spec.passthrough() );
  }
}//TEST_CASE( "Two dimensional histograms" )


TEST_CASE( "Which axis is energy" )
{
  struct TestCase
  {
    const char *name, *title;
    AxisSpec x, y;
    bool energy_is_x, certain;
  };//struct TestCase
  
  const AxisSpec time_600( 600, 0.0, 600.0 );
  const vector<TestCase> cases = {
    TestCase{ "h", "", AxisSpec( 100, 0.0, 3000.0, "Energy (keV)" ), AxisSpec( 1024, 0.0, 1024.0, "Time [s]" ), true, true },
    TestCase{ "h", "Energy vs Time", AxisSpec( 1024, 0.0, 3000.0 ), AxisSpec( 1024, 0.0, 3000.0 ), false, true },
    TestCase{ "hEvsT", "", AxisSpec( 1000, 0.0, 1000.0 ), AxisSpec( 1000, 0.0, 3000.0 ), false, true },
    TestCase{ "hTvsE", "", AxisSpec( 1000, 0.0, 3000.0 ), AxisSpec( 1000, 0.0, 1000.0 ), true, true },
    TestCase{ "h", "Time [s] vs. Energy [MeV]", AxisSpec( 300, 0.0, 3.0 ), AxisSpec( 1024, 0.0, 1024.0 ), true, true },
    TestCase{ "h", "", AxisSpec( 1026, 0.0, 3000.0 ), time_600, true, true },
    TestCase{ "h", "", time_600, AxisSpec( 2048, 0.0, 3000.0 ), false, true },
    TestCase{ "h", "", AxisSpec( 60, 0.0, 600.0 ), AxisSpec( 400, 0.0, 3000.0 ), false, true },
    TestCase{ "h", "", AxisSpec( 100, -180.0, 180.0 ), AxisSpec( 300, 0.0, 3000.0 ), false, false },
    TestCase{ "h_E_t", "", AxisSpec( 500, 0.0, 700.0 ), AxisSpec( 500, 0.0, 700.0 ), false, true },  // The name and data agree
    TestCase{ "h", "", AxisSpec( 1024, 0.0, 3000.0, "E1 [keV]" ), AxisSpec( 1024, 0.0, 3000.0, "E2 [keV]" ), true, true },
    
    // "Energy vs Time", but with energy on the x-axis
    TestCase{ "h", "Energy vs Time", AxisSpec( 4096, 0.0, 3000.0 ), time_600, true, false },
    TestCase{ "hEvsT", "Ba133", AxisSpec( 4096, 0.0, 3.0 ), time_600, true, false },
    TestCase{ "h", "Time vs Energy", time_600, AxisSpec( 4096, 0.0, 3000.0 ), false, false },
    TestCase{ "h", "ADC vs time", AxisSpec( 4096, 0.0, 4096.0 ), time_600, true, false },
    TestCase{ "h", "E vs #theta", AxisSpec( 4096, 0.0, 3000.0 ), AxisSpec( 180, 0.0, 180.0 ), true, false },
    TestCase{ "h", "Energy vs Time", AxisSpec( 4096, 0.0, 3000.0 ), AxisSpec( 60, 0.0, 600.0 ), true, true },
    TestCase{ "h", "Energy vs Time", AxisSpec( 500, 0.0, 3000.0 ), AxisSpec( 500, 0.0, 600.0, "Time [s]" ), true, true },
    TestCase{ "h", "Energy vs Time", AxisSpec( 500, 0.0, 3000.0, "Energy [keV]" ), AxisSpec( 500, 0.0, 600.0 ), true, true },
    
    // Neither has a number of bins that is common for spectra, so it comes down to the title, and the data
    TestCase{ "h", "Energy [keV] vs Time [s]", AxisSpec( 1500, 0.0, 3000.0 ), AxisSpec( 3600, 0.0, 3600.0 ), true, false },
    TestCase{ "h", "Energy vs Time", AxisSpec( 300, 0.0, 3000.0 ), AxisSpec( 700, 0.0, 700.0 ), true, false },
    TestCase{ "h", "Energy vs Time", AxisSpec( 700, 0.0, 700.0 ), AxisSpec( 300, 0.0, 3000.0 ), false, true },
    
    // With the ROOT convention, and a number of time bins that is also common for spectra
    TestCase{ "h", "Energy vs Time", AxisSpec( 1000, 0.0, 1000.0 ), AxisSpec( 500, 0.0, 3000.0 ), false, false }
  };
  
  for( const TestCase &test : cases )
  {
    CAPTURE( test.name );
    CAPTURE( test.title );
    CAPTURE( test.x.title );
    CAPTURE( test.x.num_bins );
    CAPTURE( test.y.num_bins );
    
    RootWriter writer;
    writer.add_histogram( make_2d( "TH2F", test.name, test.title, test.x, test.y, test.energy_is_x ) );
    stringstream strm( writer.write(), ios::in | ios::binary );
    RH::File file( strm );
    REQUIRE_EQ( file.keys().size(), 1 );
    const RH::ReadObjects objects = file.read( file.keys()[0] );
    REQUIRE_EQ( objects.histograms.size(), 1 );
    const RS::AxisChoice choice = RS::choose_energy_axis( *objects.histograms[0] );
    CHECK_MESSAGE( choice.usable, choice.problem );
    CHECK_EQ( choice.energy_is_x, test.energy_is_x );
    CHECK_EQ( choice.certain, test.certain );
    CHECK_FALSE( choice.reason.empty() );
    
    // If the title says one axis is time, then the other one is
    if( SpecUtils::icontains( test.title, "time" ) )
      CHECK_EQ( choice.other_quantity, RS::Quantity::Time );
  }//for( const TestCase &test : cases )
  
  // Without any text, and the same binning, all there is to go on is the data
  for( const bool energy_is_x : { true, false } )
  {
    const AxisSpec axis( 500, 0.0, 700.0 );
    HistSpec hist = make_2d( "TH2F", "h", "", axis, axis, energy_is_x );
    RootWriter writer;
    writer.add_histogram( hist );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    check_rows( spec, hist, energy_is_x, 500 );
    CHECK( SpecUtils::contains( join( spec.parse_warnings() ), "which axis is energy" ) );
  }//for( const bool energy_is_x : { true, false } )
}//TEST_CASE( "Which axis is energy" )


TEST_CASE( "Names that could be something else" )
{
  // Returns if the histogram is used as a spectrum
  const auto is_used = []( const string &name, const string &title, const AxisSpec &axis ) -> bool {
    RootWriter writer;
    writer.add_histogram( make_1d( "TH1F", name, title, axis ) );
    SpecUtils::SpecFile spec;
    return load( spec, writer.write() );
  };
  
  struct NameTest
  {
    const char *name, *title;
    bool used;
  };//struct NameTest
  
  const vector<NameTest> tests{
    { "hPt", "Pt foil", true }, { "hPos", "Position A", true }, { "h_time_cut", "Time cut applied", true }, { "hCm", "Cm source", true },
    { "hist_row_A", "row A", true }, { "hHits", "Hits in HPGe", true }, { "h_current", "Beam current on", true },
    { "hWidth", "Ba133", true }, { "psd_cut", "PSD cut", true }, { "h_tof_gate", "TOF gate 20-30 ns", true },
    { "cosveto", "cos-veto on", true }, { "h1", "Angle 30 deg", true }, { "h1", "Background at large distance", true },
    { "hTime", "", false }, { "hTOF", "hTOF", false }, { "h1", "TOF spectrum", false }, { "h1", "Theta distribution", false },
    { "h1", "chi2", false }
  };
  for( const NameTest &test : tests )
  {
    CAPTURE( test.name );
    CAPTURE( test.title );
    CHECK_EQ( is_used( test.name, test.title, AxisSpec( 4096, 0.0, 3000.0 ) ), test.used );
  }
  
  // The name is used if the number of bins isnt like for a spectrum
  CHECK_FALSE( is_used( "hTheta", "Hit direction", AxisSpec( 180, 0.0, 180.0 ) ) );
  
  // Functions of energy
  for( const char * const title : { "log_{10}(E [keV])", "log10(E/keV)", "#sqrt{E [keV]}", "1/E [1/keV]", "dE/dx [MeV/cm]", "p [MeV/c]" } )
  {
    CAPTURE( title );
    CHECK_EQ( RS::quantity_from_axis_title( title ), RS::Quantity::Other );
    CHECK_FALSE( is_used( "h", "", AxisSpec( 200, 0.0, 20.0, title ) ) );
  }
  CHECK_EQ( RS::quantity_from_axis_title( "Energy [keV/bin]" ), RS::Quantity::Energy );
  
  // What is in a second set of brackets isnt the unit
  for( const char * const title : { "Energy [keV] (30 deg)", "Energy [keV] (10 cm)", "Energy [keV] (log scale)", "(30 deg) Energy [keV]" } )
  {
    CAPTURE( title );
    CHECK_EQ( RS::quantity_from_axis_title( title ), RS::Quantity::Energy );
    CHECK_EQ( RS::unit_from_axis_title( title ).scale, 1.0 );
  }
  CHECK_EQ( RS::unit_from_axis_title( "E [MeV] (d = 10 cm)" ).scale, 1000.0 );
  CHECK_EQ( RS::quantity_from_axis_title( "Time [s] (E > 100 keV)" ), RS::Quantity::Time );
  CHECK_EQ( RS::quantity_from_axis_title( "Time [10^{-2147483648} s]" ), RS::Quantity::Time );
  
  // Finding words must not need more stack for longer text
  const vector<string> expected_words{ "h", "E", "vs", "T", "MeV", "Cut" };
  CHECK( (RS::split_words( "hEvsTMeVCut" ) == expected_words) );
  string long_text;
  for( size_t i = 0; i < 80; ++i )
    long_text += "KeV";
  CHECK_EQ( RS::split_words( long_text ).size(), 80 );
  
  // "ev" is short for event here, and not electron volts
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1F", "h_ev_sum1", "", AxisSpec( 1000, 0.0, 12000.0 ) ) );
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, writer.write() ) );
  CHECK_EQ( spec.measurement_at_index( 0 )->gamma_energy_max(), doctest::Approx( 12000.0 ) );
}//TEST_CASE( "Names that could be something else" )


TEST_CASE( "Long names of directories" )
{
  // Each object has the path of its directory, so a small file could otherwise use up a lot of memory.
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1F", "h1", "", kev_axis() ) );
  size_t dir = 0;
  for( size_t i = 0; i < 20; ++i )
    dir = writer.add_directory( dir, string( 200, static_cast<char>('a' + i) ) );
  writer.add_histogram( make_1d( "TH1F", "h2", "", kev_axis() ), dir );
  
  for( const bool closed : { true, false } )
  {
    stringstream strm( writer.write( closed ), ios::in | ios::binary );
    RH::File file( strm );
    CHECK_EQ( file.was_recovered(), !closed );
    REQUIRE_GE( file.keys().size(), 1 );
    CHECK_EQ( file.keys()[0].name, "h1" );
    for( const RH::Key &key : file.keys() )
      CHECK_LE( key.directory.size(), 1024 );
    if( closed )
      CHECK( SpecUtils::contains( join( file.problems() ), "too long" ) );
  }//for( const bool closed : { true, false } )
}//TEST_CASE( "Long names of directories" )


TEST_CASE( "Long names of histograms" )
{
  // We dont keep all of very long names, but the histograms must still be different ones
  const string long_name( 600, 'h' );
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1F", long_name + "_1", "", kev_axis() ) );
  writer.add_histogram( make_1d( "TH1F", long_name + "_2", "", kev_axis() ) );
  for( const bool closed : { true, false } )
  {
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write( closed ) ) );
    CHECK_EQ( spec.num_measurements(), 2 );
    const vector<SpecUtils::RootHistogramSamples> hists = SpecUtils::root_histogram_samples( spec );
    REQUIRE_EQ( hists.size(), 2 );
    CHECK_LE( hists[0].path.size(), 520 );
  }//for( const bool closed : { true, false } )
}//TEST_CASE( "Long names of histograms" )


TEST_CASE( "Number of histograms" )
{
  const string object = histogram_object( make_1d( "TH1C", "h", "", kev_axis( 64 ) ), false );
  for( const size_t num_extra : { 0, 1 } )
  {
    const size_t limit = 10000;
    RootWriter writer;
    for( size_t i = 0; i < (limit + num_extra); ++i )
      writer.add_object( 0, "TH1C", "h" + to_string( i ), "", object );
    
    const SpecUtils::RootFileSummary summary = summarize( writer.write() );
    CHECK_EQ( summary.num_histograms, limit + num_extra );
    CHECK_EQ( summary.num_usable, limit );
    CHECK_EQ( SpecUtils::contains( join( summary.problems ), "only the first 10000" ), (num_extra != 0) );
  }//for( const size_t num_extra : { 0, 1 } )
}//TEST_CASE( "Number of histograms" )


TEST_CASE( "Small files with a lot in them" )
{
  // Very small files can decompress to something large, so there are limits on how much is kept, no matter what it is that is large.
  const size_t max_list_objects = 100000;
  
  Bytes text;
  const size_t text_layer = text.begin_layer( 1 );
  text.object();
  text.str( "x" );
  text.end_layer( text_layer );
  
  // Every object in the lists is valid in the first case, and in the second refers to a class that isnt there
  for( const bool valid : { true, false } )
  {
    CAPTURE( valid );
    RootWriter writer;
    writer.add_histogram( make_1d( "TH1F", "hE", "", kev_axis() ) );
    string list = list_object( vector<ListItem>( 19000, ListItem{ "TObjString", text.data } ),
                               writer.header_size( "TObjArray", "list0", "" ), true );
    if( !valid )
    {
      const size_t name_pos = list.find( "TObjString" );
      REQUIRE( name_pos != string::npos );
      list.replace( name_pos - 4, 4, string( 4, '\0' ) );
    }
    for( size_t i = 0; i < 9; ++i )
      writer.add_object( 0, "TObjArray", "list" + to_string( i ), "", list );
    const string data = writer.write();
    
    stringstream strm( data, ios::in | ios::binary );
    RH::File file( strm );
    size_t num_metadata = 0, num_problems = 0;
    bool has_limit_problem = false;
    for( const RH::Key &key : file.keys() )
    {
      const RH::ReadObjects objects = file.read( key );
      num_metadata += objects.metadata.size();
      num_problems += objects.problems.size();
      has_limit_problem = (has_limit_problem || SpecUtils::contains( join( objects.problems ), "100000" ));
    }
    CHECK( has_limit_problem );
    CHECK_LE( num_metadata, max_list_objects );
    CHECK_LE( num_problems, 9*1001 );
    if( valid )
      CHECK_GT( num_metadata, max_list_objects - 10 );
    else
      CHECK_GT( num_problems, 1000 );
    
    // What can be used still is, and the user isnt given thousands of messages
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, data ) );
    CHECK_EQ( spec.num_measurements(), 1 );
    CHECK_LE( spec.parse_warnings().size(), 10 );
    CHECK_LE( spec.remarks().size(), 60 );
  }//for( const bool valid : { true, false } )
  
  // Text in the file can be 100s of MB
  for( const string character : { "a", "\xB5", "\xCE\xB3" } )
  {
    string title = "Live time 300 s ";
    while( title.size() < 200001 )
      title += character;
    RootWriter writer;
    writer.add_object( 0, "TH1F", "h", "", histogram_object( make_1d( "TH1F", "h", title, kev_axis() ), false ) );
    stringstream strm( writer.write(), ios::in | ios::binary );
    RH::File file( strm );
    REQUIRE_EQ( file.keys().size(), 1 );
    const RH::ReadObjects objects = file.read( file.keys()[0] );
    REQUIRE_EQ( objects.histograms.size(), 1 );
    const string &result = objects.histograms[0]->title;
    CHECK( SpecUtils::valid_utf8( result.data(), result.size() ) );
    CHECK_LE( result.size(), 4096 );
    CHECK_GT( result.size(), 4000 );
    
    // Cutting text off must not change how its characters are interpreted
    const string expected = (character == "\xB5") ? "\xC2\xB5" : character;
    CHECK_EQ( result.substr( 16, 4*expected.size() ), expected + expected + expected + expected );
  }//for( loop over characters )
}//TEST_CASE( "Small files with a lot in them" )


TEST_CASE( "Not spectra" )
{
  // Titles, and ranges, of the histograms of some public files that dont have spectra; `uproot-from-geant4.root` and
  //  `uproot-hepdata-example.root` of https://github.com/scikit-hep/scikit-hep-testdata.
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1D", "phi_diff", "Difference in Phi (40 of 600 bins)", AxisSpec( 100, -1.0, 1.0, "#delta #phi [mrad]" ) ) );
  writer.add_histogram( make_1d( "TH1D", "cot_diff", "Difference in Cot (40 of 150 bins)", AxisSpec( 100, 0.0, 5.0, "#delta cot #theta" ) ) );
  writer.add_histogram( make_1d( "TH1D", "z_diff", "Difference in Z", AxisSpec( 100, 0.0, 5.0, "#delta z [cm]" ) ) );
  writer.add_histogram( make_1d( "TH1D", "orig_momentum", "Generated momentum", AxisSpec( 100, 0.0, 10.0, "p [GeV/c]" ) ) );
  writer.add_histogram( make_1d( "TH1D", "final_momentum", "Final momentum difference", AxisSpec( 100, 0.0, 300.0, "#Delta p [MeV/c]" ) ) );
  writer.add_histogram( make_2d( "TH2D", "recon_orig", "Original details", AxisSpec( 100, 0.0, 10.0, "p [GeV/c]" ),
                                 AxisSpec( 100, 0.0, 1.0, "$\\cos \\theta$" ), true ) );
  writer.add_histogram( make_1d( "TH1F", "hpx", "This is the px distribution", AxisSpec( 100, -4.0, 4.0 ) ) );
  writer.add_histogram( make_2d( "TH2F", "hpxpy", "py vs px", AxisSpec( 40, -4.0, 4.0 ), AxisSpec( 40, -4.0, 4.0 ), true ) );
  writer.add_histogram( make_1d( "TH1D", "8", "total time of life of decay chain", AxisSpec( 100, 0.0, 200.0, " [d]" ) ) );
  
  const string data = writer.write();
  SpecUtils::SpecFile spec;
  CHECK_FALSE( load( spec, data ) );
  CHECK_EQ( spec.num_measurements(), 0 );
  
  const SpecUtils::RootFileSummary summary = summarize( data );
  CHECK( summary.is_root_file );
  CHECK_EQ( summary.num_histograms, 9 );
  CHECK_EQ( summary.num_usable, 0 );
  CHECK_FALSE( summary.problems.empty() );
  
  // And these should be used
  for( const char * const title : { "Energy deposited [MeV]", " [MeV]" } )
  {
    RootWriter energy_writer( true );
    energy_writer.add_histogram( make_1d( "TH1D", "edep_inner", "Edep in inner layer", AxisSpec( 200, 0.0, 6.0, title ) ) );
    SpecUtils::SpecFile energy_spec;
    REQUIRE( load( energy_spec, energy_writer.write() ) );
    CHECK_EQ( energy_spec.measurement_at_index( 0 )->gamma_energy_max(), doctest::Approx( 6000.0 ) );
    CHECK( energy_spec.measurement_at_index( 0 )->parse_warnings().empty() );
  }
}//TEST_CASE( "Not spectra" )


TEST_CASE( "Rules for text" )
{
  struct TitleTest
  {
    const char *title;
    RS::Quantity quantity;
    RS::Quantity unit;
    double scale;
  };//struct TitleTest
  
  const RS::Quantity Unknown = RS::Quantity::Unknown, Energy = RS::Quantity::Energy, Channel = RS::Quantity::Channel,
                     Time = RS::Quantity::Time, Angle = RS::Quantity::Angle, Distance = RS::Quantity::Distance, Other = RS::Quantity::Other;
  
  const TitleTest title_tests[] = {
    { "Energy [keV]", Energy, Energy, 1.0 },
    { "E_{#gamma} [MeV]", Energy, Energy, 1000.0 },
    { "E_{dep} (MeVee)", Energy, Energy, 1000.0 },
    { " [keV]", Energy, Energy, 1.0 },
    { "E / MeV", Energy, Energy, 1000.0 },
    { "Energy, keV", Energy, Energy, 1.0 },
    { "Energy keV", Energy, Energy, 1.0 },
    { "Energy (0.5 keV/bin)", Energy, Energy, 1.0 },
    { "E [keV/channel]", Energy, Energy, 1.0 },
    { "E [10^{3} keV]", Energy, Energy, 1000.0 },
    { "E", Energy, Unknown, 1.0 },
    { "Energie", Energy, Unknown, 1.0 },
    { "Energy (ADC)", Channel, Channel, 1.0 },
    { "Energy (arb. units)", Channel, Channel, 1.0 },
    { "Pulse height [mV]", Channel, Channel, 1.0 },
    { "ADC_ch0", Channel, Unknown, 1.0 },
    { "Channel ID", Other, Unknown, 1.0 },
    { "Time [#mus]", Time, Time, 1.0E-6 },
    { "Time [\xC2\xB5s]", Time, Time, 1.0E-6 },
    { "Time (E > 100 keV)", Time, Unknown, 1.0 },
    { "T [s]", Time, Time, 1.0 },
    { "t", Time, Unknown, 1.0 },
    { "multiplicity_times", Time, Unknown, 1.0 },
    { "#theta (#circ)", Angle, Angle, 1.0 },
    { "Position [cm]", Distance, Distance, 1.0 },
    { "Position (y)", Distance, Time, 31557600.0 },
    { "p [GeV/c]", Other, Other, 1.0 },
    { "Multiplicity", Other, Unknown, 1.0 },
    { "mch", Unknown, Unknown, 1.0 },
    { "", Unknown, Unknown, 1.0 }
  };//title_tests
  
  for( const TitleTest &test : title_tests )
  {
    CAPTURE( test.title );
    CHECK_EQ( static_cast<int>( RS::quantity_from_axis_title( test.title ) ), static_cast<int>( test.quantity ) );
    const RS::Unit unit = RS::unit_from_axis_title( test.title );
    CHECK_EQ( static_cast<int>( unit.quantity ), static_cast<int>( test.unit ) );
    CHECK_EQ( unit.scale, doctest::Approx( test.scale ) );
  }//for( const TitleTest &test : title_tests )
  
  
  struct WordTest{ const char *text; vector<string> words; };
  const vector<WordTest> word_tests = {
    WordTest{ "hEnergy", { "h", "Energy" } },
    WordTest{ "hEvsT_{#gamma}12", { "h", "E", "vs", "T", "gamma", "12" } },
    WordTest{ "h_E_vs_T", { "h", "E", "vs", "T" } },
    WordTest{ "EdepLaBr", { "Edep", "La", "Br" } },
    WordTest{ "LaBr3_Energy_keV", { "La", "Br", "3", "Energy", "keV" } },
    WordTest{ "ADCChannel", { "ADC", "Channel" } },
    WordTest{ "hEdepMeV", { "h", "Edep", "MeV" } }
  };
  for( const WordTest &test : word_tests )
    CHECK_EQ( join( RS::split_words( test.text ) ), join( test.words ) );
  
  CHECK_EQ( RS::plain_text( "E_{#gamma} [#mus]" ), "E_\xCE\xB3 [\xCE\xBCs]" );
  CHECK_EQ( RS::plain_text( "^{137}Cs at 30^{#circ}, detector #3" ), "137Cs at 30\xC2\xB0, detector #3" );
  CHECK_EQ( RS::plain_text( "#font[42]{Area (cm^{2})}" ), "Area (cm^2)" );
  
  
  struct TimeTest{ const char *text; double live; double real; };
  const TimeTest time_tests[] = {
    { "Cs137 live time: 300 s", 300.0, 0.0 },
    { "LT=300", 300.0, 0.0 },
    { "LT=300, RT=310", 300.0, 310.0 },
    { "tlive_300s", 300.0, 0.0 },
    { "real time 1 h", 0.0, 3600.0 },
    { "Live time (s): 1200; Real time (s): 1250", 1200.0, 1250.0 },
    { "t_{live} = 5 min, t_{real} = 5.5 min", 300.0, 330.0 },
    { "Cs137, 300 s live", 300.0, 0.0 },
    { "300 s live time, 310 s real time", 300.0, 310.0 },
    { "live time 0:05:00", 300.0, 0.0 },
    { "runtime 1h 30min", 0.0, 5400.0 },
    { "fLiveTime_ms = 1500", 1.5, 0.0 },
    { "run 300", 0.0, 0.0 },
    { "Spectrum 300 s", 0.0, 0.0 },
    { "Dead time 3 %", 0.0, 0.0 },
    { "lifetime 300 ns", 0.0, 0.0 },
    { "live time -5 s", 0.0, 0.0 },
    { "RT=300 K", 0.0, 0.0 },
    { "live time 1E300 s", 0.0, 0.0 },
    { "live time", 0.0, 0.0 },
    { "", 0.0, 0.0 },
    
    // Commas in numbers
    { "Background, live time: 86,400 s", 86400.0, 0.0 },
    { "LT=1,200 s, RT=1,250.5 s", 1200.0, 1250.5 },
    { "live time 300 s, real time 1,000 s", 300.0, 1000.0 },
    { "live time 1,5 h", 0.0, 0.0 },
    { "live time 1,2,3 s", 0.0, 0.0 },
    
    // Short labels, and times before or after their label
    { "Co60 Real: 600 s Live: 300 s", 300.0, 600.0 },
    { "Co60, Live: 300 s, Real: 600 s", 300.0, 600.0 },
    { "Ba133 LT 300s RT 310s", 300.0, 310.0 },
    { "Ba133 live 300", 0.0, 0.0 },
    { "live time 300 s real time 310 s", 300.0, 310.0 },
    { "30 min, live time 300 s", 300.0, 0.0 },
    { "1 h 30 min live", 5400.0, 0.0 },
    { "300 s live time 310 s real time", 0.0, 0.0 },  // Cant tell which time is for what
    
    { "live time 600 s, real time 300 s", 0.0, 0.0 },
    { "Start clock time 14:30:00", 0.0, 0.0 },
    { "Eu152, elapsed time 30 days since EOB", 0.0, 0.0 },
    
    // When it was measured, and not for how long
    { "Cs137 Run time: 2024-05-31 13:05:00", 0.0, 0.0 },
    { "Acquisition time: 2024-01-15 10:00:00", 0.0, 0.0 },
    { "Acq time 2023/11/02 12:10", 0.0, 0.0 },
    { "Measurement time 31.05.2024 14:00", 0.0, 0.0 },
    { "acquisition_time = 2024-05-31T13:05:00", 0.0, 0.0 },
    { "Run Time 20240531", 0.0, 0.0 },
    { "Run time: 13:05:00", 0.0, 0.0 },
    { "live time 86,400 s 2024-05-31", 86400.0, 0.0 },
    { "real time 1:00:00", 0.0, 3600.0 },
    
    { "live time 0,500 h", 0.0, 0.0 },
    { "live time: 1.234,5 s", 0.0, 0.0 },
    { "RT=310 s, LT=300 s", 300.0, 310.0 },
    { "Pulse duration 300 ns", 0.0, 0.0 }
  };//time_tests
  for( const TimeTest &test : time_tests )
  {
    CAPTURE( test.text );
    double live = -1.0, real = -1.0;
    CHECK_EQ( RS::times_from_text( test.text, live, real ), ((test.live > 0.0) || (test.real > 0.0)) );
    CHECK_EQ( live, doctest::Approx( test.live ) );
    CHECK_EQ( real, doctest::Approx( test.real ) );
  }//for( const TimeTest &test : time_tests )
  
  
  // Units given somewhere other than the axis title
  const auto scale_for = []( const size_t num_bins, const double upper, const string &axis_title, const string &title,
                             const string &counts_title ) -> RS::EnergyScale {
    RH::Axis axis;
    axis.num_bins = num_bins;
    axis.upper = upper;
    return RS::energy_scale( axis, axis_title, { title }, counts_title );
  };
  CHECK_EQ( scale_for( 1000, 10.0, "Energy", "", "Counts / 10 keV" ).kev_per_unit, 1000.0 );
  CHECK_EQ( scale_for( 1000, 10.0, "Energy", "", "Counts / 0.01 keV" ).kev_per_unit, 1.0 );
  CHECK_EQ( static_cast<int>( scale_for( 1000, 10.0, "Energy", "", "Counts / 10 keV" ).source ), static_cast<int>( RS::EnergySource::OtherText ) );
  CHECK_EQ( scale_for( 1000, 10.0, "", "X-rays [keV]", "" ).kev_per_unit, 1.0 );
  CHECK_EQ( scale_for( 1000, 100.0, "", "2.5 MeV neutrons", "" ).kev_per_unit, 1.0 );
  CHECK_EQ( static_cast<int>( scale_for( 1000, 100.0, "", "2.5 MeV neutrons", "" ).source ), static_cast<int>( RS::EnergySource::Guess ) );
  CHECK_EQ( scale_for( 1000, 20.0, "", "", "" ).kev_per_unit, 1000.0 );
  CHECK_EQ( scale_for( 1000, 20.1, "", "", "" ).kev_per_unit, 1.0 );
  CHECK_EQ( static_cast<int>( scale_for( 65536, 65536.0, "", "", "" ).source ), static_cast<int>( RS::EnergySource::Channels ) );
  CHECK_FALSE( scale_for( 1000, 1.0E6, "", "", "" ).usable );
  CHECK_FALSE( scale_for( 1000, 1.0E6, "Energy [keV]", "", "" ).usable );
  CHECK( scale_for( 1000, 5.0E4, "Energy [keV]", "", "" ).usable );
  CHECK_FALSE( scale_for( 63, 3000.0, "Energy [keV]", "", "" ).usable );
}//TEST_CASE( "Rules for text" )


TEST_CASE( "Energy calibration" )
{
  // Edges from a cubic polynomial give back the polynomial
  const vector<double> coefficients = { -5.0, 0.7, 1.0E-5, -1.0E-10 };
  vector<double> edges;
  for( size_t i = 0; i <= 4096; ++i )
  {
    const double x = static_cast<double>( i );
    edges.push_back( coefficients[0] + x*(coefficients[1] + x*(coefficients[2] + x*coefficients[3])) );
  }
  const vector<double> found = RS::polynomial_from_edges( edges );
  REQUIRE_EQ( found.size(), 4 );
  for( size_t i = 0; i < 4; ++i )
    CHECK_EQ( found[i], doctest::Approx( coefficients[i] ).epsilon( 1.0E-4 ) );
  
  vector<double> uneven = edges;
  uneven[100] += 0.3;
  CHECK( RS::polynomial_from_edges( uneven ).empty() );
  
  for( const vector<double> &these_edges : { edges, uneven } )
  {
    AxisSpec axis( 4096, these_edges.front(), these_edges.back(), "Energy [keV]" );
    axis.edges = these_edges;
    RootWriter writer;
    writer.add_histogram( make_1d( "TH1D", "h", "", axis ) );
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, writer.write() ) );
    const shared_ptr<const SpecUtils::EnergyCalibration> cal = spec.measurement_at_index( 0 )->energy_calibration();
    REQUIRE( cal );
    CHECK_EQ( static_cast<int>( cal->type() ), static_cast<int>( (these_edges == edges) ? SpecUtils::EnergyCalType::Polynomial
                                                                                       : SpecUtils::EnergyCalType::LowerChannelEdge ) );
    REQUIRE_EQ( cal->channel_energies()->size(), these_edges.size() );
    for( size_t i = 0; i < these_edges.size(); i += 50 )
      CHECK_EQ( (*cal->channel_energies())[i], doctest::Approx( these_edges[i] ).epsilon( 1.0E-5 ) );
  }//for( with and without a matching polynomial )
  
  // Starts at a higher energy than allowed for polynomials
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1D", "h", "", AxisSpec( 100, 6.0, 9.0, "E [MeV]" ) ) );
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, writer.write() ) );
  CHECK_EQ( spec.measurement_at_index( 0 )->gamma_energy_min(), doctest::Approx( 6000.0 ) );
  CHECK_EQ( spec.measurement_at_index( 0 )->gamma_energy_max(), doctest::Approx( 9000.0 ) );
}//TEST_CASE( "Energy calibration" )


TEST_CASE( "Empty rows at the end" )
{
  const auto num_kept = []( const vector<double> &counts ) -> size_t {
    return RS::num_rows_with_data( counts, vector<double>( counts.size(), 1.0 ) );
  };
  
  vector<double> counts( 100, 0.0 );
  CHECK_EQ( num_kept( counts ), 100 );
  std::fill( begin(counts), begin(counts) + 50, 10.0 );
  CHECK_EQ( num_kept( counts ), 50 );
  
  // Could be by chance, if there are few counts
  std::fill( begin(counts), begin(counts) + 50, 0.0 );
  counts[3] = counts[20] = counts[49] = 1.0;
  CHECK_EQ( num_kept( counts ), 100 );
  
  // A source that decays away; the average rate is a lot higher than the rate at the end
  for( size_t i = 0; i < 100; ++i )
    counts[i] = std::floor( 1000.0 * exp( -0.2*static_cast<double>(i) ) );
  CHECK_EQ( num_kept( counts ), 100 );
}//TEST_CASE( "Empty rows at the end" )


TEST_CASE( "Multiple histograms, choosing between them, and N42 files" )
{
  const HistSpec hist_1 = make_2d( "TH2D", "hEvsT1", "Detector 1", AxisSpec( 30, 0.0, 30.0, "Time [s]" ), kev_axis( 512 ), false );
  const HistSpec hist_2 = make_2d( "TH2D", "hEvsT2", "Detector <2>", AxisSpec( 20, 0.0, 20.0, "Time" ), kev_axis( 512 ), false );
  
  RootWriter writer;
  writer.add_histogram( hist_1 );
  const size_t dir = writer.add_directory( 0, "run \"1\" & 2" );
  writer.add_histogram( hist_2, dir );
  writer.add_histogram( make_1d( "TH1D", "h1", "Background, LT=60", kev_axis() ) );
  writer.add_histogram( make_1d( "TH1D", "h2", "Foreground, LT=30", kev_axis() ) );
  
  SpecUtils::SpecFile orig;
  REQUIRE( load( orig, writer.write() ) );
  REQUIRE_EQ( orig.num_measurements(), 52 );
  CHECK_FALSE( orig.passthrough() );
  
  const vector<SpecUtils::RootHistogramSamples> hists = SpecUtils::root_histogram_samples( orig );
  REQUIRE_EQ( hists.size(), 4 );
  CHECK_EQ( hists[0].class_name, "TH2D" );
  CHECK_EQ( hists[0].path, "hEvsT1;1" );
  CHECK( hists[0].two_dimensional );
  CHECK( hists[0].is_time_series() );
  CHECK_EQ( hists[0].sample_numbers.size(), 30 );
  CHECK_EQ( *begin(hists[1].sample_numbers), 31 );
  CHECK_EQ( hists[1].path, "run \"1\" & 2/hEvsT2;1" );
  CHECK_FALSE( hists[2].two_dimensional );
  
  CHECK_THROWS( SpecUtils::keep_root_histograms( orig, set<string>{ "something else" } ) );
  REQUIRE_EQ( orig.num_measurements(), 52 );
  
  set<string> uuids;
  uuids.insert( orig.uuid() );
  
  for( size_t choice = 0; choice < 3; ++choice )
  {
    CAPTURE( choice );
    const bool is_2d = (choice < 2);
    
    SpecUtils::SpecFile spec = orig;
    set<string> to_keep;
    to_keep.insert( hists[choice].remark );
    if( !is_2d )
      to_keep.insert( hists[3].remark );
    SpecUtils::keep_root_histograms( spec, to_keep );
    
    CHECK_EQ( spec.num_measurements(), (is_2d ? hists[choice].sample_numbers.size() : size_t(2)) );
    CHECK_EQ( spec.passthrough(), is_2d );
    CHECK_FALSE( spec.uuid().empty() );
    CHECK( uuids.insert( spec.uuid() ).second );
    
    // Notes about the other histograms are gone
    CHECK_EQ( SpecUtils::contains( join( spec.parse_warnings() ), "unit of time" ), (choice == 1) );
    CHECK_EQ( SpecUtils::contains( join( spec.remarks() ), "\"hEvsT1;1\": " ), (choice == 0) );
    
    // Saving the file, and reading it back, needs to keep it a time-series, and still know which histogram it is.
    stringstream n42;
    REQUIRE( spec.write_2012_N42( n42 ) );
    SpecUtils::SpecFile from_n42;
    REQUIRE( from_n42.load_from_N42( n42 ) );
    CHECK_EQ( from_n42.num_measurements(), spec.num_measurements() );
    CHECK_EQ( from_n42.passthrough(), is_2d );
    const vector<SpecUtils::RootHistogramSamples> n42_hists = SpecUtils::root_histogram_samples( from_n42 );
    REQUIRE_EQ( n42_hists.size(), to_keep.size() );
    CHECK_EQ( n42_hists[0].remark, hists[choice].remark );
    CHECK_EQ( n42_hists[0].path, hists[choice].path );
    CHECK_EQ( from_n42.measurement_at_index( 0 )->title(), spec.measurement_at_index( 0 )->title() );
    CHECK_EQ( from_n42.measurement_at_index( 0 )->live_time(), spec.measurement_at_index( 0 )->live_time() );
    
    // Summing all the rows shouldnt give a list of thousands of remarks, and the sum isnt a time-series.
    const shared_ptr<SpecUtils::Measurement> sum = spec.sum_measurements( spec.sample_numbers(), spec.detector_names(), nullptr );
    REQUIRE( sum );
    if( is_2d )
    {
      CHECK_EQ( sum->remarks().size(), 1 );
      
      SpecUtils::SpecFile sums;
      for( int sample = 1; sample <= 3; ++sample )
      {
        const shared_ptr<SpecUtils::Measurement> meas = make_shared<SpecUtils::Measurement>( *sum );
        meas->set_sample_number( sample );
        sums.add_measurement( meas, false );
      }
      sums.cleanup_after_load();
      CHECK_FALSE( sums.passthrough() );
    }//if( is_2d )
  }//for( size_t choice = 0; choice < 3; ++choice )
}//TEST_CASE( "Multiple histograms, choosing between them, and N42 files" )


TEST_CASE( "Choosing histograms with punctuation in their names" )
{
  // Remarks about a histogram start with its name in quotes, and then a colon
  const string odd_name = "a\": b";
  const AxisSpec time( 5, 0.0, 5.0, "Time [s]" );
  RootWriter writer;
  writer.add_histogram( make_2d( "TH2F", odd_name, "", kev_axis( 512 ), time, true ) );
  writer.add_histogram( make_2d( "TH2F", "c", "", kev_axis( 512 ), time, true ) );
  const string data = writer.write();
  
  for( const size_t keep : { 0, 1 } )
  {
    SpecUtils::SpecFile spec;
    REQUIRE( load( spec, data ) );
    const vector<SpecUtils::RootHistogramSamples> hists = SpecUtils::root_histogram_samples( spec );
    REQUIRE_EQ( hists.size(), 2 );
    SpecUtils::keep_root_histograms( spec, { hists[keep].remark } );
    CHECK_EQ( spec.num_measurements(), 5 );
    const string remarks = join( spec.remarks() );
    CHECK_EQ( SpecUtils::contains( remarks, "\"a\": b;1\": energy is" ), (keep == 0) );
    CHECK_EQ( SpecUtils::contains( remarks, "\"c;1\": energy is" ), (keep == 1) );
  }//for( const size_t keep : { 0, 1 } )
}//TEST_CASE( "Choosing histograms with punctuation in their names" )


TEST_CASE( "Loading by file name" )
{
  RootWriter writer;
  writer.add_histogram( make_1d( "TH1D", "h", "Title", kev_axis() ) );
  const string data = writer.write();
  
  // The contents are used to recognize the file, not the extension.
  const string path = SpecUtils::temp_file_name( "test_root_histograms", SpecUtils::temp_dir() );
  {
#ifdef _WIN32
    ofstream file( SpecUtils::convert_from_utf8_to_utf16( path ).c_str(), ios::out | ios::binary );
#else
    ofstream file( path.c_str(), ios::out | ios::binary );
#endif
    REQUIRE( file.is_open() );
    file.write( data.data(), static_cast<streamsize>( data.size() ) );
  }
  
  for( const SpecUtils::ParserType type : { SpecUtils::ParserType::Auto, SpecUtils::ParserType::Root } )
  {
    SpecUtils::SpecFile spec;
    CHECK( spec.load_file( path, type, "" ) );
    CHECK_EQ( spec.num_measurements(), 1 );
    CHECK_EQ( spec.filename(), path );
  }
  SpecUtils::remove_file( path );
  
  // The stream position is restored on failure, and the ROOT file does not need to be at the start of the stream.
  stringstream not_root( "roots of a tree, and other things that are not a ROOT file" );
  SpecUtils::SpecFile spec;
  CHECK_FALSE( spec.load_from_root( not_root ) );
  CHECK_EQ( static_cast<int>( not_root.tellg() ), 0 );
  CHECK_FALSE( RH::is_root_file( not_root ) );
  
  stringstream offset( "12345" + data, ios::in | ios::binary );
  offset.seekg( 5 );
  CHECK( RH::is_root_file( offset ) );
  CHECK_EQ( static_cast<int>( offset.tellg() ), 5 );
  CHECK( spec.load_from_root( offset ) );
}//TEST_CASE( "Loading by file name" )


TEST_CASE( "Truncated and corrupted files" )
{
  // There isnt much to check about the results, other than that there isnt a crash, or taking forever; is best run with the address
  //  sanitizer.
  vector<string> files;
  for( const bool geant4 : { false, true } )
  {
    for( const bool big_file : { false, true } )
    {
      for( const Compression compression : { Compression::None, Compression::Zlib, Compression::Lz4 } )
      {
#if( !SpecUtils_ENABLE_URI_SPECTRA )
        if( compression == Compression::Zlib )
          continue;
#endif
        RootWriter writer( geant4, big_file );
        writer.set_compression( compression );
        const size_t dir = writer.add_directory( 0, "dir" );
        writer.add_histogram( make_1d( "TH1F", "h1", "LT=300", kev_axis( 64 ) ) );
        writer.add_histogram( make_2d( "TH2S", "h2", "E vs T", AxisSpec( 5, 0.0, 5.0, "" ), kev_axis( 64 ), false ), dir );
        AxisSpec variable( 64, 0.0, 64.0*64.0, "Energy [keV]" );
        for( size_t i = 0; i <= 64; ++i )
          variable.edges.push_back( static_cast<double>( i*i ) );
        const vector<ListItem> items = {
          ListItem{ "TH1D", histogram_object( make_1d( "TH1D", "h3", "", variable ), geant4 ) },
          ListItem{ "TNamed", named_object( "live_time", "20 s" ) },
          ListItem{ "TH1D", histogram_object( make_1d( "TH1D", "h4", "", kev_axis( 64 ) ), geant4 ) }
        };
        writer.add_object( dir, "TList", "list", "", list_object( items, writer.header_size( "TList", "list", "" ), false ) );
        writer.add_object( 0, "TParameter<double>", "real_time", "", parameter_object( "real_time", 30.0 ) );
        files.push_back( writer.write() );
        files.push_back( writer.write( false ) );
        
        SpecUtils::SpecFile spec;
        REQUIRE( load( spec, files.back() ) );
        REQUIRE_EQ( spec.num_measurements(), 8 );
      }//for( loop over compression )
    }//for( const bool big_file : { false, true } )
  }//for( const bool geant4 : { false, true } )
  
  mt19937 gen( 5489 );
  for( const string &file : files )
  {
    for( size_t length = 0; length < file.size(); length += ((length < 600) ? 7 : 211) )
    {
      const string truncated = file.substr( 0, length );
      SpecUtils::SpecFile spec;
      load( spec, truncated );
      summarize( truncated );
    }//for( loop over lengths )
    
    for( size_t iteration = 0; iteration < 250; ++iteration )
    {
      string corrupted = file;
      const size_t num_changes = 1 + (gen() % 4);
      for( size_t i = 0; i < num_changes; ++i )
      {
        const size_t pos = gen() % corrupted.size();
        
        // Large and small values of sizes and counts are more interesting than random ones
        static const unsigned char values[] = { 0x00, 0x01, 0x3F, 0x40, 0x7F, 0x80, 0xFF };
        const bool special = ((gen() % 2) == 0);
        corrupted[pos] = static_cast<char>( special ? values[gen() % sizeof(values)] : static_cast<unsigned char>( gen() % 256 ) );
        if( (gen() % 4) == 0 )
        {
          for( size_t j = pos; j < std::min( pos + 4, corrupted.size() ); ++j )
            corrupted[j] = corrupted[pos];
        }
      }//for( size_t i = 0; i < num_changes; ++i )
      
      SpecUtils::SpecFile spec;
      if( load( spec, corrupted ) )
        CHECK( spec.num_measurements() > 0 );
      summarize( corrupted );
    }//for( size_t iteration = 0; iteration < 250; ++iteration )
  }//for( const string &file : files )
}//TEST_CASE( "Truncated and corrupted files" )


TEST_CASE( "Many rows" )
{
  // The time to load should go up linearly with the number of rows; if something is quadratic, this will be noticeable.
  const size_t num_rows = 100000;
  HistSpec hist( "TH2C", "h", "", AxisSpec( 64, 0.0, 3000.0, "Energy [keV]" ), AxisSpec( num_rows, 0.0, 0.1*num_rows, "Time [s]" ) );
  for( size_t row = 0; row < num_rows; ++row )
    hist.cell( 1 + (row % 64), row + 1 ) = 1.0 + (row % 3);
  RootWriter writer;
  writer.add_histogram( hist );
  SpecUtils::SpecFile spec;
  REQUIRE( load( spec, writer.write() ) );
  CHECK_EQ( spec.num_measurements(), num_rows );
  CHECK( spec.passthrough() );
  CHECK_EQ( spec.gamma_real_time(), doctest::Approx( 0.1*num_rows ).epsilon( 0.001 ) );
}//TEST_CASE( "Many rows" )
