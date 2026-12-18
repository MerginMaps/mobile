/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "mapposition.h"
#include "inpututils.h"
#include "coreutils.h"

MapPosition::MapPosition( QObject *parent ) : QObject( parent )
{

}

PositionKit *MapPosition::positionKit() const
{
  return mPositionKit;
}

void MapPosition::setPositionKit( PositionKit *newPositionKit )
{
  if ( mPositionKit == newPositionKit )
    return;

  if ( mPositionKit )
    mPositionKit->disconnect();

  mPositionKit = newPositionKit;

  if ( mPositionKit )
    connect( mPositionKit, &PositionKit::positionChanged, this, &MapPosition::update );

  emit positionKitChanged( mPositionKit );
  update();
}

InputMapSettings *MapPosition::mapSettings() const
{
  return mMapSettings;
}

void MapPosition::setMapSettings( InputMapSettings *newMapSettings )
{
  if ( mMapSettings == newMapSettings )
    return;

  if ( mMapSettings )
  {
    mMapSettings->disconnect();
  }

  mMapSettings = newMapSettings;

  if ( mMapSettings )
  {
    connect( mMapSettings, &InputMapSettings::extentChanged, this, &MapPosition::update );
    connect( mMapSettings, &InputMapSettings::destinationCrsChanged, this, &MapPosition::update );
    connect( mMapSettings, &InputMapSettings::mapUnitsPerPixelChanged, this, &MapPosition::update );
    connect( mMapSettings, &InputMapSettings::visibleExtentChanged, this, &MapPosition::update );
    connect( mMapSettings, &InputMapSettings::outputSizeChanged, this, &MapPosition::update );
    connect( mMapSettings, &InputMapSettings::outputDpiChanged, this, &MapPosition::update );
  }

  emit mapSettingsChanged( mMapSettings );
  update();
}

QgsPoint MapPosition::mapPosition() const
{
  return mMapPosition;
}

QgsPointXY MapPosition::screenPosition() const
{
  return mScreenPosition;
}

double MapPosition::screenAccuracy() const
{
  return mScreenAccuracy;
}

void MapPosition::update()
{
  // map position needs to go first
  recalculateMapPosition();

  recalculateScreenAccuracy();
  recalculateScreenPosition();
}

void MapPosition::recalculateMapPosition()
{
  QgsPoint newMapPosition;

  if ( mMapSettings && mPositionKit )
  {
    QgsPoint geoposition = mPositionKit->positionCoordinate();

    // During startup, GPS position might not be available so we do not transform empty points.
    if ( !geoposition.isEmpty() )
    {
      QgsPointXY srcPoint = QgsPointXY( geoposition.x(), geoposition.y() );
      QgsPointXY mapPositionXY = InputUtils::transformPointXY(
                                   mPositionKit->positionCrs3D(),
                                   mMapSettings->destinationCrs(),
                                   mMapSettings->transformContext(),
                                   srcPoint
                                 );
      if ( !mapPositionXY.isEmpty() )
      {
        newMapPosition = QgsPoint( mapPositionXY );
        newMapPosition.addZValue( geoposition.z() );
      }
    }
  }

  if ( mMapPosition != newMapPosition )
  {
    mMapPosition = newMapPosition;
    emit mapPositionChanged( mMapPosition );
  }
}

void MapPosition::recalculateScreenPosition()
{
  QgsPointXY newScreenPosition;

  if ( mMapSettings && mPositionKit )
  {
    newScreenPosition = mapSettings()->coordinateToScreen( mMapPosition );
  }

  // We use comparison with higher epsilon to limit issues with floating point precision (in QPointF) and
  // make less updates as 0.001 precision is well enough for us. QgsPointXY internally uses 1E-8 precision
  if ( !InputUtils::equals( mScreenPosition, newScreenPosition, 0.001 ) )
  {
    mScreenPosition = newScreenPosition;
    emit screenPositionChanged( mScreenPosition );
  }
}

void MapPosition::recalculateScreenAccuracy()
{
  double newScreenAccuracy = 2.0;

  if ( mMapSettings && mPositionKit )
  {
    double hacc = mPositionKit->horizontalAccuracy();
    if ( hacc > 0 )
    {
      double scpm = InputUtils::screenUnitsToMeters( mMapSettings, 1 );
      if ( scpm > 0 )
        newScreenAccuracy = 2 * ( hacc / scpm );
    }
  }

  if ( !qgsDoubleNear( mScreenAccuracy, newScreenAccuracy ) )
  {
    // the accuracy circle gets huge when zoomed in close, log every time it doubles or halves
    const double ratio = newScreenAccuracy / mLoggedScreenAccuracy;
    if ( ratio > 2 || ratio < 0.5 )
    {
      mLoggedScreenAccuracy = newScreenAccuracy;
      CoreUtils::log( QStringLiteral( "GPS" ), QStringLiteral( "accuracy circle on screen=%1 px" ).arg( newScreenAccuracy, 0, 'f', 0 ) );
    }

    mScreenAccuracy = newScreenAccuracy;
    emit screenAccuracyChanged( mScreenAccuracy );
  }
}
