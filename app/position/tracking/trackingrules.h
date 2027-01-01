/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TRACKINGRULES_H
#define TRACKINGRULES_H

#include <QDateTime>

#include <optional>

/**
 * Tracking rules shared by every tracking provider.
 *
 * This is the reference implementation: the Android (Java) and iOS (Swift) tracking providers
 * port these functions one to one. The native code has no unit tests, so any change here must
 * be mirrored there.
 */
namespace TrackingRules
{
  //! Positions less accurate than this are stored but don't count towards the line or the distance
  constexpr double MAX_HORIZONTAL_ACCURACY_M = 20.0;

  //! Mean Earth radius (IUGG) used by the haversine formula
  constexpr double EARTH_MEAN_RADIUS_M = 6371008.8;

  /**
   * Returns true if a position with this horizontal accuracy is kept: 0 < accuracy <= 20 m.
   * Missing, zero, negative or NaN accuracy means unknown and the position isn't kept.
   */
  bool isKept( std::optional<double> horizontalAccuracy );

  //! Great-circle distance in metres between two WGS84 positions, haversine on the mean Earth radius
  double distanceMeters( double lon1, double lat1, double lon2, double lat2 );

  /**
   * Recording time in milliseconds: recordedMs, plus the open stretch (now - stretchStartedAt)
   * if a stretch is open (stretchStartedAt is valid). A clock going backwards adds nothing.
   */
  qint64 recordingTimeMs( qint64 recordedMs, const QDateTime &stretchStartedAt, const QDateTime &now );

  /**
   * Returns the recorded time after closing the open stretch at \a end.
   * Used by pause, stop and interruption. For an interruption, \a end is the time of the last
   * stored position of the stretch (or the stretch start if there is none), not the time the
   * interruption was detected, so the gap doesn't count as recording time.
   */
  qint64 closeStretch( qint64 recordedMs, const QDateTime &stretchStartedAt, const QDateTime &end );
}

#endif // TRACKINGRULES_H
