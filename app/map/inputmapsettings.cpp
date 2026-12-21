/**************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

/*
 * The source code forked from https://github.com/qgis/QGIS on 25th Nov 2022
 * File: qgsquickmapsettings.cpp by (C) 2014 by Matthias Kuhn
 */

#include <cmath>

#include "qgis.h"
#include "inputmapsettings.h"

#include "qgsmaplayer.h"
#include "qgsprojectviewsettings.h"

InputMapSettings::InputMapSettings( QObject *parent )
  : QObject( parent )
{
  // Connect signals for derived values
  connect( this, &InputMapSettings::destinationCrsChanged, this, &InputMapSettings::mapUnitsPerPixelChanged );
  connect( this, &InputMapSettings::extentChanged, this, &InputMapSettings::mapUnitsPerPixelChanged );
  connect( this, &InputMapSettings::outputSizeChanged, this, &InputMapSettings::mapUnitsPerPixelChanged );
  connect( this, &InputMapSettings::extentChanged, this, &InputMapSettings::visibleExtentChanged );
  connect( this, &InputMapSettings::rotationChanged, this, [this]
  {
    // rotate() announces the visible extent once, with the extent
    if ( !mRotatingAroundPoint )
      emit visibleExtentChanged();
  } );
  connect( this, &InputMapSettings::outputSizeChanged, this, &InputMapSettings::visibleExtentChanged );
}

void InputMapSettings::setProject( QgsProject *project )
{
  if ( project == mProject )
    return;

  // If we have already something connected, disconnect it!
  if ( mProject )
  {
    mProject->disconnect( this );
  }

  mProject = project;

  // Connect all signals
  if ( mProject )
  {
    connect( mProject, &QgsProject::readProject, this, &InputMapSettings::onReadProject );
    connect( mProject, &QgsProject::crsChanged, this, &InputMapSettings::onCrsChanged );
    connect( mProject, &QgsProject::aboutToBeCleared, this, &InputMapSettings::layersWillBeDeleted );
    connect( mProject, qOverload<const QStringList &>( &QgsProject::layersWillBeRemoved ), this, &InputMapSettings::layersWillBeDeleted );
    setDestinationCrs( mProject->crs() );
    mMapSettings.setTransformContext( mProject->transformContext() );
    mMapSettings.setPathResolver( mProject->pathResolver() );
  }
  else
  {
    mMapSettings.setTransformContext( QgsCoordinateTransformContext() );
  }

  emit projectChanged();
}

QgsProject *InputMapSettings::project() const
{
  return mProject;
}

QgsCoordinateTransformContext InputMapSettings::transformContext() const
{
  return mMapSettings.transformContext();
}

QgsRectangle InputMapSettings::extent() const
{
  return mMapSettings.extent();
}

void InputMapSettings::setExtent( const QgsRectangle &extent )
{
  if ( mMapSettings.extent() == extent )
    return;

  const bool scaleDidChange = !qgsDoubleNear( mMapSettings.extent().width(), extent.width() );

  mMapSettings.setExtent( extent );
  emit extentChanged();

  if ( scaleDidChange )
    emit scaleChanged();
}

QgsPoint InputMapSettings::center() const
{
  return QgsPoint( extent().center() );
}

void InputMapSettings::setCenter( const QgsPoint &center )
{
  QgsVector delta = QgsPointXY( center ) - mMapSettings.extent().center();

  QgsRectangle e = mMapSettings.extent();
  e.setXMinimum( e.xMinimum() + delta.x() );
  e.setXMaximum( e.xMaximum() + delta.x() );
  e.setYMinimum( e.yMinimum() + delta.y() );
  e.setYMaximum( e.yMaximum() + delta.y() );

  setExtent( e );
}

double InputMapSettings::mapUnitsPerPixel() const
{
  return mMapSettings.mapUnitsPerPixel();
}

void InputMapSettings::setCenterToLayer( QgsMapLayer *layer, bool shouldZoom )
{
  Q_ASSERT( layer );

  const QgsRectangle extent = mapSettings().layerToMapCoordinates( layer, layer->extent() );

  if ( !extent.isEmpty() )
  {
    if ( shouldZoom )
      setExtent( extent );
    else
      setCenter( QgsPoint( extent.center() ) );
  }
}

double InputMapSettings::mapUnitsPerPoint() const
{
  return mMapSettings.mapUnitsPerPixel() * devicePixelRatio();
}

QgsRectangle InputMapSettings::visibleExtent() const
{
  return mMapSettings.visibleExtent();
}

QPointF InputMapSettings::coordinateToScreen( const QgsPoint &point ) const
{
  QgsPointXY pt( point.x(), point.y() );
  QgsPointXY pp = mMapSettings.mapToPixel().transform( pt );
  pp.setX( pp.x() / devicePixelRatio() );
  pp.setY( pp.y() / devicePixelRatio() );
  return pp.toQPointF();
}

QgsPoint InputMapSettings::screenToCoordinate( const QPointF &point ) const
{
  const QgsPointXY pp = mMapSettings.mapToPixel().toMapCoordinates( point.x() * devicePixelRatio(), point.y() * devicePixelRatio() );
  return QgsPoint( pp );
}

void InputMapSettings::setTransformContext( const QgsCoordinateTransformContext &ctx )
{
  mMapSettings.setTransformContext( ctx );
}

QgsMapSettings InputMapSettings::mapSettings() const
{
  return mMapSettings;
}

QSize InputMapSettings::outputSize() const
{
  return mMapSettings.outputSize();
}

void InputMapSettings::setOutputSize( QSize outputSize )
{
  outputSize.setWidth( outputSize.width() * devicePixelRatio() );
  outputSize.setHeight( outputSize.height() * devicePixelRatio() );
  if ( mMapSettings.outputSize() == outputSize )
    return;

  mMapSettings.setOutputSize( outputSize );
  emit outputSizeChanged();
}

double InputMapSettings::outputDpi() const
{
  return mMapSettings.outputDpi();
}

void InputMapSettings::setOutputDpi( double outputDpi )
{
  outputDpi *= devicePixelRatio();
  if ( qgsDoubleNear( mMapSettings.outputDpi(), outputDpi ) )
    return;

  mMapSettings.setOutputDpi( outputDpi );
  emit outputDpiChanged();
}

QgsCoordinateReferenceSystem InputMapSettings::destinationCrs() const
{
  return mMapSettings.destinationCrs();
}

void InputMapSettings::setDestinationCrs( const QgsCoordinateReferenceSystem &destinationCrs )
{
  if ( mMapSettings.destinationCrs() == destinationCrs )
    return;

  mMapSettings.setDestinationCrs( destinationCrs );
  emit destinationCrsChanged();
}

QList<QgsMapLayer *> InputMapSettings::layers() const
{
  return mMapSettings.layers();
}

void InputMapSettings::setLayers( const QList<QgsMapLayer *> &layers )
{
  mMapSettings.setLayers( layers );
  emit layersChanged();
}

void InputMapSettings::onCrsChanged()
{
  setDestinationCrs( mProject->crs() );
}

void InputMapSettings::onReadProject( const QDomDocument &doc )
{
  if ( mProject )
  {
    int red = mProject->readNumEntry( QStringLiteral( "Gui" ), QStringLiteral( "/CanvasColorRedPart" ), 255 );
    int green = mProject->readNumEntry( QStringLiteral( "Gui" ), QStringLiteral( "/CanvasColorGreenPart" ), 255 );
    int blue = mProject->readNumEntry( QStringLiteral( "Gui" ), QStringLiteral( "/CanvasColorBluePart" ), 255 );
    mMapSettings.setBackgroundColor( QColor( red, green, blue ) );

    const bool isTemporal = mProject->readNumEntry( QStringLiteral( "TemporalControllerWidget" ), QStringLiteral( "/NavigationMode" ), 0 ) != 0;
    const QString startString = QgsProject::instance()->readEntry( QStringLiteral( "TemporalControllerWidget" ), QStringLiteral( "/StartDateTime" ) );
    const QString endString = QgsProject::instance()->readEntry( QStringLiteral( "TemporalControllerWidget" ), QStringLiteral( "/EndDateTime" ) );
    mMapSettings.setIsTemporal( isTemporal );
    mMapSettings.setTemporalRange( QgsDateTimeRange( QDateTime::fromString( startString, Qt::ISODateWithMs ),
                                   QDateTime::fromString( endString, Qt::ISODateWithMs ) ) );
  }

  // readXml below overwrites the rotation, so remember it to know whether it has changed
  const double rotationBeforeRead = mMapSettings.rotation();

  QDomNodeList nodes = doc.elementsByTagName( "mapcanvas" );
  bool foundTheMapCanvas = false;
  for ( int i = 0; i < nodes.size(); i++ )
  {
    QDomNode node = nodes.item( 0 );
    QDomElement element = node.toElement();

    if ( element.hasAttribute( QStringLiteral( "name" ) ) && element.attribute( QStringLiteral( "name" ) ) == QLatin1String( "theMapCanvas" ) )
    {
      foundTheMapCanvas = true;
      mMapSettings.readXml( node );
    }
  }
  if ( !foundTheMapCanvas )
  {
    mMapSettings.setDestinationCrs( mProject->crs() );
    mMapSettings.setExtent( mProject->viewSettings()->fullExtent() );
  }

  // rotation is a runtime-only state of the canvas, it is not restored from the project
  mMapSettings.setRotation( 0 );
  if ( !qgsDoubleNear( rotationBeforeRead, 0 ) )
    emit rotationChanged();

  mMapSettings.setTransformContext( mProject->transformContext() );
  mMapSettings.setPathResolver( mProject->pathResolver() );

  emit extentChanged();
  emit destinationCrsChanged();
  emit outputSizeChanged();
  emit outputDpiChanged();
  emit layersChanged();
  emit temporalStateChanged();
}

double InputMapSettings::rotation() const
{
  return mMapSettings.rotation();
}

void InputMapSettings::setRotation( double rotation )
{
  // normalize to (-180, 180] so that north is always 0
  rotation = std::fmod( rotation, 360.0 );
  if ( rotation > 180.0 )
    rotation -= 360.0;
  else if ( rotation <= -180.0 )
    rotation += 360.0;

  // get rid of the floating point noise around north
  if ( qgsDoubleNear( rotation, 0, 1e-6 ) )
    rotation = 0;

  if ( qgsDoubleNear( mMapSettings.rotation(), rotation ) )
    return;

  mMapSettings.setRotation( rotation );
  emit rotationChanged();
}

void InputMapSettings::rotate( const QPointF &pivot, double angle )
{
  // e.g. the fingers hold the map snapped to north, nothing changes
  if ( qgsDoubleNear( angle, 0 ) )
    return;

  const QgsPoint pivotOnMap = screenToCoordinate( pivot );

  {
    // rotate around the center, then pan to keep the pivot in place; signals are blocked to hide the intermediate state
    const QSignalBlocker blocker( this );

    setRotation( rotation() + angle );

    const QgsPoint pivotNow = screenToCoordinate( pivot );
    const QgsPoint mapCenter = center();
    setCenter( QgsPoint( mapCenter.x() + pivotOnMap.x() - pivotNow.x(), mapCenter.y() + pivotOnMap.y() - pivotNow.y() ) );
  }

  mRotatingAroundPoint = true;
  emit rotationChanged();
  mRotatingAroundPoint = false;
  emit extentChanged();
}

QColor InputMapSettings::backgroundColor() const
{
  return mMapSettings.backgroundColor();
}

void InputMapSettings::setBackgroundColor( const QColor &color )
{
  if ( mMapSettings.backgroundColor() == color )
    return;

  mMapSettings.setBackgroundColor( color );
  emit backgroundColorChanged();
}

qreal InputMapSettings::devicePixelRatio() const
{
  return mDevicePixelRatio;
}

void InputMapSettings::setDevicePixelRatio( const qreal &devicePixelRatio )
{
  mDevicePixelRatio = devicePixelRatio;
  emit devicePixelRatioChanged();
}

QgsPoint InputMapSettings::toQgsPoint( const QPointF &point ) const
{
  return QgsPoint( point );
}

bool InputMapSettings::isTemporal() const
{
  return mMapSettings.isTemporal();
}

void InputMapSettings::setIsTemporal( bool temporal )
{
  mMapSettings.setIsTemporal( temporal );
  emit temporalStateChanged();
}

QDateTime InputMapSettings::temporalBegin() const
{
  return mMapSettings.temporalRange().begin();
}

void InputMapSettings::setTemporalBegin( const QDateTime &begin )
{
  const QgsDateTimeRange range = mMapSettings.temporalRange();
  mMapSettings.setTemporalRange( QgsDateTimeRange( begin, range.end() ) );
  emit temporalStateChanged();
}

QDateTime InputMapSettings::temporalEnd() const
{
  return mMapSettings.temporalRange().end();
}

void InputMapSettings::setTemporalEnd( const QDateTime &end )
{
  const QgsDateTimeRange range = mMapSettings.temporalRange();
  mMapSettings.setTemporalRange( QgsDateTimeRange( range.begin(), end ) );
  emit temporalStateChanged();
}
