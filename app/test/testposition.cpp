/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/
#include "testposition.h"

#include <QObject>
#include <QApplication>
#include <QScreen>
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTimeZone>
#include <QPointer>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include "qgsapplication.h"
#include "appsettings.h"
#include "coreutils.h"
#include "position/positionkit.h"
#include "position/providers/simulatedpositionprovider.h"

#if WITH_BLUETOOTH_PROVIDERS
#include "position/providers/bluetoothpositionprovider.h"
#endif

#include "position/providers/internalpositionprovider.h"
#include "position/providers/positionprovidersmodel.h"
#include "position/mapposition.h"
#include "position/tracking/desktoptrackingprovider.h"
#include "position/tracking/interruptionclassifier.h"
#include "position/tracking/trackingcontroller.h"
#include "position/tracking/trackingrules.h"
#include "position/tracking/trackingstore.h"

#include "testutils.h"

#include "inputmapcanvasmap.h"
#include "qgsvectorlayer.h"

TestPosition::TestPosition( PositionKit *kit, QObject *parent ) : QObject( parent )
{
  positionKit = kit;
}

void TestPosition::init()
{
  qRegisterMetaType< GeoPosition >( "GeoPosition" );
  qRegisterMetaType< AbstractPositionProvider::State >( "State" );
  qRegisterMetaType< QgsPoint >( "QgsPoint" );

  positionKit->setPositionProvider( nullptr );
}

void TestPosition::simulatedPosition()
{
  QVERIFY( !positionKit->positionProvider() );

  SimulatedPositionProvider *simulatedProvider = new SimulatedPositionProvider( *positionKit->mPositionTransformer, -92.36, 38.93, 0 );

  positionKit->setPositionProvider( simulatedProvider ); // ownership of provider is passed to positionkit

  QVERIFY( positionKit->positionProvider() );
  simulatedProvider = nullptr;

  QSignalSpy positionKitSpy( positionKit, &PositionKit::positionChanged );
  bool hasPositionChanged = positionKitSpy.wait( 2000 );

  QVERIFY( hasPositionChanged );
  QVERIFY( positionKit->hasPosition() );

  COMPARENEAR( positionKit->positionCoordinate().y(), 38.93, 1e-4 );
  QVERIFY( positionKit->horizontalAccuracy() >= 0 );
  QVERIFY( positionKit->satellitesVisible() >= 0 );
  QVERIFY( positionKit->satellitesUsed() >= 0 );

  SimulatedPositionProvider *simulatedProvider2 = new SimulatedPositionProvider( *positionKit->mPositionTransformer, 90.36, 33.93, 0 );

  // position kit ignores new provider if it is the same type and id, so delete the previous one first
  positionKit->setPositionProvider( nullptr ); // deletes the first provider
  positionKit->setPositionProvider( simulatedProvider2 );
  simulatedProvider2 = nullptr;

  hasPositionChanged = positionKitSpy.wait( 2000 );

  QVERIFY( hasPositionChanged );
  QVERIFY( positionKit->hasPosition() );
  COMPARENEAR( positionKit->positionCoordinate().y(), 33.93, 1e-4 );

  positionKit->stopUpdates();

  positionKit->setPositionProvider( nullptr );
  QVERIFY( !positionKit->positionProvider() );
}

#if WITH_BLUETOOTH_PROVIDERS

void TestPosition::testBluetoothProviderConnection()
{
  BluetoothPositionProvider *btProvider = new BluetoothPositionProvider( "AA:AA:AA:AA:00:00", "testBluetoothProvider", *positionKit->mPositionTransformer );

  positionKit->setPositionProvider( btProvider ); // positionKit takes ownership of this provider

  AbstractPositionProvider *pkProvider = positionKit->positionProvider();

  // let's make sure that we have correct provider assigned
  QCOMPARE( "testBluetoothProvider", btProvider->name() );
  QCOMPARE( "testBluetoothProvider", pkProvider->name() );
  QCOMPARE( "AA:AA:AA:AA:00:00", btProvider->id() );
  QCOMPARE( "AA:AA:AA:AA:00:00", pkProvider->id() );
  QCOMPARE( "external_bt", btProvider->type() );
  QCOMPARE( "external_bt", pkProvider->type() );

  //
  // let's continue with BT instance,
  // grab it's socket
  //

  QBluetoothSocket *socket = btProvider->socket();

  // emit different signals on the socket and test if the internal state of out provider changes accordingly

  QSignalSpy providerSpy( btProvider, &AbstractPositionProvider::stateChanged );

  emit socket->errorOccurred( QBluetoothSocket::SocketError::NetworkError );
  QCOMPARE( AbstractPositionProvider::NoConnection, btProvider->state() );

  emit socket->stateChanged( QBluetoothSocket::SocketState::ConnectingState );
  QCOMPARE( AbstractPositionProvider::Connecting, btProvider->state() );
  QVERIFY( providerSpy.count() > 0 );

  emit socket->stateChanged( QBluetoothSocket::SocketState::ConnectedState );
  QCOMPARE( AbstractPositionProvider::Connected, btProvider->state() );
  QVERIFY( providerSpy.count() > 1 );

  emit socket->stateChanged( QBluetoothSocket::SocketState::UnconnectedState );
  QCOMPARE( AbstractPositionProvider::NoConnection, btProvider->state() );
  QCOMPARE( "Could not connect to device, not paired", btProvider->stateMessage() );
  QVERIFY( providerSpy.count() > 2 );

  // position kit should have its position invalidated
  QVERIFY( !positionKit->hasPosition() );

  //
  // test reconnection logic
  //
  // these are more like approximations ..
  // no one knows how long it takes to reconnect (from connecting -> connected or no connection)
  // we will rather focus on if sufficient number of signals were called with correct arguments
  //

  providerSpy.clear();

  // each second a new message should be emitted to indicate timeout
  QSignalSpy providerCountdownSpy( btProvider, &AbstractPositionProvider::stateMessageChanged );

  btProvider->startReconnectionTime();

  // countdown should emit at least 3 message changed signals -> 3,2,1 + message Connecting ... (optionally NoConnection)

  // non-blocking wait
  QEventLoop loop;
  QTimer t;
  t.connect( &t, &QTimer::timeout, &loop, &QEventLoop::quit );
  t.start( 5000 );
  loop.exec();

  QVERIFY( providerCountdownSpy.count() > 3 );

  // state should have changed to WaitingToReconnect and Connecting ... (optionally NoConnection)
  QVERIFY( providerSpy.count() >= 2 );

  // let's inspect if there really were correct states
  bool foundWaitingState = false;
  bool foundConnectingState = false;
  for ( const auto &signal : providerSpy )
  {
    if ( signal.at( 0 ).value<AbstractPositionProvider::State>() == AbstractPositionProvider::WaitingToReconnect )
    {
      foundWaitingState = true;
    }
    if ( signal.at( 0 ).value<AbstractPositionProvider::State>() == AbstractPositionProvider::Connecting )
    {
      foundConnectingState = true;
    }
  }

  QVERIFY( foundWaitingState );
  QVERIFY( foundConnectingState );
}

void TestPosition::testBluetoothProviderPosition()
{
  //
  // read nmea sentences from test file and make sure that position kit has correct position
  // NOTE: If you want to read NMEA sentences from file, make sure that files has CRLF line endings!
  //

  BluetoothPositionProvider *btProvider = new BluetoothPositionProvider( "AA:AA:FF:AA:00:10", "testBluetoothProvider", *positionKit->mPositionTransformer );

  positionKit->setPositionProvider( btProvider ); // positionKit takes ownership of this provider

  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation position = parser.parseNmeaString( miniNmeaFile.readAll() );
  emit btProvider->positionChanged( GeoPosition::fromQgsGpsInformation( position ) );

  // test if position kit has correct information
  QVERIFY( qgsDoubleNear( positionKit->latitude(), 48.10305 ) );
  QVERIFY( qgsDoubleNear( positionKit->longitude(), 17.1064 ) );
  QVERIFY( std::isnan( positionKit->horizontalAccuracy() ) );
  QVERIFY( std::isnan( positionKit->verticalAccuracy() ) );
  QCOMPARE( positionKit->altitude() + positionKit->antennaHeight(), 171.3 );
  QCOMPARE( positionKit->speed(), -1 );
  QCOMPARE( positionKit->hdop(), -1 );
  QCOMPARE( positionKit->fix(), "GPS fix, no correction data" );

  // let's invalidate previous data
  emit btProvider->positionChanged( GeoPosition() );

  // full file contains position, accuracy, fix, speed, hdop and similar
  QString fullNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_full.txt";
  QFile fullNmeaFile( fullNmeaPositionFilePath );
  fullNmeaFile.open( QFile::ReadOnly );

  QVERIFY( fullNmeaFile.isOpen() );

  position = parser.parseNmeaString( fullNmeaFile.readAll() );
  emit btProvider->positionChanged( GeoPosition::fromQgsGpsInformation( position ) );

  // test if position kit has correct information
  QCOMPARE( positionKit->latitude(), 48.10313552 );
  QVERIFY( qgsDoubleNear( positionKit->longitude(), 17.1059, 0.0001 ) );
  QVERIFY( qgsDoubleNear( positionKit->horizontalAccuracy(), 0.0257, 0.0001 ) );
  QCOMPARE( positionKit->verticalAccuracy(), 0.041 );
  QCOMPARE( positionKit->altitude() + positionKit->antennaHeight(), 153.026 );
  QCOMPARE( positionKit->speed(), 0.05 );
  QCOMPARE( positionKit->hdop(), 3.2 );
  QVERIFY( positionKit->satellitesUsed() > 3 );
  QCOMPARE( positionKit->fix(), "RTK float" );
  QCOMPARE( positionKit->lastRead(), QDateTime().fromString( "2022-01-31T12:17:17Z", Qt::ISODate ) );
}

#endif

void TestPosition::testPositionProviderKeysInSettings()
{
  //
  // Look to QSettings to see if the keys are being correctly saved and read
  //

  QSettings rawSettings;
  rawSettings.remove( AppSettings::POSITION_PROVIDERS_GROUP ); // make sure nothing is there from previous tests

#if WITH_BLUETOOTH_PROVIDERS
  positionKit->setPositionProvider( positionKit->constructProvider( "external_bt", "AA:BB:CC:DD:EE:FF", "testProviderA" ) );

  QCOMPARE( positionKit->positionProvider()->id(), "AA:BB:CC:DD:EE:FF" );
  QCOMPARE( positionKit->positionProvider()->name(), "testProviderA" );
  QCOMPARE( positionKit->positionProvider()->type(), "external_bt" );

  QCOMPARE( rawSettings.value( CoreUtils::QSETTINGS_APP_GROUP_NAME + "/activePositionProviderId" ).toString(), "AA:BB:CC:DD:EE:FF" );
#endif

  positionKit->setPositionProvider( positionKit->constructProvider( "internal", "devicegps" ) );

  QCOMPARE( rawSettings.value( CoreUtils::QSETTINGS_APP_GROUP_NAME + "/activePositionProviderId" ).toString(), "devicegps" );

  // even without appSettings provider model should have two items in desktop build: simulated and internal provider
  PositionProvidersModel providersModel;
  AppSettings appSettings;

  QCOMPARE( providersModel.rowCount(), 2 );
  QCOMPARE( providersModel.data( providersModel.index( 0 ), PositionProvidersModel::ProviderId ), "devicegps" );
  QCOMPARE( providersModel.data( providersModel.index( 1 ), PositionProvidersModel::ProviderId ), "simulated" );

  providersModel.setAppSettings( &appSettings );
  providersModel.addProvider( "testProviderB", "AA:00:11:22:23:44", "external_bt" );
  providersModel.addProvider( "testProviderC", "localhost:9000", "external_ip" );

  // app settings should have two saved providers - testProviderB & testProviderC
  QVariantList providers = appSettings.savedPositionProviders();

  QCOMPARE( providers.count(), 2 ); // we have two (external) providers
  QCOMPARE( providers.at( 0 ).toList().count(), 3 ); // the provider has two properties

  QVariantList providerData = providers.at( 0 ).toList();
  QCOMPARE( providerData.at( 0 ).toString(), "testProviderB" );
  QCOMPARE( providerData.at( 1 ).toString(), "AA:00:11:22:23:44" );
  QCOMPARE( providerData.at( 2 ).toString(), "external_bt" );

  providerData = providers.at( 1 ).toList();
  QCOMPARE( providerData.at( 0 ).toString(), "testProviderC" );
  QCOMPARE( providerData.at( 1 ).toString(), "localhost:9000" );
  QCOMPARE( providerData.at( 2 ).toString(), "external_ip" );

  // remove that provider
  providersModel.removeProvider( "AA:00:11:22:23:44" );
  providersModel.removeProvider( "localhost:9000" );

  providers = appSettings.savedPositionProviders();

  QVERIFY( providers.isEmpty() );
}

void TestPosition::testMapPosition()
{
  //
  // Test if map canvas properties (position on map) change when extent changes
  //

  // Create map settings
  QgsCoordinateReferenceSystem crsGPS = QgsCoordinateReferenceSystem::fromEpsgId( 5514 );
  QVERIFY( crsGPS.authid() == "EPSG:5514" );

  QgsRectangle extent = QgsRectangle( -120, 23, -82, 47 );
  InputMapCanvasMap canvas;

  QgsVectorLayer *tempLayer = new QgsVectorLayer( QStringLiteral( "Point?crs=epsg:5514" ), QStringLiteral( "vl" ), QStringLiteral( "memory" ) );
  QVERIFY( tempLayer->isValid() );

  InputMapSettings *ms = canvas.mapSettings();
  ms->setDestinationCrs( crsGPS );
  ms->setExtent( extent );
  ms->setOutputSize( QSize( 1000, 500 ) );
  ms->setLayers( QList<QgsMapLayer *>() << tempLayer );

  // Create position kit provider
  SimulatedPositionProvider *provider = new SimulatedPositionProvider( *positionKit->mPositionTransformer, 17.1, 48.1, 0 );
  positionKit->setPositionProvider( provider );

  // Create MapPosition
  MapPosition mapPosition;

  QVERIFY( mapPosition.mapPosition().isEmpty() );

  mapPosition.setMapSettings( ms );
  mapPosition.setPositionKit( positionKit );

  // Let's give simulated provider some time to generate first location
  QSignalSpy positionUpdateSpy( provider, &AbstractPositionProvider::positionChanged );
  positionUpdateSpy.wait( 5000 );

  QVERIFY( !mapPosition.mapPosition().isEmpty() );

  QgsPoint oldmappos = mapPosition.mapPosition();

  QSignalSpy mpSpy( &mapPosition, &MapPosition::mapPositionChanged );

  // Change extent and see if map position changes
  ms->setExtent( QgsRectangle( -120, 23, -82, 40 ) );

  QVERIFY( mpSpy.isEmpty() ); // changing extent does not change position printed on map
  QVERIFY( mapPosition.mapPosition() == oldmappos );

  // Now let's assign a not stationary provider
  positionKit->setPositionProvider( nullptr );
  SimulatedPositionProvider *provider2 = new SimulatedPositionProvider( *positionKit->mPositionTransformer, 15.1, 48.1, 1, 500 );
  positionKit->setPositionProvider( provider2 );

  QSignalSpy positionUpdateSpy2( provider2, &AbstractPositionProvider::positionChanged );
  positionUpdateSpy2.wait( 5000 );

  QVERIFY( !positionUpdateSpy2.isEmpty() );
  QVERIFY( mapPosition.mapPosition() != oldmappos );
}

void TestPosition::testPositionTransformerAndroidPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer disabledTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, true, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation position = parser.parseNmeaString( miniNmeaFile.readAll() );
  GeoPosition geoPosition = GeoPosition::fromQgsGpsInformation( position );

  QVERIFY( qgsDoubleNear( geoPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.longitude, 17.1064 ) );
  QCOMPARE( geoPosition.elevation, 171.3 );
  QCOMPARE( geoPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
#else
  GeoPosition geoPosition;
  geoPosition.latitude = 48.10305;
  geoPosition.longitude = 17.1064;
  geoPosition.elevation = 171.3;
#endif

  // transform with transformation disabled, but position is not mocked (real positions are always transformed)
  GeoPosition newPosition = disabledTransformer.processAndroidPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 127.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );

  // transform with transformation disabled, position is mocked (mocked positions are passed through)
  geoPosition.isMock = true;
  newPosition = disabledTransformer.processAndroidPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );

  // transform with transformation enabled, position is mocked
  newPosition = positionTransformer.processAndroidPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 127.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
}

void TestPosition::testPositionTransformerBluetoothPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer disabledTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, true, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation position = parser.parseNmeaString( miniNmeaFile.readAll() );
  GeoPosition geoPosition = GeoPosition::fromQgsGpsInformation( position );

  QVERIFY( qgsDoubleNear( geoPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.longitude, 17.1064 ) );
  QCOMPARE( geoPosition.elevation, 171.3 );
  QCOMPARE( geoPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
#else
  GeoPosition geoPosition;
  geoPosition.latitude = 48.10305;
  geoPosition.longitude = 17.1064;
  geoPosition.elevation = 171.3;
#endif

  // transform with transformation enabled and missing elevation separation (no-op without elevation_diff)
  GeoPosition newPosition = positionTransformer.processBluetoothPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );

  // transform with transformation disabled and missing elevation separation
  newPosition = disabledTransformer.processBluetoothPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );

  // transform with transformation disabled and elevation separation (passes through as-is)
  geoPosition.elevation_diff = 40;
  newPosition = disabledTransformer.processBluetoothPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, 40 );

  // transform with transformation enabled and elevation separation
  newPosition = positionTransformer.processBluetoothPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 167.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
}

void TestPosition::testPositionTransformerInternalAndroidPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation qgsPosition = parser.parseNmeaString( miniNmeaFile.readAll() );
  QGeoCoordinate positionCoordinate( qgsPosition.latitude, qgsPosition.longitude, qgsPosition.elevation );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );

  QVERIFY( qgsDoubleNear( geoPosition.coordinate().latitude(), 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.coordinate().longitude(), 17.1064 ) );
  QCOMPARE( geoPosition.coordinate().altitude(), 171.3 );
#else
  QGeoCoordinate positionCoordinate( 48.10305, 17.1064, 171.3 );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );
#endif

  GeoPosition newPosition = positionTransformer.processInternalAndroidPosition( geoPosition );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 127.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
}

void TestPosition::testPositionTransformerInternalIosPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, true, QgsCoordinateTransformContext() );
  PositionTransformer disabledTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation qgsPosition = parser.parseNmeaString( miniNmeaFile.readAll() );
  QGeoCoordinate positionCoordinate( qgsPosition.latitude, qgsPosition.longitude, qgsPosition.elevation );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );

  QVERIFY( qgsDoubleNear( geoPosition.coordinate().latitude(), 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.coordinate().longitude(), 17.1064 ) );
  QCOMPARE( geoPosition.coordinate().altitude(), 171.3 );
#else
  QGeoCoordinate positionCoordinate( 48.10305, 17.1064, 171.3 );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );
#endif

  // ellipsoid elevation
  geoPosition.setAttribute( QGeoPositionInfo::VerticalSpeed, 1 );
  // position is not mocked and ellipsoid
  GeoPosition newPosition = positionTransformer.processInternalIosPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.elevation, 127.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
  QVERIFY( !newPosition.isMock );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::VerticalSpeed ) );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::MagneticVariation ) );


  // position is not mocked and not ellipsoid
  newPosition = positionTransformer.processInternalIosPosition( geoPosition );

  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
  QVERIFY( !newPosition.isMock );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::VerticalSpeed ) );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::MagneticVariation ) );

  // mocked
  geoPosition.setAttribute( QGeoPositionInfo::MagneticVariation, 1 );
  // transform with transformation enabled, position is mocked and orthometric
  newPosition = positionTransformer.processInternalIosPosition( geoPosition );

  QCOMPARE( newPosition.elevation, 127.53574931171875 );
  QCOMPARE( newPosition.elevation_diff, 43.764250688281265 );
  QVERIFY( newPosition.isMock );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::MagneticVariation ) );


  // ellipsoid elevation
  geoPosition.setAttribute( QGeoPositionInfo::VerticalSpeed, 1 );
  // mocked
  geoPosition.setAttribute( QGeoPositionInfo::MagneticVariation, 1 );
  // transform with transformation disabled, position is mocked and ellipsoid (passed through as-is)
  newPosition = disabledTransformer.processInternalIosPosition( geoPosition );

  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
  QVERIFY( newPosition.isMock );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::VerticalSpeed ) );
  QVERIFY( !geoPosition.hasAttribute( QGeoPositionInfo::MagneticVariation ) );

}

void TestPosition::testPositionTransformerInternalDesktopPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation qgsPosition = parser.parseNmeaString( miniNmeaFile.readAll() );
  QGeoCoordinate positionCoordinate( qgsPosition.latitude, qgsPosition.longitude, qgsPosition.elevation );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );

  QVERIFY( qgsDoubleNear( geoPosition.coordinate().latitude(), 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.coordinate().longitude(), 17.1064 ) );
  QCOMPARE( geoPosition.coordinate().altitude(), 171.3 );
#else
  QGeoCoordinate positionCoordinate( 48.10305, 17.1064, 171.3 );
  QGeoPositionInfo geoPosition( positionCoordinate, QDateTime::currentDateTimeUtc() );
#endif

  GeoPosition newPosition = positionTransformer.processInternalDesktopPosition( geoPosition );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 171.3 ) );
}

void TestPosition::testPositionTransformerNetworkPosition()
{
// prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer passThroughTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, true, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation position = parser.parseNmeaString( miniNmeaFile.readAll() );
  GeoPosition geoPosition = GeoPosition::fromQgsGpsInformation( position );

  QVERIFY( qgsDoubleNear( geoPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.longitude, 17.1064 ) );
  QCOMPARE( geoPosition.elevation, 171.3 );
  QCOMPARE( geoPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
#else
  GeoPosition geoPosition;
  geoPosition.latitude = 48.10305;
  geoPosition.longitude = 17.1064;
  geoPosition.elevation = 171.3;
#endif

  // transform with pass through disabled and missing elevation separation
  GeoPosition newPosition = positionTransformer.processNetworkPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );

  // transform with pass through enabled and missing elevation separation
  newPosition = passThroughTransformer.processNetworkPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );

  // transform with pass through enabled and elevation separation
  geoPosition.elevation_diff = 40;
  newPosition = passThroughTransformer.processNetworkPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QCOMPARE( newPosition.elevation, 171.3 );
  QCOMPARE( newPosition.elevation_diff, 40 );

  // transform with pass through disabled and elevation separation
  newPosition = positionTransformer.processNetworkPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( newPosition.longitude, 17.1064 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation, 167.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
}

void TestPosition::testPositionTransformerSimulatedPosition()
{
  // prepare position transformers
  // WGS84 + ellipsoid
  QgsCoordinateReferenceSystem ellipsoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 4979 );
  // WGS84 + EGM96
  QgsCoordinateReferenceSystem geoidHeightCrs = QgsCoordinateReferenceSystem::fromEpsgId( 9707 );
  PositionTransformer positionTransformer( ellipsoidHeightCrs, geoidHeightCrs, false, QgsCoordinateTransformContext() );

#if WITH_BLUETOOTH_PROVIDERS
  // mini file contains only minimal info like position and date
  QString miniNmeaPositionFilePath = TestUtils::testDataDir() + "/position/nmea_petrzalka_mini.txt";
  QFile miniNmeaFile( miniNmeaPositionFilePath );
  miniNmeaFile.open( QFile::ReadOnly );

  QVERIFY( miniNmeaFile.isOpen() );

  NmeaParser parser;
  QgsGpsInformation position = parser.parseNmeaString( miniNmeaFile.readAll() );
  GeoPosition geoPosition = GeoPosition::fromQgsGpsInformation( position );

  QVERIFY( qgsDoubleNear( geoPosition.latitude, 48.10305 ) );
  QVERIFY( qgsDoubleNear( geoPosition.longitude, 17.1064 ) );
  QCOMPARE( geoPosition.elevation, 171.3 );
  QCOMPARE( geoPosition.elevation_diff, std::numeric_limits<double>::quiet_NaN() );
#else
  GeoPosition geoPosition;
  geoPosition.latitude = 48.10305;
  geoPosition.longitude = 17.1064;
  geoPosition.elevation = 171.3;
#endif

  GeoPosition newPosition = positionTransformer.processSimulatedPosition( geoPosition );

  QVERIFY( qgsDoubleNear( newPosition.elevation, 127.53574931171875 ) );
  QVERIFY( qgsDoubleNear( newPosition.elevation_diff, 43.764250688281265 ) );
}

#if WITH_TRIMBLE_PROVIDERS
#include "position/providers/trimblepositionprovider.h"
#include "appsettings.h"

void TestPosition::testTrimbleMessageParser()
{
  // Full LocationV2DataMessage sample
  const QString json = QStringLiteral(
                         R"({
      "latitude": 48.123456,
      "longitude": 17.654321,
      "altitude": 150.5,
      "hdop": 0.8,
      "satellites": 12,
      "totalSatInUse": 10,
      "diffStatus": 4,
      "antennaHeight": 1.234,
      "targetReferenceFrameName": "ITRF2014",
      "targetReferenceFrameEpoch": 2010.0
    })" );

  GeoPosition pos = TrimblePositionProvider::parseLocationMessage( json );

  QVERIFY( qgsDoubleNear( pos.latitude, 48.123456 ) );
  QVERIFY( qgsDoubleNear( pos.longitude, 17.654321 ) );
  QVERIFY( qgsDoubleNear( pos.elevation, 150.5 ) );
  QVERIFY( qgsDoubleNear( pos.hdop, 0.8 ) );
  QCOMPARE( pos.satellitesVisible, 12 );
  QCOMPARE( pos.satellitesUsed, 10 );
  QCOMPARE( pos.qualityIndicator, QgsGpsInformation::QualityIndicator::RTK );
  QVERIFY( qgsDoubleNear( pos.antennaHeight, 1.234 ) );
  QVERIFY( pos.antennaHeightApplied );

  // Null / missing fields should not crash
  const QString emptyJson = QStringLiteral( "{}" );
  GeoPosition emptyPos = TrimblePositionProvider::parseLocationMessage( emptyJson );
  QVERIFY( !emptyPos.hasValidPosition() );

  // Malformed JSON
  const QString badJson = QStringLiteral( "not json at all" );
  GeoPosition badPos = TrimblePositionProvider::parseLocationMessage( badJson );
  QVERIFY( !badPos.hasValidPosition() );
}

void TestPosition::testTrimbleFrameResolver()
{
  // Known frames should resolve to valid CRS
  QgsCoordinateReferenceSystem wgs84 = TrimblePositionProvider::resolveFrame( QStringLiteral( "WGS84" ), 0 );
  QVERIFY( wgs84.isValid() );
  QCOMPARE( wgs84.authid(), QStringLiteral( "EPSG:4979" ) );

  QgsCoordinateReferenceSystem itrf2014 = TrimblePositionProvider::resolveFrame( QStringLiteral( "ITRF2014" ), 2010.0 );
  QVERIFY( itrf2014.isValid() );
  QCOMPARE( itrf2014.authid(), QStringLiteral( "EPSG:7912" ) );
  QVERIFY( qgsDoubleNear( itrf2014.coordinateEpoch(), 2010.0 ) );

  QgsCoordinateReferenceSystem etrs89 = TrimblePositionProvider::resolveFrame( QStringLiteral( "ETRS89" ), 0 );
  QVERIFY( etrs89.isValid() );
  QCOMPARE( etrs89.authid(), QStringLiteral( "EPSG:4936" ) );

  // Unknown frame → WGS84 fallback
  QgsCoordinateReferenceSystem unknown = TrimblePositionProvider::resolveFrame( QStringLiteral( "SomeUnknownDatum2099" ), 0 );
  QVERIFY( unknown.isValid() );
  QCOMPARE( unknown.authid(), QStringLiteral( "EPSG:4979" ) );

  // Empty frame → WGS84 default
  QgsCoordinateReferenceSystem empty = TrimblePositionProvider::resolveFrame( QString(), 0 );
  QVERIFY( empty.isValid() );
  QCOMPARE( empty.authid(), QStringLiteral( "EPSG:4979" ) );
}

void TestPosition::testTrimbleAntennaHeight()
{
  // Provider-supplied antenna height: display from GeoPosition, apply 0
  GeoPosition trimblePos;
  trimblePos.antennaHeight = 1.5;
  trimblePos.antennaHeightApplied = true;

  positionKit->parsePositionUpdate( trimblePos );
  QVERIFY( qgsDoubleNear( positionKit->antennaHeight(), 1.5 ) );
  QVERIFY( qgsDoubleNear( positionKit->antennaHeightToApply(), 0.0 ) );
  QVERIFY( positionKit->antennaHeightApplied() );

  // Normal provider (no antennaHeight from stream): display from AppSettings, apply AppSettings value
  GeoPosition normalPos;
  normalPos.antennaHeight = -1; // not provided
  normalPos.antennaHeightApplied = false;

  const double savedHeight = positionKit->appSettings() ? positionKit->appSettings()->gpsAntennaHeight() : 0.0;
  positionKit->parsePositionUpdate( normalPos );
  QVERIFY( qgsDoubleNear( positionKit->antennaHeight(), savedHeight ) );
  QVERIFY( qgsDoubleNear( positionKit->antennaHeightToApply(), savedHeight ) );
  QVERIFY( !positionKit->antennaHeightApplied() );
}
#endif // WITH_TRIMBLE_PROVIDERS

// ---------------------------------------------------------------------------
// Position tracking v2
// ---------------------------------------------------------------------------

namespace
{
  using namespace Tracking;

  //! Time source the tests move by hand
  struct ManualClock
  {
    QDateTime now = QDateTime( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );

    Clock clock()
    {
      return [this]() { return now; };
    }

    void advanceSecs( int secs ) { now = now.addSecs( secs ); }
  };

  Fix makeFix( const QDateTime &time, double lon, double lat, std::optional<double> hAcc = 5.0 )
  {
    Fix fix;
    fix.time = time;
    fix.longitude = lon;
    fix.latitude = lat;
    fix.ellipsoidalHeight = 200.0;
    fix.horizontalAccuracy = hAcc;
    fix.verticalAccuracy = hAcc.has_value() ? std::optional<double>( *hAcc * 1.5 ) : std::nullopt;
    fix.speed = 1.2;
    return fix;
  }

  EventRecord trackingEvent( EventType type, EventOrigin origin = EventOrigin::App )
  {
    EventRecord e;
    e.type = type;
    e.origin = origin;
    return e;
  }

  //! Runs a statement directly on the file, outside TrackingStore; returns the SQLite result code
  int rawExec( const QString &path, const QString &sql )
  {
    sqlite3 *db = nullptr;
    if ( sqlite3_open_v2( path.toUtf8().constData(), &db, SQLITE_OPEN_READWRITE, nullptr ) != SQLITE_OK )
    {
      sqlite3_close( db );
      return SQLITE_CANTOPEN;
    }
    const int rc = sqlite3_exec( db, sql.toUtf8().constData(), nullptr, nullptr, nullptr );
    sqlite3_close( db );
    return rc;
  }

  //! Reads one text value directly from the file, outside TrackingStore
  QString rawQuery( const QString &path, const QString &sql )
  {
    sqlite3 *db = nullptr;
    QString result;
    if ( sqlite3_open_v2( path.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr ) == SQLITE_OK )
    {
      sqlite3_stmt *stmt = nullptr;
      if ( sqlite3_prepare_v2( db, sql.toUtf8().constData(), -1, &stmt, nullptr ) == SQLITE_OK && sqlite3_step( stmt ) == SQLITE_ROW )
      {
        const char *text = reinterpret_cast<const char *>( sqlite3_column_text( stmt, 0 ) );
        result = text ? QString::fromUtf8( text ) : QString();
      }
      sqlite3_finalize( stmt );
    }
    sqlite3_close( db );
    return result;
  }

  QStringList eventTypes( const TrackingStore &store, qint64 sessionId )
  {
    QStringList types;
    for ( const Event &e : store.eventsOf( sessionId ) )
      types << e.type;
    return types;
  }

  SimulatedTrackSource::Settings testSourceSettings( quint32 seed = 42 )
  {
    SimulatedTrackSource::Settings settings;
    settings.useTimer = false;
    settings.seed = seed;
    return settings;
  }

  //! A tracking provider that never comes up, like an Android service that failed to start
  class NeverStartingTrackingProvider : public AbstractTrackingProvider
  {
    public:
      QString name() const override { return QStringLiteral( "never-starting" ); }
      bool start( qint64 ) override { return false; }
      bool pause( EventOrigin ) override { return false; }
      bool resume( EventOrigin ) override { return false; }
      bool stop( EventOrigin ) override { return false; }
      bool isAlive() const override { return false; }
  };

  //! A tracking provider that confirms a stop later, like one running in another process or thread
  class DelayedStopTrackingProvider : public AbstractTrackingProvider
  {
    public:
      explicit DelayedStopTrackingProvider( std::unique_ptr<DesktopTrackingProvider> inner )
        : mInner( std::move( inner ) )
      {
      }

      QString name() const override { return QStringLiteral( "delayed-stop" ); }
      bool start( qint64 sessionId ) override { return mInner->start( sessionId ); }
      bool pause( EventOrigin origin ) override { return mInner->pause( origin ); }
      bool resume( EventOrigin origin ) override { return mInner->resume( origin ); }
      bool isAlive() const override { return mInner->isAlive(); }

      bool stop( EventOrigin origin ) override
      {
        DesktopTrackingProvider *inner = mInner.get();
        QTimer::singleShot( 200, inner, [inner, origin]() { inner->stop( origin ); } );
        return true;
      }

    private:
      std::unique_ptr<DesktopTrackingProvider> mInner;
  };

  //! A tracking provider that refuses to stop and writes nothing, like one whose state write failed
  class RefusingStopTrackingProvider : public AbstractTrackingProvider
  {
    public:
      explicit RefusingStopTrackingProvider( std::unique_ptr<DesktopTrackingProvider> inner )
        : mInner( std::move( inner ) )
      {
      }

      QString name() const override { return QStringLiteral( "refusing-stop" ); }
      bool start( qint64 sessionId ) override { return mInner->start( sessionId ); }
      bool pause( EventOrigin origin ) override { return mInner->pause( origin ); }
      bool resume( EventOrigin origin ) override { return mInner->resume( origin ); }
      bool stop( EventOrigin ) override { return false; }
      bool isAlive() const override { return mInner->isAlive(); }

      DesktopTrackingProvider *inner() const { return mInner.get(); }

    private:
      std::unique_ptr<DesktopTrackingProvider> mInner;
  };

  struct SharedFix
  {
    int stretch;
    int timeOffsetSecs;
    double lon;
    double lat;
    double hAcc; // NaN = missing
    bool expectedKept;
    double expectedDistance;
  };
}

Q_DECLARE_METATYPE( QVector<SharedFix> )

TrackingController::ProviderFactory TestPosition::desktopFactory( const QString &path, const Tracking::Clock &clock, QPointer<DesktopTrackingProvider> &created )
{
  return [path, clock, &created]()
  {
    auto provider = std::make_unique<DesktopTrackingProvider>( path, testSourceSettings(), clock );
    provider->source()->skip( static_cast<int>( testSourceSettings().startTime.secsTo( clock() ) ) ); // align step times with the clock
    created = provider.get();
    return provider;
  };
}

void TestPosition::stepProvider( DesktopTrackingProvider *provider, QDateTime &clockNow, int count )
{
  for ( int i = 0; i < count; ++i )
  {
    provider->source()->step( 1 );
    clockNow = clockNow.addSecs( 1 );
  }
}

void TestPosition::testTrackingStoreSchema()
{
  QTemporaryDir dir;
  QVERIFY( dir.isValid() );

  // a missing directory and file are created, with the schema and its version in one go
  const QString path = dir.filePath( QStringLiteral( "missing/tracking/tracking.db" ) );
  {
    TrackingStore store;
    QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
    QVERIFY( QFile::exists( path ) );
    QCOMPARE( store.schemaVersion(), TrackingStore::SCHEMA_VERSION );
    QVERIFY( store.createSession( QStringLiteral( "project" ), QStringLiteral( "layer" ), QDateTime::currentDateTimeUtc() ) > 0 );
  }
  QCOMPARE( rawQuery( path, QStringLiteral( "PRAGMA journal_mode" ) ), QStringLiteral( "wal" ) );
  QCOMPARE( rawQuery( path, QStringLiteral( "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table'" ) ), QStringLiteral( "4" ) );

  // reopening an existing file changes nothing
  {
    TrackingStore store;
    QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
    QVERIFY( store.openSession().has_value() );
    QCOMPARE( store.schemaVersion(), TrackingStore::SCHEMA_VERSION );
  }

  // two connections opening a new file at the same time: both succeed, the schema is created once
  {
    const QString concurrentPath = dir.filePath( QStringLiteral( "concurrent/tracking.db" ) );
    auto openStore = [concurrentPath]()
    {
      TrackingStore store;
      const TrackingStore::OpenResult result = store.open( concurrentPath );
      return result == TrackingStore::OpenResult::Opened && store.schemaVersion() == TrackingStore::SCHEMA_VERSION;
    };
    QFuture<bool> first = QtConcurrent::run( openStore );
    QFuture<bool> second = QtConcurrent::run( openStore );
    QVERIFY( first.result() );
    QVERIFY( second.result() );
    QCOMPARE( rawQuery( concurrentPath, QStringLiteral( "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table'" ) ), QStringLiteral( "4" ) );
  }

  // a newer schema version (app downgrade) is refused, and the file isn't touched
  {
    const QString newerPath = dir.filePath( QStringLiteral( "newer/tracking.db" ) );
    QVERIFY( QDir().mkpath( QFileInfo( newerPath ).absolutePath() ) );
    sqlite3 *db = nullptr;
    QCOMPARE( sqlite3_open( newerPath.toUtf8().constData(), &db ), SQLITE_OK );
    QCOMPARE( sqlite3_exec( db, "CREATE TABLE future (x); PRAGMA user_version = 99;", nullptr, nullptr, nullptr ), SQLITE_OK );
    sqlite3_close( db );

    TrackingStore store;
    QCOMPARE( store.open( newerPath ), TrackingStore::OpenResult::NewerSchema );
    QVERIFY( !store.isOpen() );
    QCOMPARE( rawQuery( newerPath, QStringLiteral( "PRAGMA user_version" ) ), QStringLiteral( "99" ) );
    QCOMPARE( rawQuery( newerPath, QStringLiteral( "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table'" ) ), QStringLiteral( "1" ) );
    QCOMPARE( QDir( QFileInfo( newerPath ).absolutePath() ).entryList( { QStringLiteral( "*.broken-*" ) }, QDir::Files ).size(), 0 );
  }

  // a broken file is moved aside and replaced by a fresh store
  {
    const QString brokenPath = dir.filePath( QStringLiteral( "broken/tracking.db" ) );
    QVERIFY( QDir().mkpath( QFileInfo( brokenPath ).absolutePath() ) );
    QFile file( brokenPath );
    QVERIFY( file.open( QIODevice::WriteOnly ) );
    file.write( QByteArray( 4096, 'x' ) );
    file.close();

    TrackingStore store;
    QCOMPARE( store.open( brokenPath ), TrackingStore::OpenResult::Recreated );
    QCOMPARE( store.schemaVersion(), TrackingStore::SCHEMA_VERSION );
    const QStringList moved = QDir( QFileInfo( brokenPath ).absolutePath() ).entryList( { QStringLiteral( "tracking.db.broken-*" ) }, QDir::Files );
    QCOMPARE( moved.size(), 1 );
    QFile movedFile( QFileInfo( brokenPath ).absolutePath() + QLatin1Char( '/' ) + moved.first() );
    QVERIFY( movedFile.open( QIODevice::ReadOnly ) );
    QCOMPARE( movedFile.readAll(), QByteArray( 4096, 'x' ) );
  }

  // boolean columns accept only 0, 1 and (where nullable) NULL
  QCOMPARE( rawExec( path, QStringLiteral( "UPDATE sessions SET battery_optimized = 1, power_save = 0" ) ), SQLITE_OK );
  QCOMPARE( rawExec( path, QStringLiteral( "UPDATE sessions SET battery_optimized = NULL, power_save = NULL" ) ), SQLITE_OK );
  QCOMPARE( rawExec( path, QStringLiteral( "UPDATE sessions SET battery_optimized = 2" ) ), SQLITE_CONSTRAINT );
  QCOMPARE( rawExec( path, QStringLiteral( "UPDATE sessions SET power_save = 'true'" ) ), SQLITE_CONSTRAINT );
  QCOMPARE( rawExec( path, QStringLiteral( "INSERT INTO positions (session_id, stretch, time, lon, lat, kept, distance_m) "
                     "VALUES (1, 0, '2026-01-01T08:00:00.000Z', 17, 48, 2, 0)" ) ), SQLITE_CONSTRAINT );
  QCOMPARE( rawExec( path, QStringLiteral( "INSERT INTO positions (session_id, stretch, time, lon, lat, kept, distance_m) "
                     "VALUES (1, 0, '2026-01-01T08:00:00.000Z', 17, 48, NULL, 0)" ) ), SQLITE_CONSTRAINT );
}

void TestPosition::testTrackingStoreSessions()
{
  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  // a start time with zero milliseconds, given in a non-UTC time zone
  const QDateTime start( QDate( 2026, 3, 1 ), QTime( 10, 0, 0, 0 ), QTimeZone( 3600 ) );
  const QJsonObject startDetails { { QStringLiteral( "position_provider" ), QStringLiteral( "internal" ) } };

  // an empty result is a successful read; a failed one says so
  {
    bool ok = false;
    QVERIFY( !store.openSession( &ok ).has_value() );
    QVERIFY( ok );
    ok = false;
    QVERIFY( !store.session( 12345, &ok ).has_value() );
    QVERIFY( ok );

    TrackingStore closed;
    ok = true;
    QVERIFY( !closed.openSession( &ok ).has_value() );
    QVERIFY( !ok );
    ok = true;
    QVERIFY( !closed.session( 1, &ok ).has_value() );
    QVERIFY( !ok );
  }

  const qint64 id = store.createSession( QStringLiteral( "workspace/project" ), QStringLiteral( "tracks_abc" ), start, startDetails );
  QVERIFY( id > 0 );

  // at most one open session
  QCOMPARE( store.createSession( QStringLiteral( "other" ), QStringLiteral( "layer" ), start ), -1 );

  std::optional<Session> session = store.openSession();
  QVERIFY( session.has_value() );
  QCOMPARE( session->id, id );
  QVERIFY( !session->uuid.isEmpty() );
  QCOMPARE( session->projectKey, QStringLiteral( "workspace/project" ) );
  QCOMPARE( session->layerId, QStringLiteral( "tracks_abc" ) );
  QCOMPARE( Tracking::toString( session->state ), Tracking::toString( SessionState::Recording ) );
  QCOMPARE( session->startedAt, start );
  QCOMPARE( session->startedAt.timeSpec(), Qt::UTC );
  QCOMPARE( session->stretchStartedAt, start );
  QCOMPARE( session->currentStretch, 0 );
  QVERIFY( !session->batteryOptimized.has_value() );

  // timestamps are stored in the one fixed format, milliseconds included
  QCOMPARE( rawQuery( store.path(), QStringLiteral( "SELECT started_at FROM sessions" ) ), QStringLiteral( "2026-03-01T09:00:00.000Z" ) );
  QCOMPARE( formatTime( QDateTime( QDate( 2026, 12, 16 ), QTime( 8, 10, 3, 250 ), QTimeZone::UTC ) ), QStringLiteral( "2026-12-16T08:10:03.250Z" ) );
  QCOMPARE( parseTime( QStringLiteral( "2026-12-16T08:10:03.250Z" ) ), QDateTime( QDate( 2026, 12, 16 ), QTime( 8, 10, 3, 250 ), QTimeZone::UTC ) );
  QVERIFY( !parseTime( QStringLiteral( "2026-12-16T08:10:03Z" ) ).isValid() );

  // the start event is written with the session
  QVector<Event> events = store.eventsOf( id );
  QCOMPARE( events.size(), 1 );
  QCOMPARE( events.at( 0 ).type, QStringLiteral( "start" ) );
  QCOMPARE( events.at( 0 ).origin, QStringLiteral( "app" ) );
  QCOMPARE( events.at( 0 ).details.value( QStringLiteral( "position_provider" ) ).toString(), QStringLiteral( "internal" ) );

  // context flags
  QVERIFY( store.setContextFlags( id, true, std::nullopt ) );
  session = store.session( id );
  QCOMPARE( session->batteryOptimized, std::optional<bool>( true ) );
  QVERIFY( !session->powerSave.has_value() );

  // first start of the provider: still recording, same stretch
  QVERIFY( store.setRecordingState( id, SessionState::Recording, start, trackingEvent( EventType::ProviderStarted, EventOrigin::Provider ) ) );
  QCOMPARE( store.session( id )->currentStretch, 0 );

  // pause folds the stretch into the recorded time
  QVERIFY( store.setRecordingState( id, SessionState::Paused, start.addSecs( 10 ), trackingEvent( EventType::Pause ) ) );
  session = store.session( id );
  QCOMPARE( Tracking::toString( session->state ), Tracking::toString( SessionState::Paused ) );
  QCOMPARE( session->recordedMs, 10000 );
  QVERIFY( !session->stretchStartedAt.isValid() );

  // a paused session can't be paused again
  QVERIFY( !store.setRecordingState( id, SessionState::Paused, start.addSecs( 11 ), trackingEvent( EventType::Pause ) ) );

  // resume opens a new stretch
  QVERIFY( store.setRecordingState( id, SessionState::Recording, start.addSecs( 20 ), trackingEvent( EventType::Resume, EventOrigin::Notification ) ) );
  session = store.session( id );
  QCOMPARE( session->currentStretch, 1 );
  QCOMPARE( session->stretchStartedAt, start.addSecs( 20 ) );
  QCOMPARE( TrackingRules::recordingTimeMs( session->recordedMs, session->stretchStartedAt, start.addSecs( 25 ) ), 15000 );

  // stop: still open until saved or discarded
  QVERIFY( store.setRecordingState( id, SessionState::Stopped, start.addSecs( 30 ), trackingEvent( EventType::Stop ) ) );
  session = store.openSession();
  QVERIFY( session.has_value() );
  QCOMPARE( Tracking::toString( session->state ), Tracking::toString( SessionState::Stopped ) );
  QCOMPARE( session->recordedMs, 20000 );
  QCOMPARE( session->stoppedAt, start.addSecs( 30 ) );
  QVERIFY( !store.setRecordingState( id, SessionState::Recording, start.addSecs( 31 ), trackingEvent( EventType::Resume ) ) );

  QVERIFY( store.markSaved( id, 7, start.addSecs( 40 ) ) );
  QVERIFY( !store.openSession().has_value() );
  session = store.session( id );
  QCOMPARE( Tracking::toString( session->state ), Tracking::toString( SessionState::Saved ) );
  QCOMPARE( session->savedFid, std::optional<qint64>( 7 ) );
  QCOMPARE( session->stoppedAt, start.addSecs( 30 ) );

  QCOMPARE( eventTypes( store, id ), QStringList( { "start", "provider_started", "pause", "resume", "stop" } ) );
  QCOMPARE( store.eventsOf( id ).at( 3 ).origin, QStringLiteral( "notification" ) );

  // a new session can start once the previous one is closed; history is newest first
  const qint64 second = store.createSession( QStringLiteral( "workspace/project" ), QStringLiteral( "tracks_abc" ), start.addSecs( 60 ) );
  QVERIFY( second > id );
  QVERIFY( store.markInterrupted( second, InterruptionCause::KilledBySystem, start.addSecs( 70 ), trackingEvent( EventType::Interruption, EventOrigin::Controller ) ) );
  QCOMPARE( store.session( second )->stateCause, QStringLiteral( "killed_by_system" ) );
  QCOMPARE( store.session( second )->recordedMs, 10000 );
  QVERIFY( !store.markInterrupted( second, InterruptionCause::Unknown, start.addSecs( 80 ), trackingEvent( EventType::Interruption, EventOrigin::Controller ) ) );

  const QVector<Session> history = store.sessions();
  QCOMPARE( history.size(), 2 );
  QCOMPARE( history.at( 0 ).id, second );
  QCOMPARE( history.at( 1 ).id, id );
}

void TestPosition::testTrackingStorePositions()
{
  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  const QDateTime start( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );
  const qint64 id = store.createSession( QStringLiteral( "p" ), QStringLiteral( "l" ), start );

  for ( int i = 0; i < 25; ++i )
  {
    const std::optional<Position> position = store.appendPosition( id, makeFix( start.addSecs( i ), 17.1 + i * 0.0001, 48.1 ) );
    QVERIFY( position.has_value() );
    QCOMPARE( position->stretch, 0 );
    QVERIFY( position->kept );
  }
  QCOMPARE( store.positionCount( id ), 25 );

  // paging by row id
  QVector<Position> page = store.positionsAfter( id, 0, 10 );
  QCOMPARE( page.size(), 10 );
  QCOMPARE( page.first().fix.time, start );
  page = store.positionsAfter( id, page.last().id, 10 );
  QCOMPARE( page.size(), 10 );
  QCOMPARE( page.first().fix.time, start.addSecs( 10 ) );
  page = store.positionsAfter( id, page.last().id, 10 );
  QCOMPARE( page.size(), 5 );
  QVERIFY( store.positionsAfter( id, page.last().id, 10 ).isEmpty() );

  // the stored values round-trip
  const Position last = *store.lastPosition( id );
  QCOMPARE( last.fix.time, start.addSecs( 24 ) );
  QVERIFY( qgsDoubleNear( last.fix.longitude, 17.1 + 24 * 0.0001, 1e-12 ) );
  QCOMPARE( last.fix.ellipsoidalHeight, std::optional<double>( 200.0 ) );
  QCOMPARE( last.fix.horizontalAccuracy, std::optional<double>( 5.0 ) );
  QVERIFY( qgsDoubleNear( last.distanceMeters, store.session( id )->distanceMeters, 1e-9 ) );

  // a session that isn't recording takes no positions from the provider
  QVERIFY( store.setRecordingState( id, SessionState::Paused, start.addSecs( 30 ), trackingEvent( EventType::Pause ) ) );
  QVERIFY( !store.appendPosition( id, makeFix( start.addSecs( 31 ), 17.2, 48.1 ) ).has_value() );
  QCOMPARE( store.positionCount( id ), 25 );

  // ... but the final Stop point can be stored
  const std::optional<Position> finalPoint = store.insertFinalPoint( id, makeFix( start.addSecs( 32 ), 17.2, 48.1 ) );
  QVERIFY( finalPoint.has_value() );
  QCOMPARE( finalPoint->source, PositionSource::FinalPoint );
  QCOMPARE( store.lastPosition( id )->source, PositionSource::FinalPoint );
}

void TestPosition::testTrackingStoreOutbox()
{
  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  const QDateTime time = QDateTime::currentDateTimeUtc();
  QVERIFY( store.appendOutbox( 3, time, QStringLiteral( "first" ) ) );
  QVERIFY( store.appendOutbox( std::nullopt, time.addSecs( 1 ), QStringLiteral( "second" ) ) );
  QVERIFY( store.appendOutbox( 3, time.addSecs( 2 ), QStringLiteral( "third" ) ) );

  const QVector<OutboxEntry> entries = store.takeOutbox();
  QCOMPARE( entries.size(), 3 );
  QCOMPARE( entries.at( 0 ).message, QStringLiteral( "first" ) );
  QCOMPARE( entries.at( 0 ).sessionId, std::optional<qint64>( 3 ) );
  QVERIFY( !entries.at( 1 ).sessionId.has_value() );
  QCOMPARE( entries.at( 2 ).message, QStringLiteral( "third" ) );

  // taken means deleted
  QVERIFY( store.takeOutbox().isEmpty() );
}

void TestPosition::testTrackingStoreRetention()
{
  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  const QDateTime start( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );
  auto record = [&]( const QString & project, int minutes ) -> qint64
  {
    const qint64 id = store.createSession( project, QStringLiteral( "layer" ), start.addSecs( minutes * 60 ) );
    for ( int i = 0; i < 3; ++i )
      store.appendPosition( id, makeFix( start.addSecs( minutes * 60 + i ), 17.1 + i * 0.0001, 48.1 ) );
    return id;
  };

  // saved: positions deleted, row and events stay
  const qint64 saved = record( QStringLiteral( "p1" ), 0 );
  QVERIFY( store.setRecordingState( saved, SessionState::Stopped, start.addSecs( 10 ), trackingEvent( EventType::Stop ) ) );
  QVERIFY( store.markSaved( saved, 1, start.addSecs( 11 ) ) );
  QVERIFY( store.deletePositions( saved ) );
  QCOMPARE( store.positionCount( saved ), 0 );
  QVERIFY( store.session( saved ).has_value() );
  QCOMPARE( store.eventsOf( saved ).size(), 2 );

  // discarded: same
  const qint64 discarded = record( QStringLiteral( "p1" ), 10 );
  QVERIFY( store.markDiscarded( discarded, start.addSecs( 700 ), trackingEvent( EventType::Discard ) ) ); // deletes its positions too
  QCOMPARE( store.positionCount( discarded ), 0 );
  QCOMPARE( Tracking::toString( store.session( discarded )->state ), Tracking::toString( SessionState::Discarded ) );
  QCOMPARE( eventTypes( store, discarded ), QStringList( { "start", "discard" } ) );

  // project removed: only its positions go
  const qint64 other = record( QStringLiteral( "p2" ), 20 );
  QVERIFY( store.deletePositionsOfProject( QStringLiteral( "p1" ) ) );
  QCOMPARE( store.positionCount( other ), 3 );
  QVERIFY( store.deletePositionsOfProject( QStringLiteral( "p2" ) ) );
  QCOMPARE( store.positionCount( other ), 0 );
  QVERIFY( store.session( other ).has_value() );
  QCOMPARE( store.eventsOf( other ).size(), 1 );

  // nothing deletes sessions or events
  QCOMPARE( store.sessions().size(), 3 );
}

void TestPosition::testTrackingRules()
{
  // 20 m filter: 0 < accuracy <= 20
  QVERIFY( !TrackingRules::isKept( std::nullopt ) );
  QVERIFY( !TrackingRules::isKept( 0.0 ) );
  QVERIFY( !TrackingRules::isKept( -1.0 ) );
  QVERIFY( !TrackingRules::isKept( std::numeric_limits<double>::quiet_NaN() ) );
  QVERIFY( TrackingRules::isKept( 0.001 ) );
  QVERIFY( TrackingRules::isKept( 20.0 ) );
  QVERIFY( !TrackingRules::isKept( 20.0001 ) );

  // haversine on the mean Earth radius; reference values computed independently
  QVERIFY( qgsDoubleNear( TrackingRules::distanceMeters( 0, 0, 0, 0 ), 0.0, 1e-9 ) );
  QVERIFY( qgsDoubleNear( TrackingRules::distanceMeters( 0, 0, 1, 0 ), 111195.080234, 1e-3 ) );
  QVERIFY( qgsDoubleNear( TrackingRules::distanceMeters( 0, 0, 0, 90 ), 10007557.221018, 1e-3 ) );
  QVERIFY( qgsDoubleNear( TrackingRules::distanceMeters( -0.1278, 51.5074, 2.3522, 48.8566 ), 343556.534881, 1e-3 ) );
  QVERIFY( qgsDoubleNear( TrackingRules::distanceMeters( 2.3522, 48.8566, -0.1278, 51.5074 ), 343556.534881, 1e-3 ) );

  // recording clock
  const QDateTime t0( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );
  QCOMPARE( TrackingRules::recordingTimeMs( 1000, QDateTime(), t0 ), 1000 );
  QCOMPARE( TrackingRules::recordingTimeMs( 1000, t0, t0.addSecs( 5 ) ), 6000 );
  QCOMPARE( TrackingRules::recordingTimeMs( 1000, t0, t0.addSecs( -5 ) ), 1000 ); // clock went backwards
  QCOMPARE( TrackingRules::closeStretch( 2000, t0, t0.addMSecs( 1500 ) ), 3500 );

  // interruption: the stretch closes at the last position, not when the interruption is noticed
  const QDateTime lastPosition = t0.addSecs( 60 );
  const QDateTime noticed = t0.addSecs( 3600 );
  QCOMPARE( TrackingRules::closeStretch( 0, t0, lastPosition ), 60000 );
  QVERIFY( TrackingRules::closeStretch( 0, t0, noticed ) != 60000 );
}

void TestPosition::testTrackingSharedPositions_data()
{
  QTest::addColumn<QVector<SharedFix>>( "fixes" );
  QTest::addColumn<bool>( "interruption" ); // stretch changes through an interruption instead of a pause

  const double NAN_ACC = std::numeric_limits<double>::quiet_NaN();

  // expected kept flags and running distances computed with an independent implementation (Python, haversine
  // on R = 6371008.8 m); see the store commit message
  QTest::newRow( "straight walk" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 5.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, 5.0, true, 7.425969 },
    { 0, 2, 17.1002, 48.1, 5.0, true, 14.851939 },
    { 0, 3, 17.1003, 48.1, 5.0, true, 22.277908 },
  } << false;

  QTest::newRow( "accuracy boundary" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 20.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, 20.01, false, 0.000000 },
    { 0, 2, 17.1002, 48.1, 5.0, true, 14.851939 },
  } << false;

  QTest::newRow( "unknown accuracy" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 5.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, NAN_ACC, false, 0.000000 },
    { 0, 2, 17.1002, 48.1, 0.0, false, 0.000000 },
    { 0, 3, 17.1003, 48.1, 5.0, true, 22.277908 },
  } << false;

  QTest::newRow( "bad fix between good ones" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 4.0, true, 0.000000 },
    { 0, 1, 17.2, 48.2, 25.0, false, 0.000000 },
    { 0, 2, 17.1001, 48.1, 4.0, true, 7.425969 },
  } << false;

  QTest::newRow( "pause" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 5.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, 5.0, true, 7.425969 },
    { 1, 60, 17.101, 48.101, 5.0, true, 7.425969 },
    { 1, 61, 17.1011, 48.101, 5.0, true, 14.851794 },
  } << false;

  QTest::newRow( "interruption with a large jump" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 5.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, 5.0, true, 7.425969 },
    { 1, 600, 17.11, 48.11, 5.0, true, 7.425969 },
    { 1, 601, 17.1101, 48.11, 5.0, true, 14.850494 },
  } << true;

  // documents current behaviour: jitter is counted; the field tests decide on a stationary filter
  QTest::newRow( "standing still with jitter" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 8.0, true, 0.000000 },
    { 0, 1, 17.100002, 48.100001, 8.0, true, 0.185533 },
    { 0, 2, 17.099999, 48.099998, 8.0, true, 0.586668 },
    { 0, 3, 17.100001, 48.100002, 8.0, true, 1.055590 },
  } << false;

  QTest::newRow( "antimeridian and high latitude" ) << QVector<SharedFix>
  {
    { 0, 0, 179.9999, 0.0, 5.0, true, 0.000000 },
    { 0, 1, -179.9999, 0.0, 5.0, true, 22.239016 },
    { 1, 10, 0.0, 89.9, 5.0, true, 22.239016 },
    { 1, 11, 90.0, 89.9, 5.0, true, 15747.594078 },
  } << false;

  // both stored and evaluated like any other position; there's no de-duplication rule
  QTest::newRow( "duplicate timestamps" ) << QVector<SharedFix>
  {
    { 0, 0, 17.1, 48.1, 5.0, true, 0.000000 },
    { 0, 1, 17.1001, 48.1, 5.0, true, 7.425969 },
    { 0, 1, 17.1002, 48.1, 5.0, true, 14.851939 },
  } << false;
}

void TestPosition::testTrackingSharedPositions()
{
  QFETCH( QVector<SharedFix>, fixes );
  QFETCH( bool, interruption );

  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  const QDateTime start( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );
  const qint64 id = store.createSession( QStringLiteral( "p" ), QStringLiteral( "l" ), start );

  int stretch = 0;
  for ( const SharedFix &shared : fixes )
  {
    const QDateTime time = start.addSecs( shared.timeOffsetSecs );
    while ( stretch < shared.stretch )
    {
      const QDateTime breakTime = time.addSecs( -1 );
      if ( interruption )
        QVERIFY( store.markInterrupted( id, InterruptionCause::Unknown, breakTime, trackingEvent( EventType::Interruption, EventOrigin::Controller ) ) );
      else
        QVERIFY( store.setRecordingState( id, SessionState::Paused, breakTime, trackingEvent( EventType::Pause ) ) );
      QVERIFY( store.setRecordingState( id, SessionState::Recording, breakTime, trackingEvent( EventType::Resume ) ) );
      ++stretch;
    }

    const std::optional<double> hAcc = std::isnan( shared.hAcc ) ? std::nullopt : std::optional<double>( shared.hAcc );
    const std::optional<Position> position = store.appendPosition( id, makeFix( time, shared.lon, shared.lat, hAcc ) );
    QVERIFY( position.has_value() );
    QCOMPARE( position->stretch, shared.stretch );
    QCOMPARE( position->kept, shared.expectedKept );
    QVERIFY2( std::abs( position->distanceMeters - shared.expectedDistance ) < 0.001,
              qPrintable( QStringLiteral( "distance %1, expected %2" ).arg( position->distanceMeters, 0, 'f', 6 ).arg( shared.expectedDistance, 0, 'f', 6 ) ) );
  }

  // every position is stored, kept or not
  QCOMPARE( store.positionCount( id ), fixes.size() );
  QVERIFY( std::abs( store.session( id )->distanceMeters - fixes.last().expectedDistance ) < 0.001 );
}

void TestPosition::testTrackingStoreMultiProcess()
{
#if defined( ANDROID ) || defined( Q_OS_IOS )
  QSKIP( "Needs QProcess; covers the Android two-process setup on desktop" );
#else
  QTemporaryDir dir;
  const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
  TrackingStore store;
  QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
  const qint64 id = store.createSession( QStringLiteral( "p" ), QStringLiteral( "l" ), QDateTime::currentDateTimeUtc() );
  QVERIFY( id > 0 );

  const QString program = QCoreApplication::applicationFilePath();
  auto writerArguments = [&]( int count, int intervalMs )
  {
    return QStringList { QStringLiteral( "--trackingStoreWriter" ), path, QString::number( id ), QString::number( count ), QString::number( intervalMs ) };
  };

  // concurrent reads while another process writes
  {
    QProcess writer;
    writer.start( program, writerArguments( 200, 5 ) );
    QVERIFY( writer.waitForStarted( 10000 ) );

    qint64 lastRowId = 0;
    int read = 0;
    QElapsedTimer timer;
    timer.start();
    while ( writer.state() != QProcess::NotRunning && timer.elapsed() < 60000 )
    {
      const QVector<Position> positions = store.positionsAfter( id, lastRowId, 1000 );
      for ( const Position &position : positions )
      {
        QVERIFY( position.id > lastRowId ); // row ids only increase
        lastRowId = position.id;
        ++read;
      }

      // the session's distance is never behind the last position read
      const std::optional<Session> session = store.session( id );
      QVERIFY( session.has_value() );
      if ( !positions.isEmpty() )
        QVERIFY( session->distanceMeters >= positions.last().distanceMeters - 1e-9 );

      writer.waitForFinished( 5 );
    }

    if ( writer.state() != QProcess::NotRunning )
      QVERIFY( writer.waitForFinished( 30000 ) );
    QCOMPARE( writer.exitStatus(), QProcess::NormalExit );
    QVERIFY2( writer.exitCode() == 0, writer.readAllStandardError().constData() ); // a SQLITE_BUSY would fail the writer
    read += store.positionsAfter( id, lastRowId, 1000 ).size();
    QCOMPARE( read, 200 );
  }

  // kill the writer mid-write: everything it reported as committed is there, and the file is intact
  {
    QProcess writer;
    writer.start( program, writerArguments( 2000, 5 ) );
    QVERIFY( writer.waitForStarted( 10000 ) );

    QByteArray output;
    QElapsedTimer timer;
    timer.start();
    while ( output.count( '\n' ) < 100 && timer.elapsed() < 60000 )
    {
      writer.waitForReadyRead( 100 );
      output += writer.readAllStandardOutput();
    }
    writer.kill();
    QVERIFY( writer.waitForFinished( 10000 ) );
    output += writer.readAllStandardOutput();

    QStringList reported = QString::fromLatin1( output ).split( QLatin1Char( '\n' ), Qt::SkipEmptyParts );
    QVERIFY( reported.size() >= 100 );
    QVERIFY( reported.size() < 2000 );

    store.close();
    QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
    QCOMPARE( rawQuery( path, QStringLiteral( "PRAGMA integrity_check" ) ), QStringLiteral( "ok" ) );

    for ( const QString &rowId : reported )
    {
      QCOMPARE( rawQuery( path, QStringLiteral( "SELECT COUNT(*) FROM positions WHERE id = %1" ).arg( rowId.trimmed() ) ), QStringLiteral( "1" ) );
    }

    const std::optional<Session> session = store.session( id );
    QVERIFY( session.has_value() );
    QCOMPARE( Tracking::toString( session->state ), Tracking::toString( SessionState::Recording ) ); // what the controller treats as orphaned
    QVERIFY( qgsDoubleNear( session->distanceMeters, store.lastPosition( id )->distanceMeters, 1e-9 ) );
  }
#endif
}

void TestPosition::testTrackingStorePerformance()
{
  // a 10 h track at one position per second
  constexpr int COUNT = 36000;
  constexpr int PAGE_SIZE = 1000; // as TrackingController::POSITIONS_PAGE_SIZE

  QTemporaryDir dir;
  TrackingStore store;
  QCOMPARE( store.open( dir.filePath( QStringLiteral( "tracking.db" ) ) ), TrackingStore::OpenResult::Opened );

  const QDateTime start( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );
  const qint64 id = store.createSession( QStringLiteral( "p" ), QStringLiteral( "l" ), start );

  QElapsedTimer timer;
  timer.start();
  for ( int i = 0; i < COUNT; ++i )
  {
    if ( !store.appendPosition( id, makeFix( start.addSecs( i ), 17.1 + ( i % 1000 ) * 0.00001, 48.1 + ( i / 1000 ) * 0.00001 ) ).has_value() )
      QFAIL( qPrintable( store.lastError() ) );
  }
  const qint64 writeMs = timer.elapsed();

  timer.restart();
  qint64 lastRowId = 0;
  int read = 0;
  while ( true )
  {
    const QVector<Position> page = store.positionsAfter( id, lastRowId, PAGE_SIZE );
    if ( page.isEmpty() )
      break;
    read += page.size();
    lastRowId = page.last().id;
  }
  const qint64 readMs = timer.elapsed();

  qDebug() << "Tracking store performance:" << COUNT << "positions written in" << writeMs << "ms (one transaction each), read back in" << readMs << "ms";

  QCOMPARE( read, COUNT );
  // generous bounds, so CI doesn't flake; the actual times are logged above
  QVERIFY2( writeMs < 300000, qPrintable( QStringLiteral( "writing took %1 ms" ).arg( writeMs ) ) );
  QVERIFY2( readMs < 30000, qPrintable( QStringLiteral( "reading took %1 ms" ).arg( readMs ) ) );
}

void TestPosition::testDesktopTrackingProvider()
{
  QTemporaryDir dir;
  const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
  TrackingStore store;
  QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );

  const SimulatedTrackSource::Settings settings = testSourceSettings( 42 );
  ManualClock clock;
  clock.now = settings.startTime;

  const qint64 id = store.createSession( QStringLiteral( "p" ), QStringLiteral( "l" ), clock.now );
  DesktopTrackingProvider provider( path, settings, clock.clock() );
  QVERIFY( !provider.isAlive() );
  QVERIFY( provider.start( id ) );
  QVERIFY( provider.isAlive() );
  QVERIFY( !provider.start( id ) ); // already started

  // stretch 0: 8 positions, one per second
  stepProvider( &provider, clock.now, 8 );
  QVERIFY( provider.pause( EventOrigin::App ) );
  QCOMPARE( store.session( id )->recordedMs, 8000 );

  // a 5 s pause: the source moves on, so the gap shows in the line
  provider.source()->skip( 5 );
  clock.advanceSecs( 5 );
  provider.source()->step( 1 ); // ignored while paused
  QVERIFY( provider.resume( EventOrigin::Notification ) );

  QCOMPARE( store.positionCount( id ), 8 );

  // the same seed gives the same track: a second source driven the same way gives the expected positions
  QVector<Fix> expected;
  {
    SimulatedTrackSource reference( settings, clock.clock() );
    connect( &reference, &SimulatedTrackSource::fixProduced, this, [&expected]( const Fix & fix ) { expected.append( fix ); } );
    reference.step( 8 );
    reference.skip( 5 );
    reference.step( 1 ); // the position the paused provider ignored
    expected.removeLast();
    reference.step( 4 );
  }

  stepProvider( &provider, clock.now, 4 );
  QVERIFY( provider.stop( EventOrigin::App ) );
  QVERIFY( !provider.isAlive() );

  const QVector<Position> stored = store.positionsAfter( id, 0, 100 );
  QCOMPARE( stored.size(), 12 );
  QCOMPARE( expected.size(), 12 );

  double expectedDistance = 0;
  std::optional<Fix> previousKept;
  int previousStretch = 0;
  for ( int i = 0; i < stored.size(); ++i )
  {
    const Position &position = stored.at( i );
    const Fix &fix = expected.at( i );
    QCOMPARE( position.fix.time, fix.time );
    QCOMPARE( position.fix.time.timeSpec(), Qt::UTC );
    QVERIFY( qgsDoubleNear( position.fix.longitude, fix.longitude, 1e-12 ) );
    QVERIFY( qgsDoubleNear( position.fix.latitude, fix.latitude, 1e-12 ) );
    QVERIFY( qgsDoubleNear( *position.fix.ellipsoidalHeight, *fix.ellipsoidalHeight, 1e-9 ) );
    QCOMPARE( position.fix.horizontalAccuracy.has_value(), fix.horizontalAccuracy.has_value() );
    QCOMPARE( position.kept, TrackingRules::isKept( fix.horizontalAccuracy ) );
    QCOMPARE( position.stretch, i < 8 ? 0 : 1 );

    if ( position.stretch != previousStretch )
    {
      previousKept.reset();
      previousStretch = position.stretch;
    }
    if ( position.kept )
    {
      if ( previousKept.has_value() )
        expectedDistance += TrackingRules::distanceMeters( previousKept->longitude, previousKept->latitude, fix.longitude, fix.latitude );
      previousKept = fix;
    }
    QVERIFY( qgsDoubleNear( position.distanceMeters, expectedDistance, 1e-6 ) );
  }

  // the accuracy pattern mixes in positions that aren't kept
  QVERIFY( std::any_of( stored.cbegin(), stored.cend(), []( const Position & p ) { return !p.kept; } ) );

  const Session session = *store.session( id );
  QCOMPARE( Tracking::toString( session.state ), Tracking::toString( SessionState::Stopped ) );
  QCOMPARE( session.currentStretch, 1 );
  QCOMPARE( session.recordedMs, 12000 );
  QVERIFY( qgsDoubleNear( session.distanceMeters, expectedDistance, 1e-6 ) );

  // exactly one provider_started, with the location source
  QCOMPARE( eventTypes( store, id ), QStringList( { "start", "provider_started", "pause", "resume", "stop" } ) );
  const QVector<Event> events = store.eventsOf( id );
  QCOMPARE( events.at( 1 ).origin, QStringLiteral( "provider" ) );
  QCOMPARE( events.at( 1 ).details.value( QStringLiteral( "location_source" ) ).toString(), QStringLiteral( "simulated" ) );
  QCOMPARE( events.at( 3 ).origin, QStringLiteral( "notification" ) );

  // the provider's diagnostics went to the outbox
  const QVector<OutboxEntry> outbox = store.takeOutbox();
  QCOMPARE( outbox.size(), 2 );
  QVERIFY( outbox.at( 0 ).message.contains( QStringLiteral( "started" ) ) );
  QVERIFY( outbox.at( 1 ).message.contains( QStringLiteral( "stopped" ) ) );
}

void TestPosition::testTrackingControllerLifecycle()
{
  qRegisterMetaType<QVector<Tracking::Position>>();

  QTemporaryDir dir;
  const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
  ManualClock clock;
  QPointer<DesktopTrackingProvider> provider;

  TrackingController controller( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );

  // the controller exists and reads the store with no project set
  QVERIFY( controller.storeAvailable() );
  QCOMPARE( controller.state(), TrackingController::Idle );
  QVERIFY( controller.projectKey().isEmpty() );
  QVERIFY( !controller.pause() );
  QVERIFY( !controller.stop() );

  QSignalSpy stateSpy( &controller, &TrackingController::stateChanged );
  QSignalSpy positionsSpy( &controller, &TrackingController::positionsAppended );

  QVERIFY( controller.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) );
  QCOMPARE( controller.state(), TrackingController::Recording );
  QVERIFY( !stateSpy.isEmpty() );
  QVERIFY( provider );
  QVERIFY( !controller.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) ); // one open session
  QCOMPARE( controller.recordingTimeBase(), clock.now );

  stepProvider( provider, clock.now, 8 );
  controller.refresh();

  // kept positions only, oldest first
  QCOMPARE( positionsSpy.count(), 1 );
  const QVector<Position> appended = positionsSpy.at( 0 ).at( 0 ).value<QVector<Position>>();
  QCOMPARE( appended.size(), 6 ); // the pattern has one inaccurate and one unknown accuracy in 8
  QVERIFY( std::all_of( appended.cbegin(), appended.cend(), []( const Position & p ) { return p.kept; } ) );

  // a failed read of the open session keeps the state, and the next good read doesn't send the track again
  {
    stateSpy.clear();
    positionsSpy.clear();

    controller.mStore.close(); // every read fails, like SQLITE_BUSY or an I/O error
    controller.refresh();
    QCOMPARE( controller.state(), TrackingController::Recording );
    QVERIFY( controller.session().has_value() );
    QVERIFY( stateSpy.isEmpty() );

    QCOMPARE( controller.mStore.open( path ), TrackingStore::OpenResult::Opened );
    controller.refresh();
    QVERIFY( stateSpy.isEmpty() );
    QVERIFY( positionsSpy.isEmpty() ); // no new positions, and the ones already sent aren't sent again
  }

  TrackingStore store;
  QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
  QVERIFY( qgsDoubleNear( controller.distanceMeters(), store.session( controller.sessionId() )->distanceMeters, 1e-9 ) );

  // another project loaded while a session is open doesn't affect it
  controller.setProject( QStringLiteral( "workspace/other" ) );
  QCOMPARE( controller.projectKey(), QStringLiteral( "workspace/other" ) );
  QCOMPARE( controller.state(), TrackingController::Recording );

  QVERIFY( controller.pause() );
  QCOMPARE( controller.state(), TrackingController::Paused );
  QCOMPARE( controller.recordedMs(), 8000 );
  QVERIFY( !controller.recordingTimeBase().isValid() );

  clock.advanceSecs( 10 );
  QVERIFY( controller.resume() );
  QCOMPARE( controller.state(), TrackingController::Recording );
  QCOMPARE( controller.recordingTimeBase(), clock.now.addMSecs( -8000 ) );

  clock.advanceSecs( 2 );
  QVERIFY( controller.stop() );
  QCOMPARE( controller.state(), TrackingController::StoppedUnsaved );
  QCOMPARE( controller.recordedMs(), 10000 );
  QVERIFY( !provider ); // the controller let go of the stopped provider

  // exactly one start (origin app, written with the session row), followed by provider_started
  const QVector<Event> events = store.eventsOf( controller.sessionId() );
  QCOMPARE( eventTypes( store, controller.sessionId() ), QStringList( { "start", "provider_started", "pause", "resume", "stop" } ) );
  QCOMPARE( events.at( 0 ).origin, QStringLiteral( "app" ) );
  QCOMPARE( events.at( 0 ).time, store.session( controller.sessionId() )->startedAt );

  // a provider that confirms the stop later: while stop() waits, other commands and the alive check are refused
  {
    const QString delayedPath = dir.filePath( QStringLiteral( "delayed/tracking.db" ) );
    const Clock testClock = clock.clock();
    TrackingController delayed( delayedPath, [delayedPath, testClock]() -> std::unique_ptr<AbstractTrackingProvider>
    {
      return std::make_unique<DelayedStopTrackingProvider>( std::make_unique<DesktopTrackingProvider>( delayedPath, testSourceSettings(), testClock ) );
    }, testClock );

    QVERIFY( delayed.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) );
    const qint64 delayedId = delayed.sessionId();

    std::optional<bool> discardedWhileStopping;
    QTimer::singleShot( 0, &delayed, [&delayed, &discardedWhileStopping]()
    {
      delayed.checkProvider();
      discardedWhileStopping = delayed.discard();
    } );

    QVERIFY( delayed.stop() );
    QCOMPARE( discardedWhileStopping, std::optional<bool>( false ) );
    QCOMPARE( delayed.state(), TrackingController::StoppedUnsaved );

    TrackingStore delayedStore;
    QCOMPARE( delayedStore.open( delayedPath ), TrackingStore::OpenResult::Opened );
    QCOMPARE( eventTypes( delayedStore, delayedId ), QStringList( { "start", "provider_started", "stop" } ) );

    QVERIFY( delayed.discard() ); // allowed once the stop is done
  }

  // a provider that refuses the stop: stop() returns at once instead of waiting for a confirmation
  {
    const QString refusingPath = dir.filePath( QStringLiteral( "refusing/tracking.db" ) );
    const Clock testClock = clock.clock();
    TrackingController refusing( refusingPath, [refusingPath, testClock]() -> std::unique_ptr<AbstractTrackingProvider>
    {
      return std::make_unique<RefusingStopTrackingProvider>( std::make_unique<DesktopTrackingProvider>( refusingPath, testSourceSettings(), testClock ) );
    }, testClock );

    QVERIFY( refusing.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) );

    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY( !refusing.stop() );
    QVERIFY( elapsed.elapsed() < TrackingController::STOP_TIMEOUT_MS / 2 );
    QCOMPARE( refusing.state(), TrackingController::Recording );
    QVERIFY( refusing.provider() ); // still attached, so a later stop or discard can use it
    QVERIFY( refusing.pause() ); // and other commands aren't refused as "waiting for the stop"
  }

  // a provider that never starts: the session is discarded at once, so nothing is left to recover
  {
    const QString neverPath = dir.filePath( QStringLiteral( "never/tracking.db" ) );
    TrackingController never( neverPath, []() { return std::make_unique<NeverStartingTrackingProvider>(); }, clock.clock() );

    QVERIFY( !never.start( QStringLiteral( "p" ), QStringLiteral( "l" ) ) );
    QCOMPARE( never.state(), TrackingController::Idle );

    TrackingStore neverStore;
    QCOMPARE( neverStore.open( neverPath ), TrackingStore::OpenResult::Opened );
    QVERIFY( !neverStore.openSession().has_value() );
    const QVector<Session> sessions = neverStore.sessions();
    QCOMPARE( sessions.size(), 1 );
    QCOMPARE( Tracking::toString( sessions.at( 0 ).state ), Tracking::toString( SessionState::Discarded ) );
    QCOMPARE( eventTypes( neverStore, sessions.at( 0 ).id ), QStringList( { "start", "discard" } ) );
    const Event discardEvent = neverStore.eventsOf( sessions.at( 0 ).id ).last();
    QCOMPARE( discardEvent.origin, QStringLiteral( "controller" ) );
    QCOMPARE( discardEvent.details.value( QStringLiteral( "reason" ) ).toString(), QStringLiteral( "provider_not_started" ) );
  }

  // a store that can't be opened is retried, here on the next start
  {
    const QString blocker = dir.filePath( QStringLiteral( "blocker" ) );
    QFile blockerFile( blocker );
    QVERIFY( blockerFile.open( QIODevice::WriteOnly ) ); // a file where the store's directory should be
    blockerFile.close();

    const QString blockedPath = blocker + QStringLiteral( "/tracking.db" );
    QPointer<DesktopTrackingProvider> blockedProvider;
    TrackingController blocked( blockedPath, desktopFactory( blockedPath, clock.clock(), blockedProvider ), clock.clock() );
    QVERIFY( !blocked.storeAvailable() );

    QSignalSpy availableSpy( &blocked, &TrackingController::storeAvailableChanged );
    QVERIFY( !blocked.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) );
    QVERIFY( availableSpy.isEmpty() );

    QVERIFY( QFile::remove( blocker ) );
    QVERIFY( blocked.start( QStringLiteral( "workspace/project" ), QStringLiteral( "layer" ) ) );
    QVERIFY( blocked.storeAvailable() );
    QCOMPARE( availableSpy.count(), 1 );
    QCOMPARE( blocked.state(), TrackingController::Recording );
  }
}

void TestPosition::testTrackingControllerInterruption()
{
  // a simulated app restart: the controller and its provider are destroyed without stop
  {
    QTemporaryDir dir;
    const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
    ManualClock clock;
    QPointer<DesktopTrackingProvider> provider;

    qint64 id = -1;
    QDateTime startedAt;
    {
      TrackingController controller( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
      startedAt = clock.now;
      QVERIFY( controller.start( QStringLiteral( "p" ), QStringLiteral( "l" ) ) );
      id = controller.sessionId();
      stepProvider( provider, clock.now, 3 );
    }
    QVERIFY( !provider );

    TrackingStore store;
    QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
    QCOMPARE( Tracking::toString( store.session( id )->state ), Tracking::toString( SessionState::Recording ) );
    const QDateTime lastPositionTime = store.lastPosition( id )->fix.time;

    // noticed ten minutes later, at the next app start
    clock.advanceSecs( 600 );
    TrackingController restarted( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
    QCOMPARE( restarted.state(), TrackingController::Interrupted );
    QCOMPARE( restarted.sessionId(), id );
    QCOMPARE( restarted.interruptionCause(), QStringLiteral( "unknown" ) );

    // the stretch is closed at the last position, so the gap doesn't count
    QCOMPARE( restarted.interruptedAt(), lastPositionTime );
    QCOMPARE( restarted.recordedMs(), startedAt.msecsTo( lastPositionTime ) );

    const QVector<Event> events = store.eventsOf( id );
    QCOMPARE( eventTypes( store, id ), QStringList( { "start", "provider_started", "interruption" } ) );
    const Event &interruption = events.last();
    QCOMPARE( interruption.origin, QStringLiteral( "controller" ) );
    QCOMPARE( interruption.details.value( QStringLiteral( "cause" ) ).toString(), QStringLiteral( "unknown" ) );
    QCOMPARE( interruption.details.value( QStringLiteral( "position_count" ) ).toInt(), 3 );
    QCOMPARE( interruption.details.value( QStringLiteral( "last_position_time" ) ).toString(), formatTime( lastPositionTime ) );

    // a second check changes nothing
    restarted.checkProvider();
    QCOMPARE( store.eventsOf( id ).size(), 3 );
  }
}

void TestPosition::testTrackingControllerRecovery()
{
  QTemporaryDir dir;
  const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
  ManualClock clock;
  QPointer<DesktopTrackingProvider> provider;

  TrackingStore store;
  QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );

  // leaves an interrupted session behind and returns a controller that found it
  auto interruptedSession = [&]() -> std::unique_ptr<TrackingController>
  {
    {
      TrackingController controller( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
      if ( !controller.start( QStringLiteral( "p" ), QStringLiteral( "l" ) ) )
        return nullptr;
      stepProvider( provider, clock.now, 4 );
    }
    clock.advanceSecs( 60 );
    return std::make_unique<TrackingController>( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
  };

  // Resume: a new provider continues the same session in a new stretch
  {
    std::unique_ptr<TrackingController> controller = interruptedSession();
    QVERIFY( controller );
    QCOMPARE( controller->state(), TrackingController::Interrupted );
    const qint64 id = controller->sessionId();

    QVERIFY( controller->resumeInterrupted() );
    QCOMPARE( controller->state(), TrackingController::Recording );
    QCOMPARE( controller->sessionId(), id );
    QCOMPARE( store.session( id )->currentStretch, 1 );
    QVERIFY( provider );

    stepProvider( provider, clock.now, 2 );
    QCOMPARE( store.lastPosition( id )->stretch, 1 );

    QStringList types = eventTypes( store, id );
    QCOMPARE( types.mid( 2 ), QStringList( { "interruption", "recovery_choice", "provider_started" } ) );
    QCOMPARE( store.eventsOf( id ).at( 3 ).details.value( QStringLiteral( "choice" ) ).toString(), QStringLiteral( "resume" ) );

    QVERIFY( controller->stop() );
    QVERIFY( controller->discard() ); // from stopped-unsaved: a plain discard event
    QCOMPARE( controller->state(), TrackingController::Idle );
    QCOMPARE( eventTypes( store, id ).last(), QStringLiteral( "discard" ) );
  }

  // Stop & save: stopped without a provider and without a final point
  {
    std::unique_ptr<TrackingController> controller = interruptedSession();
    QVERIFY( controller );
    const qint64 id = controller->sessionId();
    const qint64 positions = store.positionCount( id );

    QVERIFY( controller->stopInterrupted() );
    QCOMPARE( controller->state(), TrackingController::StoppedUnsaved );
    QCOMPARE( store.positionCount( id ), positions );
    QCOMPARE( eventTypes( store, id ).last(), QStringLiteral( "recovery_choice" ) );
    QCOMPARE( store.eventsOf( id ).last().details.value( QStringLiteral( "choice" ) ).toString(), QStringLiteral( "stop" ) );

    QVERIFY( controller->discard() );
  }

  // Discard: positions deleted, events kept
  {
    std::unique_ptr<TrackingController> controller = interruptedSession();
    QVERIFY( controller );
    const qint64 id = controller->sessionId();

    QVERIFY( controller->discard() );
    QCOMPARE( controller->state(), TrackingController::Idle );
    QCOMPARE( Tracking::toString( store.session( id )->state ), Tracking::toString( SessionState::Discarded ) );
    QCOMPARE( store.positionCount( id ), 0 );
    QCOMPARE( eventTypes( store, id ), QStringList( { "start", "provider_started", "interruption", "recovery_choice" } ) );
    QCOMPARE( store.eventsOf( id ).last().details.value( QStringLiteral( "choice" ) ).toString(), QStringLiteral( "discard" ) );

    // recovery choices only apply to an interrupted session
    QVERIFY( !controller->resumeInterrupted() );
    QVERIFY( !controller->stopInterrupted() );
  }
}

void TestPosition::testInterruptionClassifier()
{
  using namespace InterruptionClassifier;
  const ContextFlags flags;

  auto exit = []( int reason )
  {
    ExitInfo info;
    info.reason = reason;
    return std::optional<ExitInfo>( info );
  };

  // a cause the provider recorded itself wins over exit info
  QCOMPARE( Tracking::toString( classify( InterruptionCause::UserClose, exit( AndroidExitReason::Crash ), flags ) ), Tracking::toString( InterruptionCause::UserClose ) );
  QCOMPARE( Tracking::toString( classify( InterruptionCause::PermissionRevoked, exit( AndroidExitReason::LowMemory ), flags ) ), Tracking::toString( InterruptionCause::PermissionRevoked ) );
  QCOMPARE( Tracking::toString( classify( InterruptionCause::LocationOff, std::nullopt, flags ) ), Tracking::toString( InterruptionCause::LocationOff ) );
  QCOMPARE( Tracking::toString( classify( InterruptionCause::UserClose, exit( AndroidExitReason::UserRequested ), flags ) ), Tracking::toString( InterruptionCause::UserClose ) );

  // without a recorded cause the exit reason decides; without either it's unknown
  QCOMPARE( Tracking::toString( classify( std::nullopt, exit( AndroidExitReason::Crash ), flags ) ), Tracking::toString( InterruptionCause::Crash ) );
  QCOMPARE( Tracking::toString( classify( InterruptionCause::Unknown, exit( AndroidExitReason::Crash ), flags ) ), Tracking::toString( InterruptionCause::Crash ) );
  QCOMPARE( Tracking::toString( classify( std::nullopt, std::nullopt, flags ) ), Tracking::toString( InterruptionCause::Unknown ) );

  // context flags don't change the cause
  ContextFlags optimised;
  optimised.batteryOptimized = true;
  optimised.powerSave = true;
  QCOMPARE( Tracking::toString( classify( std::nullopt, std::nullopt, optimised ) ), Tracking::toString( InterruptionCause::Unknown ) );

  // every exit-reason mapping
  const QVector<QPair<int, InterruptionCause>> mappings =
  {
    { AndroidExitReason::Unknown, InterruptionCause::Unknown },
    { AndroidExitReason::ExitSelf, InterruptionCause::Unknown },
    { AndroidExitReason::Signaled, InterruptionCause::KilledBySystem },
    { AndroidExitReason::LowMemory, InterruptionCause::LowMemory },
    { AndroidExitReason::Crash, InterruptionCause::Crash },
    { AndroidExitReason::CrashNative, InterruptionCause::Crash },
    { AndroidExitReason::Anr, InterruptionCause::Crash },
    { AndroidExitReason::InitializationFailure, InterruptionCause::Unknown },
    { AndroidExitReason::PermissionChange, InterruptionCause::PermissionRevoked },
    { AndroidExitReason::ExcessiveResourceUsage, InterruptionCause::KilledBySystem },
    { AndroidExitReason::UserRequested, InterruptionCause::KilledBySystem },
    { AndroidExitReason::UserStopped, InterruptionCause::UserClose },
    { AndroidExitReason::DependencyDied, InterruptionCause::Unknown },
    { AndroidExitReason::Other, InterruptionCause::KilledBySystem },
    { AndroidExitReason::Freezer, InterruptionCause::KilledBySystem },
    { AndroidExitReason::PackageStateChange, InterruptionCause::Unknown },
    { AndroidExitReason::PackageUpdated, InterruptionCause::AppUpdate },
    { 999, InterruptionCause::Unknown },
  };
  for ( const auto &mapping : mappings )
  {
    QVERIFY2( causeFromExitReason( mapping.first ) == mapping.second, qPrintable( QStringLiteral( "exit reason %1" ).arg( mapping.first ) ) );
  }
}

void TestPosition::testTrackingControllerDiagnostics()
{
  QTemporaryDir dir;
  const QString path = dir.filePath( QStringLiteral( "tracking.db" ) );
  const QString logPath = dir.filePath( QStringLiteral( "test.log" ) );

  const QString previousLog = CoreUtils::logFilename();
  CoreUtils::setLogFilename( logPath );

  ManualClock clock;
  QPointer<DesktopTrackingProvider> provider;
  qint64 id = -1;
  {
    TrackingController controller( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
    QVERIFY( controller.start( QStringLiteral( "p" ), QStringLiteral( "l" ) ) );
    id = controller.sessionId();
    stepProvider( provider, clock.now, 5 );
    QVERIFY( controller.pause() ); // refresh drains the outbox
  }
  clock.advanceSecs( 60 );
  {
    TrackingController restarted( path, desktopFactory( path, clock.clock(), provider ), clock.clock() );
    QCOMPARE( restarted.state(), TrackingController::Interrupted );
  }

  CoreUtils::setLogFilename( previousLog );

  QFile logFile( logPath );
  QVERIFY( logFile.open( QIODevice::ReadOnly ) );
  const QString log = QString::fromUtf8( logFile.readAll() );

  // the provider's outbox ended up in the diagnostic log, tagged with the session
  QVERIFY( log.contains( QStringLiteral( "PositionTracking: [session %1] Desktop tracking provider started" ).arg( id ) ) );
  QVERIFY( log.contains( QStringLiteral( "[session %1] Interrupted" ).arg( id ) ) );

  TrackingStore store;
  QCOMPARE( store.open( path ), TrackingStore::OpenResult::Opened );
  QVERIFY( store.takeOutbox().isEmpty() );

  // no coordinates in the log or in any event's details (the simulated track runs around 17.107 E, 48.103 N)
  const QStringList coordinates = { QStringLiteral( "17.10" ), QStringLiteral( "48.10" ) };
  QString details;
  for ( const Event &e : store.eventsOf( id ) )
    details += QString::fromUtf8( QJsonDocument( e.details ).toJson( QJsonDocument::Compact ) );
  for ( const QString &coordinate : coordinates )
  {
    QVERIFY2( !log.contains( coordinate ), qPrintable( log ) );
    QVERIFY2( !details.contains( coordinate ), qPrintable( details ) );
  }
}
