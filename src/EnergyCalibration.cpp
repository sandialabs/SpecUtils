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
#include <string>
#include <vector>
#include <limits>
#include <cstring>
#include <cassert>
#include <iostream>
#include <iterator>
#include <algorithm>

#if( PERFORM_DEVELOPER_CHECKS )
#include <mutex>
#include <sstream>
#include <iomanip>
#include <fstream>
#endif

#include "SpecUtils/ParseUtils.h"
#include "SpecUtils/StringAlgo.h"
#include "SpecUtils/CubicSpline.h"
#include "SpecUtils/EnergyCalibration.h"


using namespace std;

namespace
{
  /** The most lower channel energies, at the start of a spectrum, that may all have the same value;
   these zero-width channels (e.g., {0, 0, 0, 1.94, 4.64, ...} keV in a RIIDEye N42 file) are
   nudged down, to make the energies strictly increasing.
   */
  const size_t sm_max_leading_equal_energies = 9;

  /** Returns the value channel `index` gets when the first `num_equal` (equal) lower channel
   energies are nudged down: all but the last of them are lowered, in steps of the first non-zero
   channel width divided by `num_equal`.  Requires `index < num_equal < energies.size()`.
   */
  float nudged_leading_energy( const std::vector<float> &energies, const size_t num_equal,
                               const size_t index )
  {
    assert( (index < num_equal) && (num_equal < energies.size()) );
    const float value = energies[num_equal - 1];
    if( (index + 1) == num_equal )
      return value;
    const float step = (energies[num_equal] - value) / static_cast<float>(num_equal);
    return value - static_cast<float>(num_equal - 1 - index) * step;
  }//nudged_leading_energy(...)


  /** Nudges down the first `num_equal` lower channel energies, as returned by
   `EnergyCalibration::check_lower_energies(...)`, so they are strictly increasing.
   */
  void nudge_leading_equal_energies( std::vector<float> &energies, const size_t num_equal )
  {
    // Compute from the original values, before modifying any of them.
    std::vector<float> nudged( num_equal );
    for( size_t i = 0; i < num_equal; ++i )
      nudged[i] = nudged_leading_energy( energies, num_equal, i );
    std::copy( begin(nudged), end(nudged), begin(energies) );
  }//nudge_leading_equal_energies(...)
}//namespace


namespace SpecUtils
{
// Forward declarations for spline-accepting overloads (internal to this file)
double deviation_pair_correction( const double energy, const std::vector<CubicSplineNode> &spline );
double polynomial_energy( const double channel_number, const std::vector<float> &coeffs,
                          const std::vector<CubicSplineNode> &fwd_spline );
double fullrangefraction_energy( const double bin_number, const std::vector<float> &coeffs,
                                 const size_t nbin, const std::vector<CubicSplineNode> &fwd_spline );
double correction_due_to_dev_pairs( const double true_energy,
                                    const std::vector<CubicSplineNode> &fwd_spline,
                                    const std::vector<CubicSplineNode> &inv_spline );

const size_t EnergyCalibration::sm_min_channels = 1;
const size_t EnergyCalibration::sm_max_channels = 131072; //65536 + 8;

const float EnergyCalibration::sm_polynomial_offset_limit = 5500.0f;
  
  
EnergyCalibration::EnergyCalibration()
  : m_type( EnergyCalType::InvalidEquationType )
{
}


void EnergyCalibration::recompute_deviation_pair_splines()
{
  if( m_deviation_pairs.empty() )
  {
    m_deviation_pair_spline.clear();
    m_deviation_pair_inverse_spline.clear();
  }else
  {
    m_deviation_pair_spline = create_cubic_spline_for_dev_pairs( m_deviation_pairs );
    m_deviation_pair_inverse_spline = create_inverse_dev_pairs_cubic_spline( m_deviation_pairs );
  }
}//void recompute_deviation_pair_splines()


EnergyCalType EnergyCalibration::type() const
{
  return m_type;
}
  

bool EnergyCalibration::valid() const
{
  return (m_type != EnergyCalType::InvalidEquationType);
}

 
const std::vector<float> &EnergyCalibration::coefficients() const
{
  if( m_type == EnergyCalType::LowerChannelEdge )
    return (m_channel_energies ? *m_channel_energies : m_coefficients);  //ptr check JIC, but shouldnt be needed.

  return m_coefficients;
}


const std::vector<std::pair<float,float>> &EnergyCalibration::deviation_pairs() const
{
  return m_deviation_pairs;
}
  

const std::shared_ptr<const std::vector<float>> &EnergyCalibration::channel_energies() const
{
  return m_channel_energies;
}
 

size_t EnergyCalibration::num_channels() const
{
  switch ( m_type )
  {
    case EnergyCalType::FullRangeFraction:
    case EnergyCalType::Polynomial:
    case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
    case EnergyCalType::LowerChannelEdge:
      assert( m_channel_energies );
      return ((m_channel_energies && (m_channel_energies->size() > 1))
               ? (m_channel_energies->size()-1) : size_t(0));
      
    case EnergyCalType::InvalidEquationType:
      return 0;
  }//switch ( m_type )
  
  assert( 0 );
  return 0;
}//num_channels()


void EnergyCalibration::set_polynomial( const size_t num_channels,
                                       const std::vector<float> &coeffs,
                                       const std::vector<std::pair<float,float>> &dev_pairs )
{
  /// \TODO: possibly loosen this up to not have a number of channel requirement... should be fine?
  if( num_channels < sm_min_channels )
    throw runtime_error( "EnergyCalibration::set_polynomial: requires >=1 channels" );
  
  if( num_channels > sm_max_channels )
    throw runtime_error( "EnergyCalibration::set_polynomial: must be called with <= "
                        + std::to_string(sm_max_channels) + " channels"
                        " (called for " + std::to_string(num_channels) + ")" );
  
  //Find the last non-zero coefficients (e.g., strip off trailing zeros)
  size_t last_iter = coeffs.size();
  while( last_iter!=0 && coeffs[last_iter-1]==0.0f )
    --last_iter;
  
  if( last_iter < 2 )
    throw runtime_error( "EnergyCalibration::set_polynomial: requires >=2 coefficients" );
  
  for( size_t i = 0; i < last_iter; ++i )
  {
    if( IsNan(coeffs[i]) || IsInf(coeffs[i]) )
      throw runtime_error( "EnergyCalibration::set_polynomial: inf or nan coefficient" );
  }
  
  // Do a sanity check on calibration coefficients that they are reasonable; #polynomial_binning
  //  will check if the are strictly increasing.
  if( (coeffs[0] < -500.0)  //500 is arbitrary, but I have seen -450 in data!
     || (coeffs[0] > sm_polynomial_offset_limit)
      || (fabs(coeffs[1]) > 450.0)  //450 is arbitrary, lets 7 channels span 3000 keV
      || (last_iter==2 && coeffs[1]<=std::numeric_limits<float>::epsilon() )  //epsilon = 1.19209290E-07F (picked as arbitrary constant, no meaning behind epsilon)
      || (last_iter>=3 && coeffs[1]<=std::numeric_limits<float>::epsilon()
          && coeffs[2]<=std::numeric_limits<float>::epsilon()) )
   {
     throw runtime_error( "EnergyCalibration::set_polynomial: Coefficients are unreasonable" );
   }
  
  vector<float> finalcoefs( begin(coeffs), begin(coeffs) + last_iter );
  
  m_channel_energies = SpecUtils::polynomial_binning( finalcoefs, num_channels + 1, dev_pairs );
  
  m_type = EnergyCalType::Polynomial;
  m_coefficients.swap( finalcoefs );
  m_deviation_pairs = dev_pairs;
  recompute_deviation_pair_splines();
}//set_polynomial(...)
  
  
void EnergyCalibration::set_default_polynomial( const size_t num_channels,
                               const std::vector<float> &coeffs,
                               const std::vector<std::pair<float,float>> &dev_pairs )
{
  set_polynomial( num_channels, coeffs, dev_pairs );
  m_type = EnergyCalType::UnspecifiedUsingDefaultPolynomial;
}//set_default_polynomial(...)
  

void EnergyCalibration::set_full_range_fraction( const size_t num_channels,
                                const std::vector<float> &coeffs,
                                const std::vector<std::pair<float,float>> &dev_pairs )
{
  if( num_channels < sm_min_channels )
    throw runtime_error( "Full range fraction energy calibration requires >=1 channels" );
  
  if( num_channels > sm_max_channels )
    throw runtime_error( "Full range fraction energy calibration must have <= 64k channels" );
  
  //Find the last non-zero coefficients (e.g., strip off trailing zeros)
   size_t last_iter = coeffs.size();
   while( last_iter!=0 && coeffs[last_iter-1]==0.0f )
     --last_iter;
  
  if( last_iter < 2 )
    throw runtime_error( "Full range fraction energy calibration requires >=2 coefficients" );
  
  for( size_t i = 0; i < last_iter; ++i )
  {
    if( IsNan(coeffs[i]) || IsInf(coeffs[i]) )
      throw runtime_error( "Full range fraction has inf or nan coefficient" );
  }
  
  vector<float> finalcoefs( begin(coeffs), begin(coeffs)+last_iter );
  
  m_channel_energies = fullrangefraction_binning( finalcoefs, num_channels, dev_pairs, true );
  
  m_type = EnergyCalType::FullRangeFraction;
  m_coefficients.swap( finalcoefs );
  m_deviation_pairs = dev_pairs;
  recompute_deviation_pair_splines();
}//set_full_range_fraction(...)
  

size_t EnergyCalibration::check_lower_energies( const size_t num_channels,
                                                const std::vector<float> &channel_energies )
{
  if( num_channels < sm_min_channels )
    throw runtime_error( "EnergyCalibration::set_lower_channel_energy: must be called with >=1"
                         " channels" );
  
  if( num_channels > sm_max_channels )
    throw runtime_error( "EnergyCalibration::set_lower_channel_energy:"
                         " called with too many channels" );
  
  if( num_channels > channel_energies.size() )
    throw runtime_error( "EnergyCalibration::set_lower_channel_energy: not enough channel energies"
                         " for the specified number of channels." );
  
  const size_t numsrc_channels = std::min( num_channels+1, channel_energies.size() );

  // A few equal energies are allowed at the start of the spectrum (they will be nudged down);
  //  after them, the energies must be strictly increasing.
  size_t num_equal = 1;
  while( (num_equal < numsrc_channels) && (channel_energies[num_equal] == channel_energies[0]) )
    ++num_equal;

  const string invalid_msg = "EnergyCalibration::set_lower_channel_energy: invalid calibration"
                             " passed in at channel ";
  if( (num_equal > sm_max_leading_equal_energies) || (num_equal >= numsrc_channels) )
    throw std::runtime_error( invalid_msg + "1" );

  for( size_t i = 0; i < numsrc_channels; ++i )
  {
    if( !std::isfinite(channel_energies[i])
        || ((i >= num_equal) && (channel_energies[i] <= channel_energies[i-1])) )
      throw std::runtime_error( invalid_msg + std::to_string(i) );
  }

  // Make sure the nudged energies are finite and distinct, as floats (e.g., the first non-zero
  //  channel width isnt tiny compared to the energy).
  for( size_t i = 0; (num_equal > 1) && (i < num_equal); ++i )
  {
    const float nudged = nudged_leading_energy( channel_energies, num_equal, i );
    if( !std::isfinite(nudged)
        || (i && (nudged <= nudged_leading_energy( channel_energies, num_equal, i - 1 ))) )
      throw std::runtime_error( invalid_msg + std::to_string(i) );
  }

  return num_equal;
}//size_t check_lower_energies( const std::vector<float> &channel_energies )


void EnergyCalibration::set_lower_channel_energy( const size_t num_channels,
                                                  const std::vector<float> &channel_energies )
{
  if( channel_energies.size() <= 1 )
    throw runtime_error( "EnergyCalibration::set_lower_channel_energy: at least two channel"
                        " energies must be passed in." );
  
  const size_t num_leading_equal = check_lower_energies( num_channels, channel_energies );

  auto energies = std::make_shared<std::vector<float>>( num_channels + 1 );
  const size_t numsrc_channels = std::min( num_channels+1, channel_energies.size() );
  memcpy( &((*energies)[0]), &(channel_energies[0]), sizeof(float)*numsrc_channels );
  
  if( numsrc_channels < (num_channels+1) )
  {
    assert( num_channels == channel_energies.size() );
    assert( numsrc_channels == channel_energies.size() );
    assert( channel_energies.size() >= 2 );
    assert( num_channels >= 2 );
    const double upper_energy = 2.0*channel_energies[num_channels-1]
                                - channel_energies[num_channels-2];
    const float upper_float = static_cast<float>(upper_energy);
    if( !std::isfinite(upper_energy) || !std::isfinite(upper_float)
        || upper_float <= channel_energies[num_channels-1] )
      throw runtime_error( "EnergyCalibration::set_lower_channel_energy: extrapolated upper"
                           " channel energy is invalid" );
    (*energies)[num_channels] = upper_float;
  }

  // The extrapolation above only uses energies that nudging doesnt change (it leaves the last of the
  //  leading equal energies as-is), so it doesnt matter that we nudge after it.
  if( num_leading_equal > 1 )
    nudge_leading_equal_energies( *energies, num_leading_equal );

  m_coefficients.clear();
  m_deviation_pairs.clear();
  m_deviation_pair_spline.clear();
  m_deviation_pair_inverse_spline.clear();
  m_type = EnergyCalType::LowerChannelEdge;
  m_channel_energies = energies;
}//set_lower_channel_energy(...)


void EnergyCalibration::set_lower_channel_energy( const size_t num_channels,
                                                  std::vector<float> &&channel_energies )
{
  if( channel_energies.size() <= 1 )
    throw runtime_error( "EnergyCalibration::set_lower_channel_energy: at least two channel"
                        " energies must be passed in." );
  
  const size_t num_leading_equal = check_lower_energies( num_channels, channel_energies );
  assert( channel_energies.size() >= num_channels );

  // Compute, and validate, the extrapolated upper channel edge _before_ moving `channel_energies`,
  //  so that throwing here doesnt leave the callers vector in a moved-from state.
  const bool need_upper_energy = (channel_energies.size() < (num_channels+1));
  float upper_float = 0.0f;
  if( need_upper_energy )
  {
    // `check_lower_energies` requires `num_channels <= channel_energies.size()`, so getting here
    //  means the sizes are equal, and the >1 check above means there are at least two entries.
    assert( num_channels >= 2 );
    assert( channel_energies.size() == num_channels );
    const double upper_energy = 2.0*channel_energies[num_channels-1]
                                - channel_energies[num_channels-2];
    upper_float = static_cast<float>(upper_energy);
    if( !std::isfinite(upper_energy) || !std::isfinite(upper_float)
        || upper_float <= channel_energies[num_channels-1] )
      throw runtime_error( "EnergyCalibration::set_lower_channel_energy: extrapolated upper"
                           " channel energy is invalid" );
  }

  auto energies = std::make_shared<std::vector<float>>( std::move(channel_energies) );

  if( need_upper_energy )
    energies->push_back( upper_float );

  if( energies->size() > (num_channels+1) )
    energies->resize( num_channels+1 );

  // Validated by `check_lower_energies(...)` above, so this wont throw
  if( num_leading_equal > 1 )
    nudge_leading_equal_energies( *energies, num_leading_equal );

  m_coefficients.clear();
  m_deviation_pairs.clear();
  m_deviation_pair_spline.clear();
  m_deviation_pair_inverse_spline.clear();
  m_type = EnergyCalType::LowerChannelEdge;
  m_channel_energies = energies;
}//set_lower_channel_energy(...)


size_t EnergyCalibration::memmorysize() const
{
  size_t nbytes = sizeof(EnergyCalibration);
  nbytes += m_coefficients.capacity() * sizeof(float);
  nbytes += m_deviation_pairs.capacity() * sizeof(std::pair<float,float>);
  nbytes += m_deviation_pair_spline.capacity() * sizeof(CubicSplineNode);
  nbytes += m_deviation_pair_inverse_spline.capacity() * sizeof(CubicSplineNode);
  if( m_channel_energies )
    nbytes += sizeof(std::vector<float>) + (m_channel_energies->capacity() * sizeof(float));
  return nbytes;
}//size_t memmorysize() const


double EnergyCalibration::channel_for_energy( const double energy ) const
{
  switch( m_type )
  {
    case EnergyCalType::InvalidEquationType:
      throw runtime_error( "EnergyCalibration::channel_for_energy: InvalidEquationType" );
      
    case EnergyCalType::Polynomial:
    case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
      return find_polynomial_channel( energy, m_coefficients, num_channels(),
                                      m_deviation_pair_spline, m_deviation_pair_inverse_spline, 0.001 );

    case EnergyCalType::FullRangeFraction:
      return find_fullrangefraction_channel( energy, m_coefficients, num_channels(),
                                             m_deviation_pair_spline, m_deviation_pair_inverse_spline, 0.001 );
      
    case EnergyCalType::LowerChannelEdge:
    {
      assert( m_channel_energies && m_channel_energies->size() >= 2 );
      const auto &energies = *m_channel_energies;
      
      //Using upper_bound instead of lower_bound to properly handle the case
      //  where x == bin lower energy.
      const auto iter = upper_bound( begin(energies), end(energies), static_cast<float>(energy) );
      
      // TODO: decide what/if we want to return for case energy is the upper defined energy
      //if( iter == end(energies) )
      //{
      //  const float upper_energy = energies.back();
      //  if( static_cast<float>(energy) == upper_energy )
      //    return energies.size();
      //}//if( iter == end(energies) )
      
      if( (iter == begin(energies)) || (iter == end(energies)) )
      {
        const float lower_energy = energies.front();
        const float upper_energy = energies.back();
        const string above_below = (iter == begin(energies)) ? "below" : "above";
        throw runtime_error( "EnergyCalibration::channel_for_energy:"
                             " input " + above_below + " defined range; energy "
                             + std::to_string(energy) + " keV, where calibration is from "
                             + std::to_string(lower_energy)
                             + " to " + std::to_string(upper_energy) + " keV." );
      }//if( above or below valid range )
      
      //Linearly interpolate to get bin number.
      //  \TODO: use some sort of spline interpolation or something to make better estimate
      const float left_edge = *(iter - 1);
      const float right_edge = *iter;
      
      assert( static_cast<float>(energy) >= left_edge );
      assert( static_cast<float>(energy) <= right_edge );
      assert( right_edge > left_edge );
      const float fraction = (energy - left_edge) / (right_edge - left_edge);
      
      return (iter - begin(energies)) - 1 + fraction;
    }//case LowerChannelEdge:
  }//switch( m_type )
  
  assert( 0 );
  throw runtime_error( "Invalid cal - type - something really wack" );
  return 0.0;
}//float channel_for_energy(...)


double EnergyCalibration::energy_for_channel( const double channel ) const
{
  switch( m_type )
  {
    case EnergyCalType::InvalidEquationType:
      throw runtime_error( "EnergyCalibration::energy_for_channel: InvalidEquationType" );
    
    case EnergyCalType::Polynomial:
    case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
      return polynomial_energy( channel, m_coefficients, m_deviation_pair_spline );

    case EnergyCalType::FullRangeFraction:
      return fullrangefraction_energy( channel, m_coefficients, num_channels(), m_deviation_pair_spline );
      
    case EnergyCalType::LowerChannelEdge:
    {
      assert( m_channel_energies && m_channel_energies->size() >= 2 );
      const auto &energies = *m_channel_energies;
      
      if( channel < 0 )
        throw runtime_error( "EnergyCalibration::energy_for_channel: channel below zero" );
      
      // Check the range before casting to size_t, as casting NaN, or a value too large for
      //  size_t, is undefined behavior.
      if( std::isnan(channel) )
        throw runtime_error( "EnergyCalibration::energy_for_channel: channel is NaN" );
      
      if( channel > static_cast<double>(energies.size() - 1) )
        throw runtime_error( "EnergyCalibration::energy_for_channel: channel to large" );
      
      const size_t chan = static_cast<size_t>( channel );
      if( (chan >= energies.size()) || (((chan+1) == energies.size()) && (chan != channel)) )
        throw runtime_error( "EnergyCalibration::energy_for_channel: channel to large" );
      
      return (chan == channel) ? energies[chan]
                               : (energies[chan] + (channel - chan)*(energies[chan+1] - energies[chan]));
    }//case EnergyCalType::LowerChannelEdge:
  }//switch( m_type )
  
  assert( 0 );
  throw runtime_error( "Invalid cal - type - something really wack" );
  return 0.0;
}//float energy_for_channel( const float channel ) const


float EnergyCalibration::lower_energy() const
{
  if( m_type == EnergyCalType::InvalidEquationType )
    throw runtime_error( "EnergyCalibration::lower_energy: calibration not set" );
  
  assert( m_channel_energies && m_channel_energies->size() );
  
  return m_channel_energies->front();
}//float lower_energy() const;


float EnergyCalibration::upper_energy() const
{
  if( m_type == EnergyCalType::InvalidEquationType )
    throw runtime_error( "EnergyCalibration::lower_energy: calibration not set" );
  
  assert( m_channel_energies && m_channel_energies->size() );
  
  return m_channel_energies->back();
}//float upper_energy() const


bool EnergyCalibration::operator==( const EnergyCalibration &rhs ) const
{
  if( this == &rhs )
    return true;
  
  if( (m_type != rhs.m_type)
      || (m_coefficients != rhs.m_coefficients)
      || (m_deviation_pairs != rhs.m_deviation_pairs) )
    return false;
  
  if( (!m_channel_energies) != (!rhs.m_channel_energies) )
    return false;

  if( !m_channel_energies )
    return true;

  if( m_channel_energies->size() != rhs.m_channel_energies->size() )
    return false;

  // For LowerChannelEdge, the actual energies matter (coefficients are stored in the energies
  //  vector), so compare element-wise with a tolerance.
  if( m_type == EnergyCalType::LowerChannelEdge )
  {
    for( size_t i = 0; i < m_channel_energies->size(); ++i )
    {
      const float lhs_val = (*m_channel_energies)[i];
      const float rhs_val = (*rhs.m_channel_energies)[i];
      const float maxval = std::max( fabs(lhs_val), fabs(rhs_val) );
      if( fabs(lhs_val - rhs_val) > std::max( 1.0E-5f * maxval, 1.0E-6f ) )
        return false;
    }
  }//if( LowerChannelEdge )

  return true;
}//operator==


bool EnergyCalibration::operator!=( const EnergyCalibration &rhs ) const
{
  return !(operator==(rhs));
}//operator!=


bool EnergyCalibration::operator<( const EnergyCalibration &rhs ) const
{
  const size_t nleftchannel = m_channel_energies ? m_channel_energies->size() : 0u;
  const size_t nrightchannel = rhs.m_channel_energies ? rhs.m_channel_energies->size() : 0u;
  
  if( nleftchannel != nrightchannel )
    return (nleftchannel < nrightchannel);
  
  if( m_type != rhs.m_type )
    return (m_type < rhs.m_type);
  
  if( m_type == EnergyCalType::InvalidEquationType )
    return false;
  
  const bool is_lower_edge = (m_type == EnergyCalType::LowerChannelEdge);
  if( is_lower_edge )
  {
    assert( m_channel_energies );
    assert( rhs.m_channel_energies );
  }
  
  const vector<float> &lhscoef = (is_lower_edge ? *m_channel_energies : m_coefficients);
  const vector<float> &rhscoef = (is_lower_edge ? *rhs.m_channel_energies : rhs.m_coefficients);
  
  if( lhscoef.size() != rhscoef.size() )
    return (lhscoef.size() < rhscoef.size());
  
  for( size_t i = 0; i < lhscoef.size(); ++i )
  {
    const float leftcoef = lhscoef[i];
    const float rightcoef = rhscoef[i];
    const float maxcoef = std::max( fabs(leftcoef), fabs(rightcoef) );
    if( fabs(leftcoef - rightcoef) > (1.0E-5 * maxcoef) )
      return leftcoef < rightcoef;
  }//for( size_t i = 0; i < coefficients.size(); ++i )
  
  if( m_deviation_pairs.size() != rhs.m_deviation_pairs.size() )
    return (m_deviation_pairs.size() < rhs.m_deviation_pairs.size());
  
  for( size_t i = 0; i < m_deviation_pairs.size(); ++i )
  {
    const pair<float,float> &lv = m_deviation_pairs[i];
    const pair<float,float> &rv = rhs.m_deviation_pairs[i];
    const float maxenergy = std::max( fabs(lv.first), fabs(rv.first) );
    const float epsilon = 1.0E-5f;
    
    if( fabs(lv.first - rv.first) > (epsilon * maxenergy))
      return lv.first < rv.first;
      
    const float maxdeviation = std::max( fabs(lv.second), fabs(rv.second) );
    
    if( fabs(lv.second - rv.second) > (epsilon * maxdeviation) )
      return lv.second < rv.second;
  }//for( size_t i = 0; i < deviation_pairs_.size(); ++i )
      
  return false;
}//bool operator<(...)
      

#if( SpecUtils_ENABLE_EQUALITY_CHECKS )
void EnergyCalibration::equal_enough( const EnergyCalibration &lhs, const EnergyCalibration &rhs )
{
  char buffer[256] = { '\0' };
  
  auto floats_equiv = []( const float a, const float b ) -> bool {
    const auto diff = fabs(a - b);
    const auto maxval = std::max(fabs(a),fabs(b));
    return (diff <= (1.0E-5f*maxval) || (diff < std::numeric_limits<float>::epsilon()));
  };
  
  auto lhs_model = lhs.m_type;
  auto rhs_model = rhs.m_type;
  
  if( lhs_model == EnergyCalType::UnspecifiedUsingDefaultPolynomial )
    lhs_model = EnergyCalType::Polynomial;
  if( rhs_model == EnergyCalType::UnspecifiedUsingDefaultPolynomial )
    rhs_model = EnergyCalType::Polynomial;
  
  if( (lhs_model == rhs_model) && (lhs_model == EnergyCalType::InvalidEquationType) )
    return;
  
  if( (lhs_model != rhs_model)
      && (lhs_model == EnergyCalType::LowerChannelEdge || rhs_model == EnergyCalType::LowerChannelEdge) )
  {
    snprintf( buffer, sizeof(buffer), "Calibration model of LHS (%i) different from RHS (%i)",
              int(lhs.m_type), int(rhs.m_type) );
    throw runtime_error( buffer );
  }
  
  //Models are now: {both LowerChannelEdge}, {both Polynomial}, {both FullRangeFraction}, or
  //                {one Polynomial and one FullRangeFraction}
   
  const size_t nchannel = lhs.num_channels();
  const size_t rhs_nchannel = rhs.num_channels();
  if( nchannel != rhs_nchannel )
  {
    snprintf( buffer, sizeof(buffer),
              "Calibrations have different number of channel energies (LHS %i, RHS %i)",
              static_cast<int>(nchannel),
              static_cast<int>(rhs_nchannel) );
    throw runtime_error( buffer );
  }
  
  assert( lhs.m_channel_energies );
  assert( rhs.m_channel_energies );
  
  
  const auto &lhsdev = lhs.m_deviation_pairs;
  const auto &rhsdev = rhs.m_deviation_pairs;
  
  if( lhsdev.size() != rhsdev.size() )
  {
    snprintf( buffer, sizeof(buffer), "Number of deviation pairs of RHS (%i) doesnt match LHS (%i)",
             static_cast<int>(lhsdev.size()), static_cast<int>(rhsdev.size()) );
    throw runtime_error( buffer );
  }
  
  for( size_t i = 0; i < lhsdev.size(); ++i )
  {
    if( fabs(lhsdev[i].first - rhsdev[i].first) > 0.001f )
    {
      snprintf( buffer, sizeof(buffer), "Deviation pair %i has RHS energy %f and LHS %f",
                static_cast<int>(i), lhsdev[i].first, rhsdev[i].first );
      throw runtime_error( buffer );
    }
    
    if( fabs(lhsdev[i].second - rhsdev[i].second) > 0.001f )
    {
      snprintf( buffer, sizeof(buffer), "Deviation pair %i has RHS offset %f and LHS %f",
                static_cast<int>(i), lhsdev[i].second, rhsdev[i].second );
      throw runtime_error( buffer );
    }
  }//for( loop over deviation pairs )
  
  vector<float> lhscoef = lhs.m_coefficients;
  vector<float> rhscoef = rhs.m_coefficients;
  
  //if( lhs_model == EnergyCalType::LowerChannelEdge )
  //{
  //  lhscoef = *lhs.m_channel_energies;
  //  rhscoef = *rhs.m_channel_energies;
  //}
  
  if( lhs_model != rhs_model )
  {
    if( lhs_model != EnergyCalType::Polynomial )
      lhscoef = fullrangefraction_coef_to_polynomial( lhscoef, nchannel );
    if( rhs_model != EnergyCalType::Polynomial )
      rhscoef = fullrangefraction_coef_to_polynomial( rhscoef, nchannel );
  }//if( lhs_model != rhs_model )
  
  while( lhscoef.size() && lhscoef.back() == 0.0f )
    lhscoef.erase( lhscoef.end() - 1 );
  while( rhscoef.size() && rhscoef.back() == 0.0f )
    rhscoef.erase( rhscoef.end() - 1 );
  
  string lhscoefstr = "{", rhscoefstr = "{";
  for( size_t i = 0; i < lhscoef.size(); ++i )
    lhscoefstr += (i ? ", " : "") + to_string(lhscoef[i]);
  lhscoefstr += "}";
  
  for( size_t i = 0; i < rhscoef.size(); ++i )
    rhscoefstr += (i ? ", " : "") + to_string(rhscoef[i]);
  rhscoefstr += "}";
  
  if( lhscoef.size() != rhscoef.size() )
  {
    snprintf( buffer, sizeof(buffer),
              "Number of calibration coefficients LHS (%s) and RHS (%s) do not match%s",
              lhscoefstr.c_str(), rhscoefstr.c_str(),
              ((lhs_model==rhs_model) ? "" : " after converting to be same type") );
    throw runtime_error( buffer );
  }
    
  for( size_t i = 0; i < rhscoef.size(); ++i )
  {
    if( !floats_equiv(lhscoef[i],rhscoef[i]) )
    {
      snprintf( buffer, sizeof(buffer),
                "Calibration coefficient %i of LHS (%1.8E) doesnt match RHS (%1.8E) (note, concerted calib type)",
                static_cast<int>(i), lhscoef[i], rhscoef[i] );
      throw runtime_error( buffer );
    }
  }//for( loop over coefficients )
  
  const size_t nenergies = std::min(lhs.m_channel_energies->size(), rhs.m_channel_energies->size());
  for( size_t i = 0; i < nenergies; ++i )
  {
    const float lhsenergy = lhs.m_channel_energies->at(i);
    const float rhsenergy = rhs.m_channel_energies->at(i);
    const float diff = fabs(lhsenergy - rhsenergy );
    if( diff > 0.00001*std::max(fabs(lhsenergy), fabs(rhsenergy)) && diff > 0.001 )
    {
      snprintf( buffer, sizeof(buffer),
               "Energy of channel %i of LHS (%1.8E) doesnt match RHS (%1.8E)",
               int(i), lhs.m_channel_energies->at(i),
               rhs.m_channel_energies->at(i) );
      throw runtime_error( buffer );
    }
  }//for( loop over channel energies )
  
}//equal_enough( lhs, rhs )
#endif //SpecUtils_ENABLE_EQUALITY_CHECKS

shared_ptr<EnergyCalibration> energy_cal_combine_channels( const EnergyCalibration &orig_cal,
                                                               const size_t ncombine )
{
  if( !orig_cal.valid() )
    return make_shared<EnergyCalibration>();
  
  if( ncombine == 0 )
    throw runtime_error( "energy_cal_combine_channels: ncombine can not be equal to zero." );
  
  if( ncombine == 1 )
    return make_shared<EnergyCalibration>(orig_cal);
  
  const size_t nchannelorig = orig_cal.num_channels();
  
  const bool evenDivide = !(nchannelorig % ncombine);
  const size_t nnewchann = (nchannelorig / ncombine) + (evenDivide ? 0 : 1);
  
  auto newcal = make_shared<EnergyCalibration>();
  
  switch( orig_cal.type() )
  {
    case SpecUtils::EnergyCalType::Polynomial:
    case SpecUtils::EnergyCalType::UnspecifiedUsingDefaultPolynomial:
    {
      auto newcalcoefs = orig_cal.coefficients();
      for( size_t i = 1; i < newcalcoefs.size(); ++i )
      {
        const double newcoef = newcalcoefs[i] * std::pow( double(ncombine), double(i) );
        newcalcoefs[i] = static_cast<float>( newcoef );
      }
      
      newcal->set_polynomial( nnewchann, newcalcoefs, orig_cal.deviation_pairs() );
      break;
    }//case polynomial
      
    case SpecUtils::EnergyCalType::FullRangeFraction:
    {
      if( evenDivide )
      {
        newcal->set_full_range_fraction( nnewchann, orig_cal.coefficients(), orig_cal.deviation_pairs() );
      }else
      {
        //We need to account for the effective extra bins we are adding into the original spectrum
        // \TODO: unchecked as of 20200909
        const auto nextraequiv = ncombine - (nchannelorig % ncombine);
        const float equivupper = orig_cal.energy_for_channel( orig_cal.num_channels() + nextraequiv );
        
        const float new_range = equivupper - orig_cal.lower_energy();
        const float prev_range = orig_cal.upper_energy() - orig_cal.lower_energy();
        
        vector<float> newcoefs = orig_cal.coefficients();
        if( newcoefs.size() > 1 )//should always be true, but JIC
          newcoefs[1] *= (new_range / prev_range);
        newcal->set_full_range_fraction( nnewchann, newcoefs, orig_cal.deviation_pairs() );
      }//if( evenDivide ) / else
      
      break;
    }//case FRF
      
    case SpecUtils::EnergyCalType::LowerChannelEdge:
    {
      vector<float> newbinning( nnewchann+1, 0.0f );
      const shared_ptr<const vector<float>> &old_energies_ptr = orig_cal.channel_energies();
      assert( old_energies_ptr );
      const auto &old_energies = *old_energies_ptr;
      const size_t oldnenergies = old_energies.size();
      
      assert( oldnenergies >= nchannelorig );
      if( oldnenergies < nchannelorig )
      {
        const string msg = "combine_gamma_channels: Unexpectedly found case where channel energies"
        " (size=" + std::to_string(oldnenergies) + ") wasnt as large as gamma"
        " channels (" + std::to_string(nchannelorig) + ")";
#if( PERFORM_DEVELOPER_CHECKS )
        log_developer_error( __func__, msg.c_str() );
#endif
        throw std::runtime_error( msg );
      }//if( oldnenergies < nchannelorig )
      
      for( size_t i = 0; ((i/ncombine) < (nnewchann+1)) && (i < oldnenergies); i += ncombine )
      newbinning[i/ncombine] = old_energies[i];
      
      newbinning[nnewchann] = old_energies.back();
      
      newcal->set_lower_channel_energy( nnewchann, std::move(newbinning) );
      break;
    }//case LowerChannelEdge:
      
    case SpecUtils::EnergyCalType::InvalidEquationType:
      break;
  }//switch( oldcal->type() )
  
  return newcal;
}//energy_cal_combine_channels(...)


std::shared_ptr< const std::vector<float> > polynomial_binning( const vector<float> &coeffs,
                                                                 const size_t nbin,
                                                                 const std::vector<std::pair<float,float>> &dev_pairs )
{
  // \TODO: implement apply_deviation_pair(...) in this function so it can operate on double values
  //        instead of floats to be consistent with other methods
  
  auto answer = make_shared<vector<float>>(nbin, 0.0f);
  const size_t ncoeffs = coeffs.size();
  
  float prev_energy = -std::numeric_limits<float>::infinity();
  for( size_t i = 0; i < nbin; i++ )
  {
    double val = 0.0;
    for( size_t c = 0; c < ncoeffs; ++c )
      val += coeffs[c] * pow( static_cast<double>(i), static_cast<double>(c) );

    const float float_val = static_cast<float>( val );
    if( !std::isfinite(val) || !std::isfinite(float_val) )
      throw std::runtime_error( "Polynomial equation produced a non-finite channel energy"
                                " at channel " + std::to_string(i) );
    answer->operator[](i) = float_val;

    //Note, #apply_deviation_pair will also check for strickly increasing, but _after_ applying
    //  deviation pairs (since there you could have a FRF that is only valid with the dev pairs)
    // \ToDo: could take derivative of coefficients instead and use that to check if negative
    //        or zero derivative anywhere, and see if this is faster than checking every entry.
    // Note the comparison is against the `float` we actually store, not the `double` we computed
    //  it from, so two channels that differ as doubles but collide as floats are caught.
    if( dev_pairs.empty() && (float_val <= prev_energy) )
    {
      string msg = "Invalid polynomial equation {";
      for( size_t c = 0; c < ncoeffs; ++c )
        msg += (c ? ", " : "") + std::to_string(coeffs[c]);
      msg += "} starting at channel " + std::to_string(i);
      throw std::runtime_error( msg );
    }//if( invalid energy calibration )

    prev_energy = float_val;
  }//for( loop over bins, i )

  if( dev_pairs.empty() )
    return answer;

  // `apply_deviation_pair` checks the corrected energies itself, but it has early-return paths
  //  (e.g., an empty spline) that skip those checks - and
  //  the loop above skipped its own check because `dev_pairs` is non-empty.  So re-check here.
  const auto corrected = apply_deviation_pair( *answer, dev_pairs );
  for( size_t i = 0; i < corrected->size(); ++i )
  {
    if( !std::isfinite((*corrected)[i])
        || (i && ((*corrected)[i] <= (*corrected)[i-1])) )
      throw std::runtime_error( "Polynomial equation is invalid after applying deviation pairs"
                                " at channel " + std::to_string(i) );
  }
  return corrected;
}//std::shared_ptr< const std::vector<float> > polynomial_binning( const vector<float> &coefficients, size_t nbin )
  
  
std::shared_ptr< const std::vector<float> > fullrangefraction_binning( const vector<float> &coeffs,
                                                         const size_t nbin,
                                                         const vector<pair<float,float>> &dev_pairs,
                                                        const bool include_upper_energy )
{
  if( nbin == 0 )
    throw std::runtime_error( "fullrangefraction_binning: nbin cannot be zero" );

  // \TODO: implement apply_deviation_pair(...) in this function so it can operate on double values
  //        instead of floats to be consistent with other methods
  const size_t nentries = nbin + (include_upper_energy ? 1 : 0);
  auto answer = make_shared<vector<float>>( nentries, 0.0f );
  const size_t ncoeffs = std::min( coeffs.size(), size_t(4) );
  const float low_e_coef = (coeffs.size() > 4) ? coeffs[4] : 0.0f;
  
  float prev_energy = -std::numeric_limits<float>::infinity();
  for( size_t i = 0; i < nentries; i++ )
  {
    const double x = static_cast<double>(i) / nbin;
    double val = 0.0;
    for( size_t c = 0; c < ncoeffs; ++c )
      val += coeffs[c] * pow(x,static_cast<float>(c) );
    val += low_e_coef / (1.0 + 60.0*x);
    
    const float float_val = static_cast<float>( val );
    if( !std::isfinite(val) || !std::isfinite(float_val) )
      throw std::runtime_error( "FullRangeFraction equation produced a non-finite channel energy"
                                " at channel " + std::to_string(i) );
    answer->operator[](i) = float_val;
    
    //Note, #apply_deviation_pair will also check for strictly increasing, but _after_ applying
    //  deviation pairs (since there you could have a FRF that is only valid with the dev pairs)
    if( dev_pairs.empty() && (float_val <= prev_energy) )
    {
      string msg = "Invalid FullRangeFraction equation {";
      for( size_t c = 0; c < ncoeffs; ++c )
        msg += (c ? ", " : "") + std::to_string(coeffs[c]);
      msg += "} starting at channel " + std::to_string(i);
      throw std::runtime_error( msg );
    }//if( invalid energy calibration )

    prev_energy = float_val;
  }//for( loop over bins, i )
  
  if( dev_pairs.empty() )
    return answer;

  const auto corrected = apply_deviation_pair( *answer, dev_pairs );
  for( size_t i = 0; i < corrected->size(); ++i )
  {
    if( !std::isfinite((*corrected)[i])
        || (i && (*corrected)[i] <= (*corrected)[i-1]) )
      throw std::runtime_error( "FullRangeFraction equation is invalid after applying deviation"
                                " pairs at channel " + std::to_string(i) );
  }
  return corrected;
}//std::shared_ptr< const std::vector<float> > fullrangefraction_binning(...)
  
  
double fullrangefraction_energy( const double bin_number,
                                 const std::vector<float> &coeffs,
                                 const size_t nbin,
                                 const std::vector<CubicSplineNode> &fwd_spline )
{
  if( nbin == 0 )
    throw std::runtime_error( "fullrangefraction_energy: nbin cannot be zero" );

  const double x = bin_number / nbin;
  const size_t ncoeffs = std::min( coeffs.size(), size_t(4) );

  double val = 0.0;
  for( size_t c = 0; c < ncoeffs; ++c )
    val += coeffs[c] * pow( x, static_cast<double>(c) );

  if( coeffs.size() > 4 )
    val += coeffs[4] / (1.0 + 60.0*x);

  return val + deviation_pair_correction( val, fwd_spline );
}//fullrangefraction_energy( spline overload )


double fullrangefraction_energy( const double bin_number,
                                 const std::vector<float> &coeffs,
                                 const size_t nbin,
                                 const std::vector<std::pair<float,float>> &deviation_pairs )
{
  if( nbin == 0 )
    throw std::runtime_error( "fullrangefraction_energy: nbin cannot be zero" );

  if( deviation_pairs.empty() )
  {
    const double x = bin_number / nbin;
    const size_t ncoeffs = std::min( coeffs.size(), size_t(4) );

    double val = 0.0;
    for( size_t c = 0; c < ncoeffs; ++c )
      val += coeffs[c] * pow( x, static_cast<double>(c) );

    if( coeffs.size() > 4 )
      val += coeffs[4] / (1.0 + 60.0*x);

    return val;
  }

  const vector<CubicSplineNode> spline = create_cubic_spline_for_dev_pairs( deviation_pairs );
  return fullrangefraction_energy( bin_number, coeffs, nbin, spline );
}//double fullrangefraction_energy(...)


double polynomial_energy( const double channel_number,
                          const std::vector<float> &coeffs,
                          const std::vector<CubicSplineNode> &fwd_spline )
{
  double val = 0.0;
  for( size_t i = 0; i < coeffs.size(); ++i )
    val += coeffs[i] * pow( static_cast<double>(channel_number), static_cast<double>(i) );
  return val + deviation_pair_correction( val, fwd_spline );
}//polynomial_energy( spline overload )


double polynomial_energy( const double channel_number,
                         const std::vector<float> &coeffs,
                         const std::vector<std::pair<float,float>> &deviation_pairs )
{
  if( deviation_pairs.empty() )
  {
    double val = 0.0;
    for( size_t i = 0; i < coeffs.size(); ++i )
      val += coeffs[i] * pow( static_cast<double>(channel_number), static_cast<double>(i) );
    return val;
  }

  const vector<CubicSplineNode> spline = create_cubic_spline_for_dev_pairs( deviation_pairs );
  return polynomial_energy( channel_number, coeffs, spline );
}//polynomial_energy(...)

  
shared_ptr<const vector<float>> apply_deviation_pair( const vector<float> &binning,
                                      const vector<std::pair<float,float>> &dps )
{
  /* An example for using deviation pairs:
   - Determine offset and gain using the 239 keV and 2614 keV peaks of Th232
   - If the k-40 1460 keV peak is now at 1450 keV, a deviation of 10 keV should be set at 1460 keV
   - Deviation pairs set to zero would be defined for 239 keV and 2614 keV
   */
  
  auto answer = make_shared<vector<float>>( binning );
  if( dps.empty() || binning.empty() )
    return answer;
  
  const vector<CubicSplineNode> spline = create_cubic_spline_for_dev_pairs( dps );
  if( spline.empty() )
    return answer;
  
  vector<float> &ex = *answer;
  
  
  const auto lessThanUB = []( const float energy, const CubicSplineNode &node ) -> bool {
    return energy < node.x;
  };
  
  // Note: if every energy is above the last spline node, `spline_pos` will be `end(spline)`, and
  //  the loop below adds the last node's offset, consistent with #eval_cubic_spline.
  auto spline_pos = std::upper_bound( begin(spline), end(spline), ex[0], lessThanUB );
  
  for( size_t i = 0; i < ex.size(); ++i )
  {
    while( (spline_pos != end(spline)) && (ex[i] > spline_pos->x) )
      ++spline_pos;
    
    if( spline_pos == begin(spline) )
    {
      ex[i] += static_cast<float>( spline_pos->y );
    }else if( spline_pos == end(spline) )
    {
      ex[i] += static_cast<float>( (spline_pos-1)->y );
    }else
    {
      const CubicSplineNode &node = *(spline_pos-1);
      const double h = ex[i] - node.x;
      ex[i] += static_cast<float>( ((node.a*h + node.b)*h + node.c)*h + node.y );
    }
    
    if( !std::isfinite(ex[i]) )
      throw std::runtime_error( "apply_deviation_pair: application of deviation pairs produced"
                                " a non-finite energy at channel " + std::to_string(i) );

    if( i && (ex[i] <= ex[i-1]) )
    {
      if( binning.at(i-1) >= binning.at(i) )
        throw std::runtime_error( "Invalid energy calibration starting at channel "
                                  + std::to_string(i) );
      throw std::runtime_error( "apply_deviation_pair: application of deviation pairs caused"
                                " calbration to become invalid starting at channel "
                                + std::to_string(i) );
    }
  }//for( size_t i = 0; i < ex.size(); ++i )
  
  return answer;
}//std::vector<float> apply_deviation_pair(...)


double deviation_pair_correction( const double energy, const vector<CubicSplineNode> &spline )
{
  if( spline.empty() )
    return 0.0;

  return eval_cubic_spline( energy, spline );
}//deviation_pair_correction( spline overload )


double deviation_pair_correction( const double energy, const std::vector<std::pair<float,float>> &dps )
{
  if( dps.empty() )
    return 0.0;

  const vector<CubicSplineNode> spline = create_cubic_spline_for_dev_pairs( dps );

  return deviation_pair_correction( energy, spline );
}//float deviation_pair_correction(...)

  
double correction_due_to_dev_pairs( const double true_energy,
                                    const vector<CubicSplineNode> &fwd_spline,
                                    const vector<CubicSplineNode> &inv_spline )
{
  if( fwd_spline.empty() )
    return 0.0;

  double answer = eval_cubic_spline( true_energy, inv_spline );
  double check = eval_cubic_spline( true_energy - answer, fwd_spline );
  double diff = answer - check;

  const double tolerance = 0.0001;

  if( fabs(diff) < tolerance )
    return answer;

  // Use averaged fixed-point iteration: a_{n+1} = (a_n + S(E - a_n)) / 2
  // This is much more robust than the direct iteration a_{n+1} = S(E - a_n), which oscillates
  //  and can fail to converge when |S'(E-a)| is close to or greater than 1.
  // The averaged iteration has convergence rate 0.5*|1 - S'(E-a*)|, which is typically much
  //  smaller (e.g., 0.07 vs 0.86 for a typical steep spline).
  const int max_avg_iters = 25;
  int niters = 0;

  while( fabs(diff) > tolerance && niters < max_avg_iters )
  {
    answer = 0.5 * (answer + check);
    check = eval_cubic_spline( true_energy - answer, fwd_spline );
    diff = answer - check;
    ++niters;
  }

  if( fabs(diff) <= tolerance )
    return answer;

  // Averaged iteration did not converge (can happen if S' < -1, giving a fold in the
  //  energy mapping); fall back to bisection.
  double y_min = fwd_spline[0].y, y_max = fwd_spline[0].y;
  for( size_t i = 1; i < fwd_spline.size(); ++i )
  {
    y_min = std::min( y_min, fwd_spline[i].y );
    y_max = std::max( y_max, fwd_spline[i].y );
  }

  const double margin = std::max( (y_max - y_min) * 0.5, 10.0 );
  double a_lo = y_min - margin;
  double a_hi = y_max + margin;

  auto f_scalar = [&]( double a ) -> double {
    return a - eval_cubic_spline( true_energy - a, fwd_spline );
  };

  double f_lo = f_scalar( a_lo );
  double f_hi = f_scalar( a_hi );

  for( int i = 0; i < 10 && f_lo * f_hi > 0.0; ++i )
  {
    const double width = a_hi - a_lo;
    a_lo -= width;
    a_hi += width;
    f_lo = f_scalar( a_lo );
    f_hi = f_scalar( a_hi );
  }

  if( f_lo * f_hi > 0.0 )
  {
#if( PERFORM_DEVELOPER_CHECKS )
    stringstream msg;
    msg << "correction_due_to_dev_pairs( " << true_energy
        << " keV ): Could not bracket the root for bisection, diff=" << diff;
    log_developer_error( __func__, msg.str().c_str() );
#endif
    return answer;
  }

  // Bisection: 60 iterations gives ~1e-18 relative precision
  double a_scalar = 0.5 * (a_lo + a_hi);
  for( int i = 0; i < 60; ++i )
  {
    a_scalar = 0.5 * (a_lo + a_hi);
    const double f_mid = f_scalar( a_scalar );

    if( fabs( f_mid ) < tolerance * 0.01 )
      break;

    if( f_mid * f_lo < 0.0 )
    {
      a_hi = a_scalar;
      f_hi = f_mid;
    }
    else
    {
      a_lo = a_scalar;
      f_lo = f_mid;
    }
  }

  return 0.5 * (a_lo + a_hi);
}//correction_due_to_dev_pairs( spline overload )


double correction_due_to_dev_pairs( const double true_energy,
                                    const std::vector<std::pair<float,float>> &dev_pairs )
{
  if( dev_pairs.empty() )
    return 0.0;

  const vector<CubicSplineNode> fwd_spline = create_cubic_spline_for_dev_pairs( dev_pairs );
  const vector<CubicSplineNode> inv_spline = create_inverse_dev_pairs_cubic_spline( dev_pairs );

  return correction_due_to_dev_pairs( true_energy, fwd_spline, inv_spline );
}//correction_due_to_dev_pairs
  

vector<float> polynomial_coef_to_fullrangefraction( const vector<float> &coeffs,
                                                                const size_t nbin )
{
  float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
  float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f;
  
  if( coeffs.size() > 0 )
    c0 = coeffs[0];
  if( coeffs.size() > 1 )
    c1 = coeffs[1];
  if( coeffs.size() > 2 )
    c2 = coeffs[2];
  if( coeffs.size() > 3 )
    c3 = coeffs[3];
  
  //See refKMZF7EBVUT
  //  a0 = c0 - 0.5f*c1 + 0.25f*c2 + (1.0f/8.0f)*c3;
  //  a1 = nbin*(c1 + c2 + 0.75f*c3);
  //  a2 = nbin*nbin*(c2 + 1.5f*c3);
  //  a3 = nbin*nbin*nbin*c3;
  
  //See ref9CDCULKVGZ, but basically some vendors implementations
  a0 = c0;
  a1 = nbin*c1;
  a2 = nbin*nbin*c2;
  a3 = nbin*nbin*nbin*c3;
  
  
  vector<float> answer;
  answer.push_back( a0 );
  answer.push_back( a1 );
  if( a2 != 0.0f || a3 != 0.0f )
    answer.push_back( a2 );
  if( a3 != 0.0f )
    answer.push_back( a3 );
  
  return answer;
}//vector<float> polynomial_coeef_to_fullrangefraction( const vector<float> &coeffs )

  
std::vector<float> fullrangefraction_coef_to_polynomial( const std::vector<float> &coeffs,
                                                         const size_t nbinint )
{
  if( !nbinint || coeffs.empty() )
    return std::vector<float>();
  
  //nbin needs to be a float, not an integer, or else integer overflow
  //  can happen on 32 bit systems when its cubed.
  const float nbin = static_cast<float>( nbinint );
  const size_t npars = coeffs.size();
  float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
  float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f;
  
  if( npars > 0 )
    a0 = coeffs[0];
  if( npars > 1 )
    a1 = coeffs[1];
  if( npars > 2 )
    a2 = coeffs[2];
  if( npars > 3 )
    a3 = coeffs[3];
  
  //Logic from from "Energy Calibration Conventions and Parameter Conversions"
  //  Dean J. Mitchell, George Lasche and John Mattingly, 6418 / MS-0791
  //The below "- (0.5f*a1/nbin)" should actually be "+ (0.5f*a1/nbin)"
  //  according to the paper above, I changed it to compensate for the
  //  similar hack in polynomial_coef_to_fullrangefraction.
  //  c0 = a0 + (0.5f*a1/nbin) + 0.25f*a2/(nbin*nbin) - (a3/(8.0f*nbin*nbin*nbin));
  //  c1 = (a1/nbin) - (a2/(nbin*nbin)) + 0.75f*(a3/(nbin*nbin*nbin));
  //  c2 = (a2/(nbin*nbin)) - 1.5f*(a3/(nbin*nbin*nbin));
  //  c3 = a3/(nbin*nbin*nbin);
  
  //See notes in polynomial_coef_to_fullrangefraction(...) for justification
  //  of using the below, instead of the above.
  c0 = a0;
  c1 = a1 / nbin;
  c2 = a2 / (nbin*nbin);
  c3 = a3 / (nbin*nbin*nbin);
  
  vector<float> answer;
  if( c0!=0.0f || c1!=0.0f || c2!=0.0f || c3!=0.0f )
  {
    answer.push_back( c0 );
    if( c1!=0.0f || c2!=0.0f || c3!=0.0f )
    {
      answer.push_back( c1 );
      if( c2 != 0.0f || c3!=0.0f )
      {
        answer.push_back( c2 );
        if( c3!=0.0f )
          answer.push_back( c3 );
      }
    }//if( p1!=0.0 || p2!=0.0 )
  }//if( p0!=0.0 || p1!=0.0 || p2!=0.0 )
  
  return answer;
}//std::vector<float> fullrangefraction_coef_to_polynomial( const std::vector<float> &coeffs, const size_t nbin )
  

vector<float> mid_channel_polynomial_to_fullrangeFraction( const vector<float> &coeffs, const size_t nbini )
{
  const float nbin = static_cast<float>( nbini );
  float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
  float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f;
  
  if( coeffs.size() > 0 )
    c0 = coeffs[0];
  if( coeffs.size() > 1 )
    c1 = coeffs[1];
  if( coeffs.size() > 2 )
    c2 = coeffs[2];
  if( coeffs.size() > 3 )
    c3 = coeffs[3];
  
  //Logic from from "Energy Calibration Conventions and Parameter Conversions"
  //  Dean J. Mitchell, George Lasche and John Mattingly, 6418 / MS-0791
  //The below "- 0.5f*c1" should actually be "+ 0.5f*c1" according to the
  //  paper above, but to agree with PeakEasy I changed this.
  a0 = c0 - 0.5f*c1 + 0.25f*c2 + (1.0f/8.0f)*c3;
  a1 = nbin*(c1 + c2 + 0.75f*c3);
  a2 = nbin*nbin*(c2 + 1.5f*c3);
  a3 = nbin*nbin*nbin*c3;
  
  vector<float> answer;
  answer.push_back( a0 );
  answer.push_back( a1 );
  if( a2 != 0.0f || a3 != 0.0f )
    answer.push_back( a2 );
  if( a3 != 0.0f )
    answer.push_back( a3 );
  
  return answer;
}//mid_channel_polynomial_to_fullrangeFraction()

  
bool calibration_is_valid( const EnergyCalType type,
                           const std::vector<float> &ineqn,
                           const std::vector< std::pair<float,float> > &devpairs,
                           size_t nbin )
{
  //ToDo: also check that the energy range is halfway reasonable...
  //ToDo: its pretty easy to check polynomial algebraicly...
  
#if( PERFORM_DEVELOPER_CHECKS )
  auto double_check_binning = [ineqn,devpairs]( shared_ptr<const vector<float>> binning ){
    for( size_t i = 1; i < binning->size(); ++i )
    {
      if( (*binning)[i] <= (*binning)[i-1] )
      {
        char buffer[512];
        snprintf( buffer, sizeof(buffer),
                 "Energy of bin %i is lower or equal to the one before it",
                 int(i) );
        stringstream msg;
        msg << "Energy of bin " << i << " is lower or equal to the one before it"
        << " for coefficients {";
        for( size_t j = 0; j < ineqn.size(); ++j )
          msg << (j ? ", " : "") << ineqn[j];
        msg << "} and deviation pairs {";
        
        for( size_t j = 0; j < devpairs.size(); ++j )
          msg << (j ? ", {" : "{") << devpairs[j].first << ", " << devpairs[j].second << "}";
        msg << "}";
        
        log_developer_error( __func__, msg.str().c_str() );
      }
    }//for( size_t i = 1; i < binning->size(); ++i )
  }; //double_check_binning lamda
#endif

  for( const float &val : ineqn )
  {
    if( IsInf(val) || IsNan(val) )
      return false;
  }
  
  
  switch( type )
  {
    case EnergyCalType::Polynomial:
    case EnergyCalType::UnspecifiedUsingDefaultPolynomial:
    {
      // \TODO: Go through every channel or use derivatives if deviation pairs not available.
      const double nearend   = polynomial_energy( double(nbin-2), ineqn, devpairs );
      const double end       = polynomial_energy( double(nbin-1), ineqn, devpairs );
      const double begin     = polynomial_energy( 0.0,      ineqn, devpairs );
      const double nearbegin = polynomial_energy( 1.0,      ineqn, devpairs );
      
      const bool valid = !( (nearend >= end) || (begin >= nearbegin) );
      
#if( PERFORM_DEVELOPER_CHECKS )
      if( valid )
      {
        try
        {
          auto binning = polynomial_binning( ineqn, nbin, devpairs );
          double_check_binning( binning );
        }catch( std::exception &e )
        {
          log_developer_error( __func__, ("Couldnt enumerate polynomial binning for calibration"
                                          " thought to be valid: " + std::string(e.what())).c_str() );
        }
      }//if( valid )
#endif

      return valid;
    }//case polynomial
      
    case EnergyCalType::FullRangeFraction:
    {
      // \TODO: Go through every channel or use derivatives if deviation pairs not available.
      const double nearend   = fullrangefraction_energy( double(nbin-2), ineqn, nbin, devpairs );
      const double end       = fullrangefraction_energy( double(nbin-1), ineqn, nbin, devpairs );
      const double begin     = fullrangefraction_energy( 0.0,      ineqn, nbin, devpairs );
      const double nearbegin = fullrangefraction_energy( 1.0,      ineqn, nbin, devpairs );
      
      const bool valid = !( (nearend >= end) || (begin >= nearbegin) );
      
#if( PERFORM_DEVELOPER_CHECKS )
      if( valid )
      {
        try
        {
          auto binning = fullrangefraction_binning( ineqn, nbin, devpairs );
          double_check_binning( binning );
        }catch( std::exception &e )
        {
          log_developer_error( __func__, ("Couldnt enumerate FRF binning for calibration"
                               " thought to be valid: " + std::string(e.what())).c_str() );
        }
      }//if( valid )
#endif
      return valid;
    }//case EnergyCalType::FullRangeFraction:
      
    case EnergyCalType::LowerChannelEdge:
    {
      for( size_t i = 1; i < ineqn.size(); ++i )
        if( ineqn[i-1] > ineqn[i] )
          return false;
      return (!ineqn.empty() && (ineqn.size()>=nbin));
    }//case EnergyCalType::LowerChannelEdge:
      
    case EnergyCalType::InvalidEquationType:
      break;
  }//switch( type )
  
  return false;
}//checkFullRangeFractionCoeffsValid

  
  
std::vector<float> polynomial_cal_remove_first_channels( const int nchannel,
                                                          const std::vector<float> &a )
{
  const float n = static_cast<float>( nchannel );  //to avoid integer overflow
  std::vector<float> answer( a.size() );
  
  if( a.size() == 2 )
  {
    answer[0] = a[0] + n*a[1];
    answer[1] = a[1];
  }else if( a.size() == 3 )
  {
    answer[0] = a[0] + n*a[1] + n*n*a[2];
    answer[1] = a[1] + 2.0f*n*a[2];
    answer[2] = a[2];
  }else if( a.size() == 4 )
  {
    answer[0] = n*n*n*a[3] + n*n*a[2] + n*a[1] + a[0];
    answer[1] = 3.0f*n*n*a[3] + 2.0f*n*a[2] + a[1];
    answer[2] = 3.0f*n*a[3] + a[2];
    answer[3] = a[3];
  }else if( a.size() == 5 )
  {
    answer[0] = n*n*n*n*a[4] + n*n*n*a[3] + n*n*a[2] + n*a[1] + a[0];
    answer[1] = 4.0f*n*n*n*a[4] + 3.0f*n*n*a[3] + 2.0f*n*a[2] + a[1];
    answer[2] = 6.0f*n*n*a[4] + 3.0f*n*a[3] + a[2];
    answer[3] = 4.0f*n*a[4] + a[3];
    answer[4] = a[4];
  }else if( a.size() >= 6 )
  {
    //Ignore anything past the 6th coefficient (its questionalble if we even
    //  need to go up this high).
    /*
     //Sage code to solve for the coefficients.
     %var S, x, n, a0, a1, a2, a3, a4, a5, b0, b1, b2, b3, b4, b5
     S = b0 + b1*(x-n) + b2*(x-n)^2 + b3*(x-n)^3 + b4*(x-n)^4 + b5*(x-n)^5
     
     r5 = (a5 == S.expand().coefficients(x)[5][0]).solve(b5)
     r4 = (a4 == S.expand().coefficients(x)[4][0]).subs_expr(r5[0]).solve(b4)
     r3 = (a3 == S.expand().coefficients(x)[3][0]).subs_expr(r4[0],r5[0]).solve(b3)
     r2 = (a2 == S.expand().coefficients(x)[2][0]).subs_expr(r3[0],r4[0],r5[0]).solve(b2)
     r1 = (a1 == S.expand().coefficients(x)[1][0]).subs_expr(r2[0],r3[0],r4[0],r5[0]).solve(b1)
     r0 = (a0 == S.expand().coefficients(x)[0][0]).subs_expr(r1[0],r2[0],r3[0],r4[0],r5[0]).solve(b0)
     */
    answer.resize( 6, 0.0f );
    answer[0] = pow(n,5.0f)*a[5] + pow(n,4.0f)*a[4] + pow(n,3.0f)*a[3] + pow(n,2.0f)*a[2] + n*a[1] + a[0];
    answer[1] = 5*pow(n,4.0f)*a[5] + 4*pow(n,3.0f)*a[4] + 3*pow(n,2.0f)*a[3] + 2.0f*n*a[2] + a[1];
    answer[2] = 10*pow(n,3.0f)*a[5] + 6*pow(n,2.0f)*a[4] + 3*n*a[3] + a[2];
    answer[3] = 10*pow(n,2.0f)*a[5] + 4*n*a[4] + a[3];
    answer[4] = 5*n*a[5] + a[4];
    answer[5] = a[5];
  }
  
  return answer;
}//polynomial_cal_remove_first_channels(...)

  
  
  
  
double find_fullrangefraction_channel( const double energy,
                                       const std::vector<float> &coeffs,
                                       const size_t nbin,
                                       const std::vector<CubicSplineNode> &fwd_spline,
                                       const std::vector<CubicSplineNode> &inv_spline,
                                       const double accuracy )
{
  size_t ncoefs = 0; //Will be the index+1 of last non-zero coefficient
  for( size_t i = 0; i < coeffs.size(); ++i )
    if( fabs(coeffs[i]) > std::numeric_limits<float>::min() )
      ncoefs = i+1;

  if( nbin < 2 )
    throw runtime_error( "find_fullrangefraction_channel: must have at least 2 channels" );

  if( ncoefs < 2 )
    throw runtime_error( "find_fullrangefraction_channel: must pass in at least two coefficients" );

  if( ncoefs < 4 && fwd_spline.empty() )
  {
    if( ncoefs == 2 )
    {
      //  energy =  coeffs[0] + coeffs[1]*(bin/nbins)
      return nbin * (energy - coeffs[0]) / coeffs[1];
    }//if( coeffs.size() == 2 )

    //Note purposeful use of double precision
    const double a = static_cast<double>(coeffs[0]) - static_cast<double>(energy);
    const double b = coeffs[1];
    const double c = coeffs[2];

    //energy = coeffs[0] + coeffs[1]*(bin/nbin) + coeffs[2]*(bin/nbin)*(bin/nbin)
    //--> 0 = a + b*(bin/nbin) + c*(bin/nbin)*(bin/nbin)
    //roots at (-b +- sqrt(b*b-4*a*c))/(2c)

    const double sqrtarg = b*b - 4.0*a*c;

    if( sqrtarg >= 0.0 )
    {
      const double root_1 = (-b + sqrt(sqrtarg))/(2.0f*c);
      const double root_2 = (-b - sqrt(sqrtarg))/(2.0f*c);

      // Check of one of the answers is in the expected range; the roots are full-range fractions,
      //  so channels [0, nbin+1] correspond to [0, (nbin+1)/nbin].
      const double max_frac = static_cast<double>(nbin + 1) / static_cast<double>(nbin);
      const bool root_1_valid = (root_1 >= 0.0 && root_1 <= max_frac);
      const bool root_2_valid = (root_2 >= 0.0 && root_2 <= max_frac);

      // Preffer to return the answer within the defined bin range if only one of them is
      if( root_1_valid != root_2_valid )
        return nbin * (root_1_valid ? root_1 : root_2);

      // If both answers are positive, or both negative, return the one with smaller absolute value
      if( (root_1 >= 0.0 && root_2 >= 0.0) || (root_1 <= 0.0 && root_2 <= 0.0) )
        return nbin * ((fabs(root_1) < fabs(root_2)) ? root_1 : root_2);

      const double linanswer = (energy - coeffs[0]) / coeffs[1];
      const double d1 = fabs(root_1 - linanswer);
      const double d2 = fabs(root_2 - linanswer);
      return nbin * ((d1 < d2) ? root_1 : root_2);
    }//if( sqrtarg >= 0.0f )
  }//if( ncoefs < 4 && fwd_spline.empty() )

  if( accuracy <= 0.0 )
    throw runtime_error( "find_fullrangefraction_channel: accuracy must be greater than zero" );

  // Check if the energy is outside the valid range (channel 0 to channel nbin).
  // For FRF with a 5th coefficient (C_4/(1+60*x)), the energy function has a singularity
  // at x = -1/60 (channel ≈ -nbin/60), so the binary search cannot safely extend to
  // negative channels. Instead, extrapolate linearly for out-of-range energies.
  const double e_at_0 = fullrangefraction_energy( 0.0, coeffs, nbin, fwd_spline );
  const double e_at_nbin = fullrangefraction_energy( static_cast<double>(nbin), coeffs, nbin, fwd_spline );
  const double e_min = std::min( e_at_0, e_at_nbin );
  const double e_max = std::max( e_at_0, e_at_nbin );

  if( energy < e_min )
  {
    const double gain = static_cast<double>(coeffs[1]) / nbin;
    return (energy - e_at_0) / gain;
  }

  if( energy > e_max )
  {
    const double gain = static_cast<double>(coeffs[1]) / nbin;
    return static_cast<double>(nbin) + (energy - e_at_nbin) / gain;
  }

  const size_t max_iterations = 1000;
  size_t iteration = 0;

  double lowbin = 0.0;
  double highbin = static_cast<double>( nbin );
  double testenergy = fullrangefraction_energy( highbin, coeffs, nbin, fwd_spline );
  while( (testenergy < energy) && (iteration < max_iterations) )
  {
    highbin += std::max( 0.125*nbin, 2.0 );
    testenergy = fullrangefraction_energy( highbin, coeffs, nbin, fwd_spline );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_fullrangefraction_channel: failed to find channel high-enough" );

  testenergy = fullrangefraction_energy( lowbin, coeffs, nbin, fwd_spline );
  while( (testenergy > energy) && (iteration < max_iterations) )
  {
    lowbin -= std::max( 0.125*nbin, 2.0 );
    testenergy = fullrangefraction_energy( lowbin, coeffs, nbin, fwd_spline );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_fullrangefraction_channel: failed to find channel low-enough" );

  double bin = lowbin + ((highbin - lowbin) / 2.0);
  testenergy = fullrangefraction_energy( bin, coeffs, nbin, fwd_spline );
  double dx = fabs( testenergy - energy );

  while( (dx > accuracy) && (iteration < max_iterations) )
  {
    if( highbin == lowbin )
    {
#if( PERFORM_DEVELOPER_CHECKS )
      log_developer_error( __func__, "Possible error in find_fullrangefraction_channel... check out" );
#endif
      throw runtime_error( "find_fullrangefraction_channel(...): error finding bin coorespongin to"
                           " desired energy (this shouldnt happen)" );
    }

    if( testenergy == energy )
      return bin;
    if( testenergy > energy )
      highbin = bin;
    else
      lowbin = bin;

    bin = lowbin + ((highbin - lowbin) / 2.0);
    testenergy = fullrangefraction_energy( bin, coeffs, nbin, fwd_spline );
    dx = fabs( testenergy - energy );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_fullrangefraction_channel: failed to converge" );

  return bin;
}//find_fullrangefraction_channel( spline overload )


double find_fullrangefraction_channel( const double energy,
                                       const std::vector<float> &coeffs,
                                       const size_t nbin,
                                       const std::vector<std::pair<float,float>> &devpair,
                                       const double accuracy )
{
  if( devpair.empty() )
  {
    const vector<CubicSplineNode> empty_spline;
    return find_fullrangefraction_channel( energy, coeffs, nbin, empty_spline, empty_spline, accuracy );
  }

  const vector<CubicSplineNode> fwd_spline = create_cubic_spline_for_dev_pairs( devpair );
  const vector<CubicSplineNode> inv_spline = create_inverse_dev_pairs_cubic_spline( devpair );
  return find_fullrangefraction_channel( energy, coeffs, nbin, fwd_spline, inv_spline, accuracy );
}//double find_fullrangefraction_channel(...)
  

double find_polynomial_channel( const double energy,
                                const vector<float> &coeffs,
                                const size_t nchannel,
                                const vector<CubicSplineNode> &fwd_spline,
                                const vector<CubicSplineNode> &inv_spline,
                                const double accuracy )
{
  size_t ncoefs = 0; //Will be the index+1 of last non-zero coefficient
  for( size_t i = 0; i < coeffs.size(); ++i )
    if( fabs(coeffs[i]) > std::numeric_limits<float>::min() )
      ncoefs = i+1;

  assert( coeffs.size() >= ncoefs );

  if( ncoefs < 2 )
    throw std::runtime_error( "find_polynomial_channel: must pass in at least two coefficients" );

  if( ncoefs < 4 )
  {
    double polyenergy = energy;
    if( !fwd_spline.empty() )
      polyenergy -= correction_due_to_dev_pairs( energy, fwd_spline, inv_spline );

    if( ncoefs == 2 )
    {
      //  energy =  coeffs[0] + coeffs[1]*channel
      return ((polyenergy - coeffs[0]) / coeffs[1]);
    }//if( coeffs.size() == 2 )

    //Note purposeful use of double precision
    const double a = static_cast<double>(coeffs[0]) - static_cast<double>(polyenergy);
    const double b = coeffs[1];
    const double c = coeffs[2];

    //polyenergy = coeffs[0] + coeffs[1]*bin + coeffs[2]*bin*bin
    //--> 0 = a + b*bin + c*bin*bin
    //roots at (-b +- sqrt(b*b-4*a*c))/(2c)

    const double sqrtarg = b*b - 4.0*a*c;

    if( sqrtarg >= 0.0 )
    {
      const double root_1 = (-b + sqrt(sqrtarg))/(2.0f*c);
      const double root_2 = (-b - sqrt(sqrtarg))/(2.0f*c);

      // Check of one of the answers is in the expected range.
      const bool root_1_valid = (root_1 >= 0.0 && root_1 <= static_cast<double>(nchannel + 1));
      const bool root_2_valid = (root_2 >= 0.0 && root_2 <= static_cast<double>(nchannel + 1));

      // Preffer to return the answer within the defined bin range if only one of them is
      if( root_1_valid != root_2_valid )
        return ( root_1_valid ? root_1 : root_2 );

      // If both answers are positive, or both negative, return the one with smaller absolute value
      if( (root_1 >= 0.0 && root_2 >= 0.0) || (root_1 <= 0.0 && root_2 <= 0.0) )
        return ( (fabs(root_1) < fabs(root_2)) ? root_1 : root_2 );

      // If one answer is positive, and one negative, return the one closest to what the linearly
      //  truncated equation would give.
      const double linanswer = ((polyenergy - coeffs[0]) / coeffs[1]);

      const double d1 = fabs(root_1 - linanswer);
      const double d2 = fabs(root_2 - linanswer);
      return ( (d1 < d2) ? root_1 : root_2 );
    }//if( sqrtarg >= 0.0f )
  }//if( ncoefs < 4 )

  if( nchannel < 2 )
    throw runtime_error( "find_polynomial_channel: accuracy must be greater than zero" );

  if( accuracy <= 0.0 )
    throw runtime_error( "find_polynomial_channel: accuracy must be greater than zero" );

  const size_t max_iterations = 1000;
  size_t iteration = 0;

  double lowbin = 0.0;
  double highbin = nchannel;
  double testenergy = polynomial_energy( highbin, coeffs, fwd_spline );
  while( (testenergy < energy) && (iteration < max_iterations) )
  {
    highbin += std::max( 0.125*nchannel, 2.0 );
    testenergy = polynomial_energy( highbin, coeffs, fwd_spline );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_polynomial_channel: failed to find channel high-enough" );

  iteration = 0;
  testenergy = polynomial_energy( lowbin, coeffs, fwd_spline );
  while( testenergy > energy && (iteration < max_iterations) )
  {
    lowbin -= std::max( 0.125*nchannel, 2.0 );
    testenergy = polynomial_energy( lowbin, coeffs, fwd_spline );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_polynomial_channel: failed to find channel low-enough" );

  double bin = lowbin + ((highbin - lowbin) / 2.0);
  testenergy = polynomial_energy( bin, coeffs, fwd_spline );
  double dx = fabs( testenergy - energy );

  iteration = 0;
  while( (dx > accuracy) && (iteration < max_iterations) )
  {
    if( highbin == lowbin )
    {
#if( PERFORM_DEVELOPER_CHECKS )
      log_developer_error( __func__, "Possible error in find_polynomial_channel... check out" );
#endif
      throw runtime_error( "find_polynomial_channel(...): error finding bin coorespongin to"
                          " desired energy (this shouldnt happen)" );
    }

    if( testenergy == energy )
      return bin;
    if( testenergy > energy )
      highbin = bin;
    else
      lowbin = bin;

    bin = lowbin + ((highbin - lowbin) / 2.0);
    testenergy = polynomial_energy( bin, coeffs, fwd_spline );
    dx = fabs( testenergy - energy );
    ++iteration;
  }

  if( iteration >= max_iterations )
    throw runtime_error( "find_polynomial_channel: failed to converge" );

  return bin;
}//find_polynomial_channel( spline overload )


double find_polynomial_channel( const double energy, const vector<float> &coeffs,
                                const size_t nchannel,
                                const vector<pair<float,float>> &devpair,
                                const double accuracy )
{
  if( devpair.empty() )
  {
    const vector<CubicSplineNode> empty_spline;
    return find_polynomial_channel( energy, coeffs, nchannel, empty_spline, empty_spline, accuracy );
  }

  const vector<CubicSplineNode> fwd_spline = create_cubic_spline_for_dev_pairs( devpair );
  const vector<CubicSplineNode> inv_spline = create_inverse_dev_pairs_cubic_spline( devpair );
  return find_polynomial_channel( energy, coeffs, nchannel, fwd_spline, inv_spline, accuracy );
}//find_polynomial_channel
  
  
void rebin_by_lower_edge( const std::vector<float> &original_energies,
                           const std::vector<float> &original_counts,
                           const std::vector<float> &new_energies,
                           std::vector<float> &resulting_counts )
{
  const size_t num_orig_counts = original_counts.size();
  const size_t num_orig_energies = original_energies.size();
  
  if( std::min( num_orig_energies, num_orig_counts ) < 4 )
    throw runtime_error( "rebin_by_lower_edge: input must have more than 3 bins" );
  
  if( new_energies.size() < 4 )
    throw runtime_error( "rebin_by_lower_edge: output energy must have more than 3 bins" );
  
  if( (num_orig_energies < num_orig_counts) || (num_orig_energies > (num_orig_counts + 1)) )
  {
    throw runtime_error( "rebin_by_lower_edge: input energies and gamma counts"
                        " have mismatched number of channels; " + std::to_string(num_orig_energies)
                        + " energies, vs " + std::to_string(num_orig_counts) + " channels." );
  }
  
  const bool has_upper = (num_orig_energies > num_orig_counts);
  const size_t new_nbin = new_energies.size() - (has_upper ? 1 : 0);
  
  if( new_nbin < 4 )
    throw runtime_error( "rebin_by_lower_edge: output have more than 3 bins" );
  
  // We write the output as we read the input, so if they are the same vector, use a temporary.
  if( &resulting_counts == &original_counts )
  {
    vector<float> answer;
    rebin_by_lower_edge( original_energies, original_counts, new_energies, answer );
    resulting_counts.swap( answer );
    return;
  }//if( output aliases input )
  
  // Upper edge of the last original channel; extrapolated if not explicitly given.
  const size_t last_orig = num_orig_counts - 1;
  const double old_right = has_upper
                   ? static_cast<double>( original_energies[num_orig_counts] )
                   : (2.0*original_energies[last_orig] - original_energies[last_orig - 1]);
  
  // Counts are taken as uniform in energy across each original channel.  The first new channel is
  //  treated as extending down to -inf, and the last new channel up to +inf, so counts outside the
  //  new energy range land in the end channels and the total is conserved.  We sweep the original
  //  channels once, accumulating the current new channel in double, and write it out once we pass
  //  its upper edge.  An original channel straddling new edges is split by overlap, with its last
  //  piece getting the remainder, so each channel's counts are conserved exactly.
  resulting_counts.resize( new_nbin );
  
  const size_t last_new_index = new_nbin - 1;
  size_t new_index = 0;
  double new_upper = new_energies[1];
  double new_sum = 0.0;
  
  // Writes out the current new channel, and moves to the next one; the last new channel has no
  //  upper limit.
  const auto next_new_channel = [&](){
    resulting_counts[new_index] = static_cast<float>( new_sum );
    new_sum = 0.0;
    ++new_index;
    new_upper = (new_index < last_new_index)
                ? static_cast<double>( new_energies[new_index + 1] )
                : std::numeric_limits<double>::infinity();
  };
  
  double lower = original_energies[0];
  for( size_t i = 0; i < num_orig_counts; ++i )
  {
    const double upper = ((i + 1) < num_orig_energies)
                         ? static_cast<double>( original_energies[i + 1] )
                         : old_right;
    const double counts = original_counts[i];
    
    while( (new_index < last_new_index) && (lower >= new_upper) )
      next_new_channel();
    
    if( upper <= new_upper )
    {
      // Entire channel is in the current new channel (also catches zero-width channels)
      new_sum += counts;
    }else
    {
      const double density = counts / (upper - lower);
      double x = lower, remaining = counts;
      while( (new_index < last_new_index) && (upper > new_upper) )
      {
        const double piece = density * (new_upper - x);
        new_sum += piece;
        remaining -= piece;
        x = new_upper;
        next_new_channel();
      }
      
      new_sum += remaining;
    }//if( channel fully in current new channel ) / else
    
    lower = upper;
  }//for( size_t i = 0; i < num_orig_counts; ++i )
  
  resulting_counts[new_index] = static_cast<float>( new_sum );
  for( ++new_index; new_index < new_nbin; ++new_index )
    resulting_counts[new_index] = 0.0f;
  
#if( PERFORM_DEVELOPER_CHECKS )
  double oldsum = 0.0, newsum = 0.0;
  for( const float f : original_counts )
    oldsum += f;
  for( const float f : resulting_counts )
    newsum += f;
  
  if( (fabs(oldsum - newsum) > (num_orig_counts*0.1/16384.0)) && (fabs(oldsum - newsum) > 1.0E-7*oldsum) )
  {
    static std::mutex m;
    
    {
      std::lock_guard<std::mutex> loc(m);
      ofstream output( "rebin_by_lower_edge_error.txt", ios::app );
      output << "oldsum=" << oldsum << ", newsum=" << newsum << endl;
      output << "  std::vector<float> original_energies{" << std::setprecision(9);
      for( size_t i = 0; i < original_energies.size(); ++i )
        output << (i?", ":"") << original_energies[i];
      output << "};" << endl;
      
      output << "  std::vector<float> original_counts{" << std::setprecision(9);
      for( size_t i = 0; i < original_counts.size(); ++i )
        output << (i?", ":"") << original_counts[i];
      output << "};" << endl;
      
      output << "  std::vector<float> new_energies{" << std::setprecision(9);
      for( size_t i = 0; i < new_energies.size(); ++i )
        output << (i?", ":"") << new_energies[i];
      output << "};" << endl << endl;
      
      output << "  std::vector<float> new_counts{" << std::setprecision(9);
      for( size_t i = 0; i < resulting_counts.size(); ++i )
        output << (i?", ":"") << resulting_counts[i];
      output << "};" << endl << endl << endl;
    }
    
    
    char buffer[1024];
    snprintf( buffer, sizeof(buffer),
             "rebin_by_lower_edge gives %1.8E vs pre rebin of %1.8E, an unacceptable error.\n",
             newsum, oldsum );
    log_developer_error( __func__, buffer );
  }
#endif
}//void rebin_by_lower_edge(...)

  
shared_ptr<EnergyCalibration> energy_cal_from_CALp_file( std::istream &input,
                                                          const size_t num_channels,
                                                          std::string &det_name )
{
  if( !input )
    return nullptr;
  
  const std::streampos start_pos = input.tellg();
  
  if( num_channels < 2 )
    return nullptr;
  
  try
  {
    string line;
    while( SpecUtils::safe_get_line( input, line, 2*1024 ) && line.empty() )
    {
      // get rid of blank leading lines
    }
    
    if( !SpecUtils::icontains(line, "CALp File") || !input )
      throw runtime_error( "First line doesnt contain CALp" );
    
    string name;
    vector<float> exact_energies;
    vector<pair<float,float>> deviation_pairs;
    // Note that Full Range Fraction is an InterSpec specific extension
    vector<float> poly_coefs( 6, 0.0f ), frf_coefs( 5, 0.0f );
    
    // Reads a number, that may have a note after it, but no other text directly attached to it; e.g., only the "3" of "3,05"
    //  would be used otherwise.
    const auto parse_number = []( const char * const data, const size_t len, float &value ) -> bool {
      string word( data, len );
      SpecUtils::trim( word );
      word = word.substr( 0, word.find_first_of( " \t" ) );
      
      vector<float> values;
      if( !SpecUtils::split_to_floats( word, values ) || (values.size() != 1) )
        return false;
      
      // Parsing as a double gives the closest float, which parsing as a float doesnt always do.
      double number = 0.0;
      if( !SpecUtils::parse_double( word.c_str(), word.size(), number ) )
        return false;
      value = static_cast<float>( number );
      return true;
    };//parse_number lambda
    
    // What the lines with information we use start with.
    const char * const labels[] = { "Offset", "Gain", "2nd Order", "3rd Order", "4th Order", "5th Order",
      "FRF Offset", "FRF Gain", "FRF 2nd Order", "FRF 3rd Order", "FRF 4th Order",
      "Deviation Pairs", "Exact Energies", "Detector Name"
    };
    
    bool found_label = false;
    const string first_line = SpecUtils::trim_copy( line );
    
    while( SpecUtils::safe_get_line( input, line, 2*1024 ) )
    {
      SpecUtils::trim( line );
      
      if( SpecUtils::istarts_with( line, "#END") )
        break;
      
      // Dont mix this calibration with the next one in the file.
      if( found_label && ((line == first_line) || SpecUtils::icontains( line, "CALp File Ver" )) )
        throw runtime_error( "The #END line is missing before the next calibration" );
      
      if( line.empty() || line[0] == '#' )
        continue;
      
      const bool is_label = std::any_of( begin(labels), end(labels), [&line]( const char * const label ){
        return SpecUtils::starts_with( line, label );
      } );
      found_label |= is_label;
      
      const size_t semi_pos = line.find( ':' );
      if( semi_pos == string::npos )
      {
        // Notes are skipped, but dont silently leave out part of the calibration; e.g., if the ':' is missing, or there are
        //  more deviation pairs than the file says.
        vector<float> numbers;
        if( is_label || SpecUtils::split_to_floats( line, numbers ) )
          throw runtime_error( "Invalid line '" + line + "'" );
        continue;
      }//if( semi_pos == string::npos )
      
      const char *data_start = line.c_str() + semi_pos + 1;
      const size_t data_len = line.length() - semi_pos - 1;
      
      if( SpecUtils::starts_with( line, "Offset") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[0] ) )
          throw runtime_error( "Invalid offset" );
      }else if( SpecUtils::starts_with( line, "Gain") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[1] ) )
          throw runtime_error( "Invalid gain" );
      }else if( SpecUtils::starts_with( line, "2nd Order") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[2] ) )
          throw runtime_error( "Invalid 2nd Order" );
      }else if( SpecUtils::starts_with( line, "3rd Order") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[3] ) )
          throw runtime_error( "Invalid 3rd Order" );
      }else if( SpecUtils::starts_with( line, "4th Order") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[4] ) )
          throw runtime_error( "Invalid 4th Order" );
      }else if( SpecUtils::starts_with( line, "5th Order") )
      {
        if( !parse_number( data_start, data_len, poly_coefs[5] ) )
          throw runtime_error( "Invalid 5th Order" );
      }else if( SpecUtils::starts_with( line, "FRF Offset") )
      {
        if( !parse_number( data_start, data_len, frf_coefs[0] ) )
          throw runtime_error( "Invalid FRF Offset" );
      }else if( SpecUtils::starts_with( line, "FRF Gain") )
      {
        if( !parse_number( data_start, data_len, frf_coefs[1] ) )
          throw runtime_error( "Invalid FRF Gain" );
      }else if( SpecUtils::starts_with( line, "FRF 2nd Order") )
      {
        if( !parse_number( data_start, data_len, frf_coefs[2] ) )
          throw runtime_error( "Invalid FRF 2nd Order" );
      }else if( SpecUtils::starts_with( line, "FRF 3rd Order") )
      {
        if( !parse_number( data_start, data_len, frf_coefs[3] ) )
          throw runtime_error( "Invalid FRF 3rd Order" );
      }else if( SpecUtils::starts_with( line, "FRF 4th Order") )
      {
        if( !parse_number( data_start, data_len, frf_coefs[4] ) )
          throw runtime_error( "Invalid FRF 4th Order" );
      }else if( SpecUtils::starts_with( line, "Deviation Pairs") )
      {
        int num_pairs = 0;
        if( !SpecUtils::parse_int( data_start, data_len, num_pairs ) )
          throw runtime_error( "Invalid number deviation pairs" );
        
        for( ; num_pairs > 0; --num_pairs )
        {
          if( !SpecUtils::safe_get_line(input, line, 2*1024) )
            throw runtime_error( "Not as many exact energies as specified" );
          
          SpecUtils::trim( line );
          
          vector<float> pair;
          SpecUtils::split_to_floats( line, pair ); //not bothering to check returned true
          if( pair.size() != 2 )
            throw runtime_error( "Deviation pair line didnt have exactly 2 floats" );
          
          deviation_pairs.push_back( {pair[0], pair[1]} );
        }//for( ; num_pairs > 0; --num_pairs )
      }else if( SpecUtils::starts_with( line, "Exact Energies") )
      {
        int num_energies = 0;
        if( !SpecUtils::parse_int( data_start, data_len, num_energies ) )
          throw runtime_error( "Invalid number exact energies" );
        
        if( num_energies < static_cast<int>(num_channels) )
          throw runtime_error( "Not enough exact energies" );
        
        if( num_energies > (65536 + 3) )
          throw runtime_error( "More exact energies than expected" );
        
        for( ; num_energies > 0; --num_energies )
        {
          if( !SpecUtils::safe_get_line(input, line, 128) )
            throw runtime_error( "Not as many exact energies as specified" );
          
          SpecUtils::trim( line );
          
          float value;
          if( !parse_number( line.c_str(), line.size(), value ) )
            throw runtime_error( "Invalid exact energy given: " + line );
          
          exact_energies.push_back( value );
        }
      }else if( SpecUtils::starts_with( line, "Detector Name") )
      {
        name = data_start;
        SpecUtils::trim( name );
      }else if( SpecUtils::starts_with( line, "#END") )
      {
        break;
      }else
      {
        cerr << "Unrecognized line in CALp file: '" << line << "'" << endl;
      }
    }//while( SpecUtils::safe_get_line( istr, line, 2*1024 ) )
    
    
    if( exact_energies.size() )
    {
      auto cal = make_shared<SpecUtils::EnergyCalibration>();
      cal->set_lower_channel_energy( num_channels, exact_energies );
      det_name = name;
      
      return cal;
    }//if( exact_energies.size() )
    
    const bool has_poly = ((poly_coefs[0] != 0.0) || (poly_coefs[1] != 0.0f) || (poly_coefs[2] != 0.0));
    const bool has_frf = ((frf_coefs[0] != 0.0) || (frf_coefs[1] != 0.0f) || (frf_coefs[2] != 0.0));
    
    if( !has_frf && !has_poly )
      throw runtime_error( "Didnt read any coefficients" );
    
    auto cal = make_shared<SpecUtils::EnergyCalibration>();
    
    if( has_frf )
      cal->set_full_range_fraction( num_channels, frf_coefs, deviation_pairs );
    else
      cal->set_polynomial( num_channels, poly_coefs, deviation_pairs );
    
    det_name = name;
    
    // Advance the file until the next non-empty line, or EOF
    if( input.good() )
    {
      string line;
      
      for( std::streampos pos = input.tellg();
          SpecUtils::safe_get_line( input, line, 2*1024 );
          pos = input.tellg() )
      {
        SpecUtils::trim( line );
        if( !line.empty() )
        {
          input.seekg( pos, ios::beg );
          break;
        }
      }//for( find next non-empt line, or EOF )
    }//if( input.good() )
    
    return cal;
  }catch( std::exception &e )
  {
    input.seekg( start_pos, ios::beg );
    
    throw runtime_error( "Failed to parse CALp file: " + string(e.what()) );
  }//try / catch to parse file
  
  assert( 0 );
  return nullptr;
}//energy_cal_from_CALp_file(...)
    
    
bool write_CALp_file( std::ostream &output, const shared_ptr<const EnergyCalibration> &cal,
                         const std::string &detector_name )
{
  const string eol_char = "\r\n";
  
  if( !cal || !cal->valid() )
    return false;
  
  if( detector_name.find('\n') != std::string::npos
      || detector_name.find('\r') != std::string::npos )
    throw runtime_error( "Detector name cant contain newline." );
  
  // RIght now well
  vector<float> poly_coefs;
  
  switch( cal->type() )
  {
    case SpecUtils::EnergyCalType::Polynomial:
    case SpecUtils::EnergyCalType::UnspecifiedUsingDefaultPolynomial:
      poly_coefs = cal->coefficients();
      break;
      
    case SpecUtils::EnergyCalType::FullRangeFraction:
      // We'll also write the FRF coefficients as an InterSpec specific extension after everything
      //  else
      poly_coefs = SpecUtils::fullrangefraction_coef_to_polynomial( cal->coefficients(),
                                                                   cal->num_channels() );
      break;
      
    case SpecUtils::EnergyCalType::LowerChannelEdge:
    case SpecUtils::EnergyCalType::InvalidEquationType:
      break;
  }//switch( cal->type() )
  
  // Allowing a 6th coefficient is an InterSpec specific extension; maybe we shouldnt even allow this
  if( poly_coefs.size() >= 6 )
  {
    poly_coefs.resize( 6 );
    if( poly_coefs.back() == 0.0f )
      poly_coefs.resize( 5 );
  }else
  {
    poly_coefs.resize( 5, 0.0f );
  }
  
  assert( poly_coefs.size() <= 6 );
  
  const char *poly_coeff_labels[6] = {
    "Offset (keV)           :  ",
    "Gain (keV / Chan)      :  ",
    "2nd Order Coef         :  ",
    "3rd Order Coef         :  ",
    "4th Order Coef         :  ",
    "5th Order Coef         :  "
  };
  
  char buffer[128];
  
  output << "#PeakEasy CALp File Ver:  4.00" << eol_char;
  
  // CALp files always have polynomial coefficients, even when all zero, or exact energies.
  for( size_t i = 0; i < poly_coefs.size(); ++i )
  {
    snprintf( buffer, sizeof(buffer), "%1.5e", poly_coefs[i] );
    output << poly_coeff_labels[i] << buffer << eol_char;
  }
  
  switch( cal->type() )
  {
    case SpecUtils::EnergyCalType::Polynomial:
    case SpecUtils::EnergyCalType::FullRangeFraction:
    case SpecUtils::EnergyCalType::UnspecifiedUsingDefaultPolynomial:
    {
      if( !cal->deviation_pairs().empty() )
      {
        output << "Deviation Pairs        :  " << cal->deviation_pairs().size() << eol_char;
        for( const auto &db : cal->deviation_pairs() )
        {
          snprintf( buffer, sizeof(buffer), "%1.5e %1.5e", db.first, db.second );
          output << buffer << eol_char;
        }
      }//if( there are deviation pairs )
      break;
    }//case polynomial or full-range-fraction
      
    case SpecUtils::EnergyCalType::LowerChannelEdge:
    {
      const shared_ptr<const vector<float>> &energies_ptr = cal->channel_energies();
      if( !energies_ptr || energies_ptr->empty() ) //jic
      {
        assert( 0 );
        break;
      }
      
      const auto &energies = *energies_ptr;
      const size_t nchan = energies.size() - 1;
      output << "Exact Energies         :  " << nchan << eol_char;
      for( size_t i = 0; i < nchan; ++i )
      {
        // Use enough digits to get the same floats back, or else the widths of the channels change
        snprintf( buffer, sizeof(buffer), "%1.8e", energies[i] );
        output << buffer << eol_char;
      }
      
      break;
    }//case LowerChannelEdge
      
    case SpecUtils::EnergyCalType::InvalidEquationType:
      assert( 0 );
      break;
  }//switch( cal->type() )
  
  // As a InterSpec specific extension, we will put in detector name, if specified
  if( !detector_name.empty() )
  {
    output << "Detector Name          :  " << detector_name << eol_char;
  }
  
  // As a InterSpec specific extension, we will put in the original FRF coefficients.
  //  (nothing is lost going from FRF to polynomial, unless the 5th term is used, which is a
  //   low-energy term, and not a higher order term)
  if( cal->type() == SpecUtils::EnergyCalType::FullRangeFraction )
  {
    const char *frf_coeff_labels[5] = {
      "FRF Offset             :  ",
      "FRF Gain               :  ",
      "FRF 2nd Order          :  ",
      "FRF 3rd Order          :  ",
      "FRF 4th Order          :  ",
    };//frf_coeff_labels
    
    const vector<float> &coefs = cal->coefficients();
    const size_t ncoef = std::min( coefs.size(), size_t(5) );
    
    for( size_t i = 0; i < ncoef; ++i )
    {
      snprintf( buffer, sizeof(buffer), "%1.5e", coefs[i] );
      output << frf_coeff_labels[i] << buffer << eol_char;
    }
  }//if( cal->type() == FullRangeFraction )
  
  output << "#END" << eol_char << eol_char;

  return output.good();
}//void write_CALp_file(...)


std::vector<float> fit_poly_energy_cal_from_points( const std::vector<std::pair<float,float>> &channel_energy_pairs,
                                                     const size_t max_orders )
{
  using namespace std;

  // Validate input
  if( channel_energy_pairs.empty() )
    throw runtime_error( "fit_poly_energy_cal_from_points: No data points provided" );

  if( max_orders == 0 )
    throw runtime_error( "fit_poly_energy_cal_from_points: max_orders must be at least 1" );

  if( max_orders > channel_energy_pairs.size() )
    throw runtime_error( "fit_poly_energy_cal_from_points: max_orders cannot exceed number of data points" );

  // Validate that all input channel and energy values are finite
  for( size_t i = 0; i < channel_energy_pairs.size(); ++i )
  {
    const float ch = channel_energy_pairs[i].first;
    const float en = channel_energy_pairs[i].second;

    if( isnan( ch ) || isinf( ch ) )
      throw runtime_error( "fit_poly_energy_cal_from_points: Channel value is NaN or Inf at index " + std::to_string(i) );

    if( isnan( en ) || isinf( en ) )
      throw runtime_error( "fit_poly_energy_cal_from_points: Energy value is NaN or Inf at index " + std::to_string(i) );
  }

  const size_t n = channel_energy_pairs.size();
  const int num_coefficients = static_cast<int>( max_orders );

  vector<float> coeffs;

  if( num_coefficients == 1 )
  {
    // Single coefficient: fit only gain (no offset)
    // E = 0 + gain * channel
    // Solve: gain = sum(channel_i * energy_i) / sum(channel_i^2)

    double sum_ch_e = 0.0;
    double sum_ch2 = 0.0;

    for( const auto &pair : channel_energy_pairs )
    {
      const double ch = pair.first;
      const double en = pair.second;
      sum_ch_e += ch * en;
      sum_ch2 += ch * ch;
    }

    if( sum_ch2 < 1e-10 )
      throw runtime_error( "fit_poly_energy_cal_from_points: All channel values are zero or near-zero" );

    const float gain = static_cast<float>( sum_ch_e / sum_ch2 );

    if( isnan( gain ) || isinf( gain ) )
      throw runtime_error( "fit_poly_energy_cal_from_points: Computed gain is NaN or Inf" );

    // Return [offset=0, gain] to match polynomial format
    coeffs.push_back( 0.0f );  // offset
    coeffs.push_back( gain );  // gain
  }
  else
  {
    // Multiple coefficients: use least squares fitting
    // Solve normal equations for polynomial: E = c0 + c1*ch + c2*ch^2 + ...

    // Build normal equations matrix: (X^T * X) * coefs = X^T * Y
    // For unweighted least squares
    vector<vector<double>> matrix( num_coefficients, vector<double>( num_coefficients, 0.0 ) );
    vector<double> rhs( num_coefficients, 0.0 );

    for( size_t i = 0; i < n; ++i )
    {
      const double ch = channel_energy_pairs[i].first;
      const double en = channel_energy_pairs[i].second;

      // Build X^T * X and X^T * Y
      for( int row = 0; row < num_coefficients; ++row )
      {
        const double ch_pow_row = pow( ch, row );

        // Right hand side: X^T * Y
        rhs[row] += ch_pow_row * en;

        // Matrix: X^T * X
        for( int col = 0; col < num_coefficients; ++col )
        {
          const double ch_pow_col = pow( ch, col );
          matrix[row][col] += ch_pow_row * ch_pow_col;
        }
      }
    }

    // Solve using Gaussian elimination with partial pivoting
    for( int k = 0; k < num_coefficients; ++k )
    {
      // Find pivot
      int pivot_row = k;
      double max_val = fabs( matrix[k][k] );
      for( int i = k + 1; i < num_coefficients; ++i )
      {
        if( fabs( matrix[i][k] ) > max_val )
        {
          max_val = fabs( matrix[i][k] );
          pivot_row = i;
        }
      }

      if( max_val < 1e-10 )
        throw runtime_error( "fit_poly_energy_cal_from_points: Singular matrix (determinant near zero)" );

      // Swap rows if needed
      if( pivot_row != k )
      {
        swap( matrix[k], matrix[pivot_row] );
        swap( rhs[k], rhs[pivot_row] );
      }

      // Eliminate column
      for( int i = k + 1; i < num_coefficients; ++i )
      {
        const double factor = matrix[i][k] / matrix[k][k];
        for( int j = k; j < num_coefficients; ++j )
          matrix[i][j] -= factor * matrix[k][j];
        rhs[i] -= factor * rhs[k];
      }
    }

    // Back substitution
    coeffs.resize( num_coefficients );
    for( int i = num_coefficients - 1; i >= 0; --i )
    {
      double sum = rhs[i];
      for( int j = i + 1; j < num_coefficients; ++j )
        sum -= matrix[i][j] * coeffs[j];
      coeffs[i] = static_cast<float>( sum / matrix[i][i] );
    }

    // Validate coefficients
    for( size_t i = 0; i < coeffs.size(); ++i )
    {
      if( isnan( coeffs[i] ) || isinf( coeffs[i] ) )
        throw runtime_error( "fit_poly_energy_cal_from_points: Computed coefficient is NaN or Inf at index " + std::to_string(i) );
    }
  }

  // Final validation of all coefficients before returning
  for( size_t i = 0; i < coeffs.size(); ++i )
  {
    if( isnan( coeffs[i] ) || isinf( coeffs[i] ) )
      throw runtime_error( "fit_poly_energy_cal_from_points: Final coefficient is NaN or Inf at index " + std::to_string(i) );
  }

  return coeffs;
}//fit_poly_energy_cal_from_points(...)
}//namespace SpecUtils
