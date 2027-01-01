#ifndef SpecUtils_RootHistograms_h
#define SpecUtils_RootHistograms_h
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
#include <memory>
#include <string>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <istream>

/** Reads one and two dimensional histograms, and small pieces of text and numbers, from files of the CERN ROOT
 framework (https://root.cern), without needing ROOT.

 This is only about decoding the files; what a histogram means, and making spectra of them, is in SpecFile_root.h.

 Handled:
 - Files written by ROOT version 3 and newer, and by the writer included with Geant4 ("g4tools"), which leaves out
   the byte counts of some of the layers of an object.
 - Files that were not closed (e.g., the program writing it crashed), which do not have a list of what is in them.
 - TH1 and TH2 of all the numeric types, directly in the file, in directories, or in a TList or TObjArray.
 - Uncompressed data, zlib (if SpecUtils is built with SpecUtils_ENABLE_URI_SPECTRA, as this is when it links to zlib),
   and LZ4.  Not ZSTD or LZMA.

 Files are not trusted: all sizes, counts, and positions are checked against what is there, and against the limits
 below, before being used.
 */
namespace SpecUtils
{
namespace RootHistograms
{
  /** The largest uncompressed size of an object we will read, in bytes. */
  extern const size_t sm_max_object_size;

  /** The largest number of bins (including under and overflow) of a histogram we will read. */
  extern const size_t sm_max_num_cells;


  /** The type of number used for the bin contents; is the last letter of the class name (e.g., the "D" of "TH1D"). */
  enum class ValueType : int
  {
    Int8, Int16, Int32, Int64, Float32, Float64
  };//enum class ValueType


  /** An array of numbers within the data of an object.

   The numbers are left as they are in the file (big-endian, and of whichever type), and converted when asked for, so
   a large histogram is not held in memory twice.
   */
  class NumberArray
  {
  public:
    /** An empty array. */
    NumberArray();

    /** Throws exception if the array is not entirely within `data`. */
    NumberArray( const std::shared_ptr<const std::vector<unsigned char>> &data,
                 const size_t offset, const size_t num_values, const ValueType type );

    size_t size() const;
    bool empty() const;

    /** The value at `index`, which must be less than size(). */
    double at( const size_t index ) const;

  private:
    std::shared_ptr<const std::vector<unsigned char>> m_data;
    size_t m_offset;
    size_t m_size;
    ValueType m_type;
  };//class NumberArray


  /** An axis of a histogram. */
  struct Axis
  {
    Axis();

    /** The number of bins, not including the under and overflow; is at least one. */
    size_t num_bins;

    double lower;
    double upper;

    /** For bins that are not all the same width, the `num_bins + 1` edges of the bins; otherwise empty. */
    std::vector<double> edges;

    /** As given in the file, so may have the markup of TLatex, ex. "E_{#gamma} [keV]". */
    std::string title;

    /** If the axis is to be displayed as dates and times; its values are then seconds, usually with an offset that is
     given in `time_format` (ex. "%H:%M%F1970-01-01 00:00:00").
     */
    bool time_display;
    std::string time_format;

    /** Returns the lower edge of a bin, with the first bin (after the underflow) being bin zero.  `bin` may be up to
     `num_bins`, which gives the upper edge of the axis.
     */
    double edge( const size_t bin ) const;

    bool uniform() const;
  };//struct Axis


  /** A one or two dimensional histogram. */
  struct Histogram
  {
    Histogram();

    /** The directory within the file, not including the name of the file; ex. "", "run12", or "run12/det3".
     A histogram in a list has the name of the list as the last part.
     */
    std::string directory;
    std::string name;

    /** As given in the file, so may have TLatex markup, or text for the axes (ex. "main title;x title;y title"). */
    std::string title;

    /** Ex. "TH1D". */
    std::string class_name;

    /** Each time an object is written to a file with a name already used, it gets the next cycle number. */
    int cycle;

    int num_dimensions;
    Axis x;

    /** For a one dimensional histogram this axis only has a title, which is about the bin contents. */
    Axis y;

    /** The number of times the histogram was filled, as recorded in the file. */
    double entries;

    /** The bin contents, including the under and overflow bins; see `content(...)`. */
    NumberArray contents;

    /** The sum of the squares of weights of each bin; same order as `contents`.  Is empty if not kept. */
    NumberArray sum_weights_squared;

    /** The index of a bin into `contents` and `sum_weights_squared`; zero is the underflow bin, one the first normal bin
     and `num_bins + 1` the overflow bin.  For one dimensional histograms `y_bin` must be zero.
     */
    size_t cell( const size_t x_bin, const size_t y_bin = 0 ) const;
    double content( const size_t x_bin, const size_t y_bin = 0 ) const;

    /** The directory, name, and cycle, the same as ROOT would use to retrieve it; ex. "run12/hEnergy;1". */
    std::string path() const;
  };//struct Histogram


  /** Text, or a number, saved in the file; from a TNamed, TObjString, TParameter, or a TVectorT with a single element. */
  struct Metadata
  {
    std::string directory;
    std::string name;

    /** The text, or the number printed as text. */
    std::string value;
  };//struct Metadata


  /** An entry of the list of what is in the file. */
  struct Key
  {
    Key();

    std::string directory;
    std::string name;
    std::string title;
    std::string class_name;
    int cycle;

    /** Where the objects data starts, from the start of the ROOT file. */
    uint64_t data_offset;

    /** The number of bytes in the file; is smaller than `object_size` if compressed. */
    size_t data_size;

    /** The number of bytes when uncompressed. */
    size_t object_size;

    /** The size of the header of the object in the file; positions within the object are given relative to it. */
    size_t header_size;
  };//struct Key


  /** What we can do with objects of a class. */
  enum class ObjectKind : int
  {
    /** TH1C, TH1S, TH1I, TH1L, TH1F, TH1D, and the same for TH2 */
    Histogram,

    /** A list or array of objects: TList, THashList, TObjArray */
    Container,

    /** See #Metadata */
    Metadata,

    /** Anything else; ex., trees. */
    Other
  };//enum class ObjectKind

  ObjectKind object_kind( const std::string &class_name );


  /** The result of reading an object. */
  struct ReadObjects
  {
    /** Will have at most one entry, unless the object is a list. */
    std::vector<std::shared_ptr<const Histogram>> histograms;
    std::vector<Metadata> metadata;

    /** For objects in a list that are not used: their class names, and how many there are of them. */
    std::map<std::string,size_t> other_objects;

    /** Descriptions of what could not be read. */
    std::vector<std::string> problems;
  };//struct ReadObjects


  /** Returns if the data starts like a ROOT file does; 12 bytes are needed. */
  bool is_root_file( const char * const data, const size_t data_size );

  /** Same as other overload, but looks at the next bytes of the stream, and then puts the position back. */
  bool is_root_file( std::istream &input );


  /** Gives access to the contents of a ROOT file.

   Only the list of what is in the file is read when constructed, so files with a lot of other things in them (e.g., many
   GB of trees) are not a problem.
   */
  class File
  {
  public:
    /** The stream must be at the beginning of the ROOT file, be seekable, and outlive this object; its position is changed.

     Throws exception if it isnt a ROOT file, or is too damaged to find anything in.
     */
    explicit File( std::istream &input );

    /** Ex. 62804 is version 6.28/04; files bigger than 2 GB have 1000000 added. */
    int version() const;

    /** Ex. "6.28/04" */
    std::string version_string() const;

    /** When the file was created, in the local time of the computer that did so, ex. "2024-05-31 13:05:00". */
    const std::string &creation_time() const;

    /** If the file did not have a (readable) list of what is in it, so we looked through all of it to find the objects. */
    bool was_recovered() const;

    /** What is in the file, in the order of the list in the file, and not including directories.

     When an object was written a number of times with the same name, only the last one (highest cycle) is given.
     */
    const std::vector<Key> &keys() const;

    /** Descriptions of parts of the file that could not be read. */
    const std::vector<std::string> &problems() const;

    /** Reads an object.

     Does not throw exception if the object cant be read, but instead `ReadObjects::problems` will say so.

     There are limits to how much will be read in total from a file (e.g., for the objects in lists), so reading an object multiple
     times may eventually not work.
     */
    ReadObjects read( const Key &key );

  private:
    std::vector<unsigned char> read_bytes( const uint64_t offset, const size_t num_bytes );
    void read_key_list( const uint64_t offset, const std::string &directory, const int depth );
    void scan_for_keys( const uint64_t first_record );
    std::shared_ptr<const std::vector<unsigned char>> object_data( const Key &key );

    std::istream &m_input;
    std::streamoff m_start;
    uint64_t m_size;
    int m_version;
    bool m_recovered;
    
    /** How much more we are willing to read and decompress; see limits in the cpp file. */
    uint64_t m_object_bytes_left;
    uint64_t m_list_bytes_left;
    size_t m_num_entries;
    size_t m_num_list_objects_left;
    
    std::string m_creation_time;
    std::vector<Key> m_keys;
    std::vector<std::string> m_problems;

    /** Positions of the lists already read, so a damaged file can not have us going around in circles. */
    std::set<uint64_t> m_lists_read;

    File( const File & ) = delete;
    File &operator=( const File & ) = delete;
  };//class File


  /** Decompresses a LZ4 block (see https://github.com/lz4/lz4/blob/dev/doc/lz4_Block_format.md).

   Returns false if the data is not valid, or does not give exactly `output_size` bytes.
   */
  bool decompress_lz4_block( const unsigned char * const input, const size_t input_size,
                             unsigned char * const output, const size_t output_size );
}//namespace RootHistograms
}//namespace SpecUtils

#endif //SpecUtils_RootHistograms_h
