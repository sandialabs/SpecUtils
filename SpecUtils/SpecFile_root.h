#ifndef SpecUtils_SpecFile_root_h
#define SpecUtils_SpecFile_root_h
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
#include <string>
#include <vector>
#include <cstddef>
#include <istream>

/** How the histograms of a ROOT file are made into spectra.
 
 - A TH1 with energy on its axis becomes a spectrum, with its own sample number.
 - Each row (or column) of a TH2 becomes a spectrum, with its own sample number; which axis is energy is worked out from the text
   of the axes, title, and name of the histogram, from its binning, and if need be, from the data.
 
 The first part of this file is for use with a #SpecUtils::SpecFile that came from a ROOT file.
 The second part is the rules used to decide what is what; they are here so they can be tested without needing a file.
 
 See RootHistograms.h for the decoding of the files.
 */
namespace SpecUtils
{
class SpecFile;
class Measurement;

/** The samples that came from one histogram of a ROOT file. */
struct RootHistogramSamples
{
  /** The remark all the spectra from the histogram have; identifies the histogram, see #root_histogram_remark. */
  std::string remark;
  
  /** Ex. "TH2D" */
  std::string class_name;
  
  /** Where the histogram was in the ROOT file; ex. "run12/hEnergyVsTime;1". */
  std::string path;
  
  /** If from a TH2. */
  bool two_dimensional;
  
  std::set<int> sample_numbers;
  
  /** If the samples are (nominally) consecutive in time; i.e., are from a TH2, and there are enough of them to not be, ex., just the
   sums of its rows that were used as foreground and background.
   */
  bool is_time_series() const;
};//struct RootHistogramSamples


/** Returns the remark that marks a #Measurement as being from the specified histogram; ex.
 `ROOT histogram: TH2D "run12/hEnergyVsTime;1"`
 
 The remark is the same for all rows of a TH2, and as it is an ordinary remark, it is kept when written to N42 files.
 */
std::string root_histogram_remark( const std::string &class_name, const std::string &path );

/** Returns the remark that marks the #Measurement as being from a ROOT histogram, or an empty string if it isnt from one. */
std::string root_histogram_remark( const Measurement &meas );

/** Groups the samples of a file by the ROOT histogram they are from, in the order they are in the file.
 
 Measurements that are not from a ROOT histogram are not included, so the answer is empty for all other types of files.
 */
std::vector<RootHistogramSamples> root_histogram_samples( const SpecFile &file );

/** Removes everything from the file that is not from the specified histograms, including the warnings and remarks of the file that
 are about the removed histograms.
 
 @param remarks_to_keep The #RootHistogramSamples::remark of the histograms to keep.
 
 The UUID of the file will be changed, since it is no longer the same data.
 Throws exception, without changing the file, if nothing would be left.
 */
void keep_root_histograms( SpecFile &file, const std::set<std::string> &remarks_to_keep );


/** If the spectra of a file should be shown as a time-series (i.e., as search-mode data). */
enum class RootTimeSeries : int
{
  /** Some, or all, of the spectra are not from ROOT histograms. */
  NotRootHistograms,
  
  /** The spectra are all rows of the same 2D histogram, and there are enough of them. */
  Yes,
  
  No
};//enum class RootTimeSeries

/** Used by #SpecFile::cleanup_after_load, as the spectra will often have a nominal dwell time of one second, so the usual criteria
 for search-mode data can not be used.
 */
RootTimeSeries root_time_series_status( const SpecFile &file );


/** What is in a ROOT file; for telling the user why no spectra could be loaded from it. */
struct RootFileSummary
{
  RootFileSummary();
  
  bool is_root_file;
  
  /** The number of TH1 and TH2 histograms. */
  size_t num_histograms;
  
  /** The number of histograms that can be used as spectra. */
  size_t num_usable;
  
  /** The number of trees (TTree, TNtuple, RNTuple, ...); the events in them are not read. */
  size_t num_trees;
  
  /** The number of all other objects, by class name. */
  std::map<std::string,size_t> other_objects;
  
  /** Why histograms were not used, or what could not be read. */
  std::vector<std::string> problems;
};//struct RootFileSummary

/** Does not throw exception. The position of the stream is restored. */
RootFileSummary summarize_root_file( std::istream &input );


namespace RootHistograms
{
  struct Axis;
  struct Histogram;
}


/** The rules used to decide what a histogram has in it. */
namespace RootSpectra
{
  /** What the values of an axis are. */
  enum class Quantity : int
  {
    Unknown,
    Energy,
    
    /** The energy, but not calibrated; ex. ADC channel, or pulse height. */
    Channel,
    
    Time,
    Angle,
    Distance,
    
    /** Something that is known to not be any of the others; ex. multiplicity, or efficiency. */
    Other
  };//enum class Quantity


  /** Converts TLatex markup to plain text; ex. "E_{#gamma} [#mus]" to "E_γ [μs]". */
  std::string plain_text( const std::string &tlatex );
  
  /** Splits text into words at spaces, punctuation, changes of case, and before and after numbers, with TLatex symbols spelled out;
   ex. "hEvsT_{#gamma}12" to {"h", "E", "vs", "T", "gamma", "12"}.
   */
  std::vector<std::string> split_words( const std::string &text );


  /** A unit given in the title of an axis. */
  struct Unit
  {
    Unit();
    Unit( const Quantity quantity, const double scale );
    
    /** Will be #Quantity::Unknown if there isnt a unit. */
    Quantity quantity;
    
    /** What to multiply by to get keV for energies, or seconds for time; is one for everything else. */
    double scale;
  };//struct Unit
  
  /** Finds the unit in the title of an axis; ex. "Energy [MeV]", "Time (s)", "E / keV", or "Energy, keV". */
  Unit unit_from_axis_title( const std::string &title );
  
  /** What an axis is, from its title, including any unit. */
  Quantity quantity_from_axis_title( const std::string &title );
  
  
  /** The text we know, or can guess, for each axis of a histogram. */
  struct HistogramText
  {
    std::string main_title;
    std::string x_title;
    std::string y_title;
    
    /** What the title or name of the histogram says, using ROOTs convention of "y versus x"; ex. for "Energy vs Time" `y_hint`
     is "Energy", and `x_hint` is "Time".
     */
    std::string x_hint;
    std::string y_hint;
  };//struct HistogramText
  
  HistogramText histogram_text( const RootHistograms::Histogram &hist );
  
  
  /** How the energy of an axis was determined. */
  enum class EnergySource : int
  {
    /** The unit was given for the axis. */
    AxisTitle,
    
    /** The unit was given somewhere else; e.g., "Counts / 0.5 keV", or in the title of the histogram. */
    OtherText,
    
    /** The axis is in channels, so we just used 1 keV per channel. */
    Channels,
    
    /** No unit was given, so was guessed from the range of values. */
    Guess
  };//enum class EnergySource
  
  struct EnergyScale
  {
    EnergyScale();
    
    /** If the axis can be the energies of a spectrum. */
    bool usable;
    
    /** If not usable, a description of why not; ex. "has fewer than 64 energy bins". */
    std::string problem;
    
    EnergySource source;
    
    /** What to multiply the axis values by to get keV; not used for #EnergySource::Channels. */
    double kev_per_unit;
  };//struct EnergyScale
  
  /** Determines the energy scale of an axis, and if it is reasonable for it to be energy.
   
   @param axis The axis in question.
   @param axis_text The title of the axis, or if it doesnt have one, any other text that is about the axis.
   @param other_text The titles and name of the histogram; only used if there is no unit in `axis_text`.
   @param counts_title The title of the axis with the counts, for one dimensional histograms.
   */
  EnergyScale energy_scale( const RootHistograms::Axis &axis, const std::string &axis_text,
                            const std::vector<std::string> &other_text, const std::string &counts_title );
  
  
  /** Which axis of a 2D histogram is energy. */
  struct AxisChoice
  {
    AxisChoice();
    
    /** If either axis can be energy. */
    bool usable;
    
    /** If not usable, the reason. */
    std::string problem;
    
    bool energy_is_x;
    
    /** False if there wasnt much to go on, so the user should be told. */
    bool certain;
    
    /** What decided it; ex. "the title of the x-axis". */
    std::string reason;
    
    EnergyScale energy;
    
    /** The title, or hint, of the energy axis; may be empty. */
    std::string energy_text;
    
    /** What the other axis is. */
    Quantity other_quantity;
    
    /** The title, or hint, of the other axis; may be empty. */
    std::string other_text;
    
    /** How many seconds the values of the other axis are, if it is time. */
    double seconds_per_unit;
    
    /** If the unit of time was given. */
    bool time_unit_given;
  };//struct AxisChoice
  
  AxisChoice choose_energy_axis( const RootHistograms::Histogram &hist );
  
  
  /** Looks for live and real times in text; ex. "live time: 300 s", "LT=300", "tlive_300s", or "real time 1 h".
   
   The time must be labeled as such, a number by itself is not enough.  If no unit is given, it is taken to be seconds.
   
   Times not found are set to zero. Returns if either was found.
   */
  bool times_from_text( const std::string &text, double &live_time, double &real_time );
  
  
  /** Finds the polynomial (up to cubic) that gives all the bin edges, to a small fraction of the width of the bins.
   
   Returns an empty answer if there isnt one.
   */
  std::vector<double> polynomial_from_edges( const std::vector<double> &edges );
  
  
  /** Returns how many rows to keep, when there are only empty rows after that, that can not be by chance (e.g., when the time axis
   of a histogram is longer than the measurement).
   
   @param row_counts The number of counts in each row.
   @param row_times The duration of each row; must be same length as `row_counts`.
   */
  size_t num_rows_with_data( const std::vector<double> &row_counts, const std::vector<double> &row_times );
}//namespace RootSpectra
}//namespace SpecUtils

#endif //SpecUtils_SpecFile_root_h
