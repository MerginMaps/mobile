/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "testimageutils.h"
#include "testutils.h"
#include "imageutils.h"

#include <QTemporaryDir>
#include <QImage>
#include <QPainter>
#include <QDateTime>
#include <QTimeZone>
#include <exiv2/exiv2.hpp>

void TestImageUtils::init()
{
}

void TestImageUtils::cleanup()
{
}

void TestImageUtils::testRescale()
{
  const QTemporaryDir dir;
  const QString testPhotoName = QStringLiteral( "photo.jpg" );
  QFile::copy( TestUtils::testDataDir() + '/' + testPhotoName, dir.filePath( testPhotoName ) );

  QVERIFY( ImageUtils::rescale( dir.filePath( testPhotoName ), 3 ) );

  const QImage img( dir.filePath( testPhotoName ) );
  QCOMPARE( img.height(), 1000 );

  // check EXIF tags
  const std::unique_ptr image( Exiv2::ImageFactory::open( dir.filePath( testPhotoName ).toStdString() ) );

  image->readMetadata();
  Exiv2::ExifData &exifData = image->exifData();
  QVERIFY( !exifData.empty() );

  const Exiv2::ExifData::iterator itElevVal = exifData.findKey( Exiv2::ExifKey( "Exif.GPSInfo.GPSAltitude" ) );
  const Exiv2::Rational rational = itElevVal->value().toRational( 0 );
  const double val = static_cast< double >( rational.first ) / rational.second;
  QCOMPARE( val, 133 );
}

void TestImageUtils::testClearOrientationMetadata()
{
  const QTemporaryDir dir;
  const QString testPhotoName = QStringLiteral( "photo.jpg" );
  QFile::copy( TestUtils::testDataDir() + '/' + testPhotoName, dir.filePath( testPhotoName ) );

  // Set XMP orientation so the XMP code path is checked as well
  {
    const std::unique_ptr setupImage( Exiv2::ImageFactory::open( dir.filePath( testPhotoName ).toStdString() ) );
    setupImage->readMetadata();
    Exiv2::XmpData &xmpSetup = setupImage->xmpData();
    xmpSetup["Xmp.tiff.Orientation"] = uint16_t( 6 ); // 6 = 90° CW rotation
    setupImage->setXmpData( xmpSetup );
    setupImage->writeMetadata();
  }

  QVERIFY( ImageUtils::clearOrientationMetadata( dir.filePath( testPhotoName ) ) );

  const std::unique_ptr image( Exiv2::ImageFactory::open( dir.filePath( testPhotoName ).toStdString() ) );
  image->readMetadata();
  Exiv2::ExifData &exifData = image->exifData();
  QVERIFY( !exifData.empty() );

  const auto exifIterator = exifData.findKey( Exiv2::ExifKey( "Exif.Image.Orientation" ) );
  QVERIFY( exifIterator != exifData.end() ); // key should be preserved, just reset to 1
  QCOMPARE( QString::fromStdString( exifIterator->toString() ), QStringLiteral( "1" ) );

  Exiv2::XmpData &xmpData = image->xmpData();
  const auto xmpIterator = xmpData.findKey( Exiv2::XmpKey( "Xmp.tiff.Orientation" ) );
  QVERIFY( xmpIterator != xmpData.end() ); // key should be preserved, just reset to 1
  QCOMPARE( QString::fromStdString( xmpIterator->toString() ), QStringLiteral( "1" ) );
}

void TestImageUtils::testWriteGpsAndTimestamp()
{
  const QTemporaryDir dir;
  QVERIFY( dir.isValid() );
  const QString path = dir.filePath( QStringLiteral( "signature.png" ) );

  QImage blankImage( 10, 10, QImage::Format_RGB32 );
  blankImage.fill( Qt::white );
  QVERIFY( blankImage.save( path, "PNG" ) );

  const QDateTime dateTimeUtc( QDate( 2026, 1, 2 ), QTime( 3, 4, 5 ), QTimeZone::UTC );
  QVERIFY( ImageUtils::writeGpsAndTimestamp( path, dateTimeUtc, 51.5074, -0.1278, 11.0 ) );

  const std::unique_ptr image( Exiv2::ImageFactory::open( path.toStdString() ) );
  image->readMetadata();
  Exiv2::ExifData &exifData = image->exifData();
  QVERIFY( !exifData.empty() );

  QCOMPARE( QString::fromStdString( exifData["Exif.Image.DateTime"].toString() ), QStringLiteral( "2026:01:02 03:04:05" ) );
  QCOMPARE( QString::fromStdString( exifData["Exif.GPSInfo.GPSLatitudeRef"].toString() ), QStringLiteral( "N" ) );
  QCOMPARE( QString::fromStdString( exifData["Exif.GPSInfo.GPSLongitudeRef"].toString() ), QStringLiteral( "W" ) );

  const Exiv2::Rational latDegrees = exifData["Exif.GPSInfo.GPSLatitude"].toRational( 0 );
  QCOMPARE( latDegrees.first, 51 );
  // 51.5074 = 51° 30' 26.64"
  const Exiv2::Rational latMinutes = exifData["Exif.GPSInfo.GPSLatitude"].toRational( 1 );
  QCOMPARE( latMinutes.first, 30 );
  const Exiv2::Rational latSeconds = exifData["Exif.GPSInfo.GPSLatitude"].toRational( 2 );
  QCOMPARE( latSeconds.first, 2664 );
  QCOMPARE( latSeconds.second, 100 );
  const Exiv2::Rational lonDegrees = exifData["Exif.GPSInfo.GPSLongitude"].toRational( 0 );
  QCOMPARE( lonDegrees.first, 0 );
}

void TestImageUtils::testWriteGpsAndTimestampWithoutPosition()
{
  const QTemporaryDir dir;
  QVERIFY( dir.isValid() );
  const QString path = dir.filePath( QStringLiteral( "signature.png" ) );

  QImage blankImage( 10, 10, QImage::Format_RGB32 );
  blankImage.fill( Qt::white );
  QVERIFY( blankImage.save( path, "PNG" ) );

  const QDateTime dateTimeUtc( QDate( 2026, 1, 2 ), QTime( 3, 4, 5 ), QTimeZone::UTC );
  QVERIFY( ImageUtils::writeGpsAndTimestamp( path, dateTimeUtc ) );

  const std::unique_ptr image( Exiv2::ImageFactory::open( path.toStdString() ) );
  image->readMetadata();
  Exiv2::ExifData &exifData = image->exifData();

  QCOMPARE( QString::fromStdString( exifData["Exif.Image.DateTime"].toString() ), QStringLiteral( "2026:01:02 03:04:05" ) );
  QVERIFY( exifData.findKey( Exiv2::ExifKey( "Exif.GPSInfo.GPSLatitude" ) ) == exifData.end() );
}

void TestImageUtils::testWriteGpsRoundsUpToWholeMinute()
{
  const QTemporaryDir dir;
  QVERIFY( dir.isValid() );
  const QString path = dir.filePath( QStringLiteral( "signature.png" ) );
  QVERIFY( ImageUtils::createBlankImage( path, 10, 10 ) );

  // 48.9999989 = 48° 59' 59.996", the seconds round up to 49° 0' 0"
  const QDateTime dateTimeUtc( QDate( 2026, 1, 2 ), QTime( 3, 4, 5 ), QTimeZone::UTC );
  QVERIFY( ImageUtils::writeGpsAndTimestamp( path, dateTimeUtc, 48.9999989, 17.0 ) );

  const std::unique_ptr image( Exiv2::ImageFactory::open( path.toStdString() ) );
  image->readMetadata();
  Exiv2::ExifData &exifData = image->exifData();

  QCOMPARE( exifData["Exif.GPSInfo.GPSLatitude"].toRational( 0 ).first, 49 );
  QCOMPARE( exifData["Exif.GPSInfo.GPSLatitude"].toRational( 1 ).first, 0 );
  QCOMPARE( exifData["Exif.GPSInfo.GPSLatitude"].toRational( 2 ).first, 0 );
}

void TestImageUtils::testCreateBlankImage()
{
  const QTemporaryDir dir;
  QVERIFY( dir.isValid() );
  const QString path = dir.filePath( QStringLiteral( "project/signature.png" ) );

  QVERIFY( !ImageUtils::createBlankImage( path, 0, 100 ) );

  // the missing directory is created
  QVERIFY( ImageUtils::createBlankImage( path, 300, 200 ) );
  const QImage image( path );
  QCOMPARE( image.size(), QSize( 300, 200 ) );
  QCOMPARE( image.pixelColor( 150, 100 ), QColor( Qt::white ) );
}

void TestImageUtils::testCropToContent()
{
  const QTemporaryDir dir;
  QVERIFY( dir.isValid() );
  const QString path = dir.filePath( QStringLiteral( "signature.png" ) );

  QVERIFY( ImageUtils::createBlankImage( path, 1000, 800 ) );

  // nothing drawn, nothing to crop to
  QVERIFY( !ImageUtils::cropToContent( path ) );

  QImage image( path );
  QPainter painter( &image );
  painter.fillRect( QRect( 100, 600, 200, 100 ), Qt::black );
  painter.end();
  QVERIFY( image.save( path ) );

  QVERIFY( ImageUtils::cropToContent( path ) );

  // the content plus a padding of a twentieth of its larger side
  const QImage cropped( path );
  QCOMPARE( cropped.size(), QSize( 220, 120 ) );
  QCOMPARE( cropped.pixelColor( 5, 5 ), QColor( Qt::white ) );
  QCOMPARE( cropped.pixelColor( 110, 60 ), QColor( Qt::black ) );
}
