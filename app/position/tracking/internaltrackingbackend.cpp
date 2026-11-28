/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "internaltrackingbackend.h"
#include "positionkit.h"

InternalTrackingBackend::InternalTrackingBackend(
  PositionKit *positionKit,
  UpdateFrequency updateFrequency,
  QObject *parent )
  : AbstractTrackingBackend(
      updateFrequency,
      AbstractTrackingBackend::SignalSlotSupport::Supported,
      AbstractTrackingBackend::TrackingMethod::UpdatesThroughDirectCall,
      parent
    )
  , mLastUpdate( QDateTime::currentDateTime() )
  , mPositionKit( positionKit )
{
  switch ( updateFrequency )
  {
    case UpdateFrequency::Often:
      mUpdateInterval = 1000;
      break;
    case UpdateFrequency::Normal:
      mUpdateInterval = 2000;
      break;
    case UpdateFrequency::Occasional:
      mUpdateInterval = 5000;
      break;
  }

  if ( mPositionKit )
  {
    connect( mPositionKit, &PositionKit::positionChanged, this, [this]( GeoPosition position )
    {
      if ( mLastUpdate.addMSecs( mUpdateInterval ) <= QDateTime::currentDateTime() )
      {
        // tracked positions carry WGS84 ellipsoidal heights, like the tracked geometry's CRS says;
        // PositionKit has already converted the height, so restore the ellipsoidal one (NaN when unknown)
        const double ellipsoidHeight = position.elevation + position.elevation_diff;

        // M is the time of the position itself, in seconds with millisecond precision
        const QDateTime positionTime = position.utcDateTime.isValid() ? position.utcDateTime : QDateTime::currentDateTime();

        QgsPoint p( position.longitude, position.latitude, ellipsoidHeight, positionTime.toMSecsSinceEpoch() / 1000.0 );
        notifyListeners( p );
      }
    } );
  }
}
