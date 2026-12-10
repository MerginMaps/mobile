/***************************************************************************
*                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "photosketchingcontroller.h"

#include <QColor>
#include <QImageReader>
#include <QPolygonF>
#include <QPointF>
#include <QUrl>

#include "coreutils.h"
#include "imageutils.h"
#include "inpututils.h"

/**
 * ColorPath declarations
 */


ColorPath::ColorPath()
{
  mColor = QColor();
  mPoints = QVector<QPointF>();
}

bool ColorPath::operator==( const ColorPath &other ) const
{
  if ( mColor == other.mColor  &&  mPoints == other.mPoints )
  {
    return true;
  }

  return false;
}


/**
 * PhotoDrawingController declarations
 */


void PhotoSketchingController::newSketch()
{
  mCurrentLine = ColorPath( mPenColor, {} );
}

void PhotoSketchingController::addPoint( const QPointF &newPoint )
{
// we scale up the point to picture's true position
  mCurrentLine.mPoints.append( newPoint * mPhotoScale );
  if ( mActivePaths.isEmpty() || mCurrentLine.mPoints.size() == 1 )
  {
    mPaths.append( mCurrentLine );
    mActivePaths.append( mCurrentLine );
    emit newPathAdded( -1 );
    if ( !mCanUndo && !mPaths.isEmpty() )
    {
      mCanUndo = true;
      emit canUndoChanged();
    }
  }
  else
  {
    mPaths.last() = mCurrentLine;
    mActivePaths.last() = mCurrentLine;
    emit pathUpdated( {static_cast<int>( mPaths.size() - 1 ) } );
  }
}

void PhotoSketchingController::setActiveColor( const QColor &newColor )
{
  mPenColor = newColor;
  mCurrentLine.mColor = newColor;

  emit activeColorChanged();
}

void PhotoSketchingController::undo()
{
  if ( !mActivePaths.empty() )
  {
    mPaths.removeLast();
    mActivePaths.removeLast();
    emit lastPathRemoved();
  }

  // the next point starts a new line
  mCurrentLine = ColorPath( mPenColor, {} );

  if ( !mActivePaths.empty() && !mCanUndo )
  {
    mCanUndo = true;
    emit canUndoChanged();
  }
  else if ( mActivePaths.empty() && mCanUndo )
  {
    mCanUndo = false;
    emit canUndoChanged();
  }
}

void PhotoSketchingController::clear()
{
  mPenColor = QColor( Qt::white );
  emit activeColorChanged();
  newSketch();
  mCanUndo = false;
  emit canUndoChanged();
  if ( !mPaths.isEmpty() ) mPaths.clear();
  if ( !mActivePaths.isEmpty() ) mActivePaths.clear();
  emit pathsReset();
}

void PhotoSketchingController::backupSketches( bool cropToSketches )
{
  const QString photoPath = tempSketchPath( mProjectName, QUrl( mPhotoSource ).fileName() );
  if ( !QFile::exists( photoPath ) )
  {
    // create new temp file
    InputUtils::copyFile( mPhotoSource, photoPath );
  }

  QImageReader imageReader( photoPath );
  imageReader.setAutoTransform( true );
  QImage image = imageReader.read();
  if ( image.isNull() )
  {
    CoreUtils::log( "Photo sketching", "Failed to load image from: " + photoPath );
    CoreUtils::log( "Photo sketching", "Error: " + imageReader.errorString() );
    return;
  }

  QPainter painter( &image );
  painter.setRenderHint( QPainter::Antialiasing );

  const int pathCount = static_cast<int>( mActivePaths.size() );

  for ( int i = 0; i < pathCount; ++i )
  {
    const QColor color = mActivePaths.at( i ).mColor;
    const QVector<QPointF> points = drawablePoints( mActivePaths.at( i ).mPoints );

    if ( points.isEmpty() )
      continue;

    const QPen pen( color, SKETCH_WIDTH * mPhotoScale );
    painter.setPen( pen );

    QPainterPath path;
    path.moveTo( points.first() );
    for ( int j = 1; j < points.size(); ++j )
    {
      path.lineTo( points.at( j ) );
    }

    painter.drawPath( path );
  }
  painter.end();

  if ( cropToSketches )
  {
    image = croppedToSketches( image );
  }

  if ( !image.save( photoPath ) )
  {
    CoreUtils::log( "Photo sketching", "Failed to save temporary image to: " + photoPath );
  }
  else
  {
    if ( ImageUtils::copyExifMetadata( mOriginalPhotoSource, photoPath ) && ImageUtils::clearOrientationMetadata( photoPath ) )
    {
      CoreUtils::log( "Photo sketching", "Temporary image saved to: " + photoPath );
      emit tempPhotoSourceChanged( photoPath );
    }
    else
    {
      CoreUtils::log( "Photo sketching", "Failed to copy metadata to: " + photoPath );
      InputUtils::removeFile( photoPath );
      clear();
      emit sketchesSavingError();
    }
  }

  mActivePaths.clear();
  mCanUndo = false;
}

void PhotoSketchingController::removeBackupSketches()
{
  const QString photoPath = tempSketchPath( mProjectName, QUrl( mPhotoSource ).fileName() );
  if ( QFile::exists( photoPath ) )
  {
    InputUtils::removeFile( photoPath );
    CoreUtils::log( "Photo sketching", "Removed temporary image from: " + photoPath );
  }
}

void PhotoSketchingController::redrawPaths()
{
  for ( int i = 0 ; i < mPaths.size(); ++i )
  {
    emit newPathAdded( i );
  }
}

void PhotoSketchingController::setPhotoScale( const double newRatio )
{
  mPhotoScale = newRatio;
// we want to update all paths
  if ( !mPaths.isEmpty() )
  {
    QVector<int> changedPathIndexes;
    for ( int i = 0; i < mPaths.size(); i++ )
    {
      changedPathIndexes.append( i );
    }
    emit pathUpdated( changedPathIndexes );
  }
}

ColorPath PhotoSketchingController::getPath( const int row ) const
{
  if ( row < -mPaths.size() || row >= mPaths.size() ) return {};

  int index = row;
  if ( row < 0 )
  {
    index = static_cast<int>( mPaths.size() ) + row;
  }

  ColorPath colorPath( mPaths.at( index ) );

// we recalculate stored points into the coordinates of printed picture
  QVector<QPointF> shapePoints;
  for ( const QPointF &point : colorPath.mPoints )
  {
    shapePoints.append( point / mPhotoScale );
  }
  colorPath.mPoints = drawablePoints( shapePoints );

  return colorPath;
}

QUrl PhotoSketchingController::getCurrentPhotoPath() const
{
  const QString photoPath = tempSketchPath( mProjectName, QUrl( mPhotoSource ).fileName() );
  if ( QFile::exists( photoPath ) )
  {
    return { photoPath };
  }

  return { mOriginalPhotoSource };
}

void PhotoSketchingController::prepareController()
{
  mOriginalPhotoSource = QUrl( mPhotoSource ).toLocalFile();
  const QString photoFileName = QUrl( mPhotoSource ).fileName();
  const QString savePath = tempSketchPath( mProjectName, photoFileName );
  if ( !photoFileName.isEmpty() && QFile::exists( savePath ) )
  {
    mPhotoSource = QUrl::fromLocalFile( savePath ).toString();
    emit tempPhotoSourceChanged( savePath );
  }
}

QString PhotoSketchingController::tempSketchPath( const QString &projectHomePath, const QString &fileName )
{
  const QString projectName = QUrl::fromLocalFile( projectHomePath ).fileName();
  return QString( "%1/%2/%3" ).arg( QDir::tempPath(), projectName, fileName );
}

QVector<QPointF> PhotoSketchingController::drawablePoints( const QVector<QPointF> &points )
{
  if ( points.size() == 1 )
  {
    return { points.first(), points.first() + QPointF( 0.1, 0 ) };
  }
  return points;
}

QImage PhotoSketchingController::croppedToSketches( const QImage &image ) const
{
  QRectF bounds;
  for ( const ColorPath &path : mActivePaths )
  {
    const QVector<QPointF> points = drawablePoints( path.mPoints );
    if ( !points.isEmpty() )
    {
      bounds = bounds.united( QPolygonF( points ).boundingRect() );
    }
  }

  if ( bounds.isNull() )
  {
    return image;
  }

  // the points are the centers of the lines, so half of the pen and a pixel for antialiasing are added
  const qreal penPadding = SKETCH_WIDTH * mPhotoScale / 2 + 1;
  const QRect content = bounds.adjusted( -penPadding, -penPadding, penPadding, penPadding ).toAlignedRect().intersected( image.rect() );

  // padding relative to the content, so the result looks the same on every screen
  const int padding = std::max( content.width(), content.height() ) / 20;

  QImage cropped( content.size() + QSize( 2 * padding, 2 * padding ), QImage::Format_RGB32 );
  cropped.fill( Qt::white );

  QPainter painter( &cropped );
  painter.drawImage( QPoint( padding, padding ), image, content );
  painter.end();

  return cropped;
}

int PhotoSketchingController::sketchWidth()
{
  return SKETCH_WIDTH;
}
