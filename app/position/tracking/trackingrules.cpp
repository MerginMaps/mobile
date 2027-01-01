/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "trackingrules.h"

#include <algorithm>
#include <cmath>

namespace TrackingRules
{
  bool isKept( std::optional<double> horizontalAccuracy )
  {
    if ( !horizontalAccuracy.has_value() || std::isnan( *horizontalAccuracy ) )
      return false;

    return *horizontalAccuracy > 0 && *horizontalAccuracy <= MAX_HORIZONTAL_ACCURACY_M;
  }

  double distanceMeters( double lon1, double lat1, double lon2, double lat2 )
  {
    constexpr double DEG_TO_RAD = 3.14159265358979323846 / 180.0; // M_PI isn't portable (MSVC)

    const double phi1 = lat1 * DEG_TO_RAD;
    const double phi2 = lat2 * DEG_TO_RAD;
    const double dPhi = ( lat2 - lat1 ) * DEG_TO_RAD;
    const double dLambda = ( lon2 - lon1 ) * DEG_TO_RAD;

    const double sinDPhi = std::sin( dPhi / 2 );
    const double sinDLambda = std::sin( dLambda / 2 );

    double a = sinDPhi * sinDPhi + std::cos( phi1 ) * std::cos( phi2 ) * sinDLambda * sinDLambda;
    a = std::min( 1.0, std::max( 0.0, a ) ); // rounding can push it out of [0, 1]

    return 2 * EARTH_MEAN_RADIUS_M * std::asin( std::sqrt( a ) );
  }

  qint64 recordingTimeMs( qint64 recordedMs, const QDateTime &stretchStartedAt, const QDateTime &now )
  {
    if ( !stretchStartedAt.isValid() || !now.isValid() )
      return recordedMs;

    return recordedMs + std::max<qint64>( 0, stretchStartedAt.msecsTo( now ) );
  }

  qint64 closeStretch( qint64 recordedMs, const QDateTime &stretchStartedAt, const QDateTime &end )
  {
    return recordingTimeMs( recordedMs, stretchStartedAt, end );
  }
}
