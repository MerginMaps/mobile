/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "testusagereportcontroller.h"
#include "usagereportcontroller.h"
#include "appsettings.h"
#include "coreutils.h"

#include <QtTest/QtTest>
#include <QJsonDocument>
#include <QSettings>
#include <QUuid>

static QString usageReportKey( const QString &key )
{
  return AppSettings::USAGE_REPORT_GROUP + QStringLiteral( "/" ) + key;
}

static QString usageDataKey( const QString &key )
{
  return usageReportKey( QStringLiteral( "data" ) + QStringLiteral( "/" ) + key );
}

TestUsageReportController::TestUsageReportController( UsageReportController *controller, AppSettings *appSettings )
  : mController( controller )
  , mAppSettings( appSettings )
{
}

void TestUsageReportController::initTestCase()
{
  QVERIFY( mController );
  QVERIFY( mAppSettings );

  // the tests run with the settings of this device, keep them as they were
  mOriginalEnabled = mAppSettings->usageReportEnabled();
  QSettings settings;
  settings.beginGroup( AppSettings::USAGE_REPORT_GROUP );
  const QStringList keys = settings.allKeys();
  for ( const QString &key : keys )
    mOriginalSettings.insert( key, settings.value( key ) );
  settings.endGroup();
}

void TestUsageReportController::cleanupTestCase()
{
  mController->mSnapshotInFlight = false;
  mController->mSentData.clear();
  mAppSettings->setUsageReportEnabled( mOriginalEnabled );

  QSettings settings;
  settings.remove( AppSettings::USAGE_REPORT_GROUP );
  settings.beginGroup( AppSettings::USAGE_REPORT_GROUP );
  for ( auto it = mOriginalSettings.cbegin(); it != mOriginalSettings.cend(); ++it )
    settings.setValue( it.key(), it.value() );
  settings.endGroup();
}

void TestUsageReportController::init()
{
  mController->mSnapshotInFlight = false;
  mController->mFetchingServiceDetails = false;
  mController->mSnapshotDiscarded = false;
  mController->mSentData.clear();

  // opting out clears the data and the telemetry id
  mAppSettings->setUsageReportEnabled( true );
  mAppSettings->setUsageReportEnabled( false );
  mAppSettings->setUsageReportEnabled( true );
}

void TestUsageReportController::testSnapshotHasOnlyExpectedKeys()
{
  // record every kind of data the app collects
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ) );
  mController->trackExternalProvider( QStringLiteral( "AA:BB:CC:DD:EE:FF" ), QStringLiteral( "external_bt" ), QStringLiteral( "Leica GS18" ) );
  mController->startProjectLoadTimer();
  mController->finishProjectLoadTimer();

  QVariantMap sentData;
  const QJsonObject body = mController->buildSnapshot( sentData );

  const QStringList bodyKeys = body.keys();
  QCOMPARE( QSet<QString>( bodyKeys.cbegin(), bodyKeys.cend() ), QSet<QString>( { "telemetry_id", "timestamp", "properties" } ) );

  // any new key has to be added here deliberately
  const QSet<QString> expectedProperties =
  {
    // static data
    "app_language", "system_language", "device_manufacturer", "device_model", "app_version", "platform", "os_version",
    "project_count", "num_external_providers", "autosync", "project_highest_role", "server_type", "server_version", "plan", "last_reported_at",
    // feature flags
    "filtering", "map_sketching", "map_measuring", "external_gps", "reuse_last_value", "bulk_editing",
    "photo_sketching", "created_project", "stakeout", "layers_search", "features_search",
    // counters
    "captured_images", "attached_images", "workspace_switches", "ping_success_count", "ping_fail_count", "ping_total_count",
    "avg_project_load_time_ms",
    // strings
    "external_receiver_type", "external_receiver_brand", "industry"
  };

  const QStringList propertyKeys = body.value( QStringLiteral( "properties" ) ).toObject().keys();
  QCOMPARE( QSet<QString>( propertyKeys.cbegin(), propertyKeys.cend() ), expectedProperties );

  const QStringList planKeys = body.value( QStringLiteral( "properties" ) ).toObject().value( QStringLiteral( "plan" ) ).toObject().keys();
  QCOMPARE( QSet<QString>( planKeys.cbegin(), planKeys.cend() ), QSet<QString>( { "name", "alias" } ) );
}

void TestUsageReportController::testSnapshotKeysSorted()
{
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ) );

  QVariantMap sentData;
  const QJsonObject body = mController->buildSnapshot( sentData );

  // every key has to appear in the serialized JSON after the previous one in alphabetical order
  const auto verifySerializedInOrder = []( const QJsonObject & object )
  {
    QStringList keys = object.keys();
    keys.sort();
    const QByteArray json = QJsonDocument( object ).toJson( QJsonDocument::Compact );
    qsizetype previousPos = -1;
    for ( const QString &key : std::as_const( keys ) )
    {
      const qsizetype pos = json.indexOf( QStringLiteral( "\"%1\":" ).arg( key ).toUtf8(), previousPos + 1 );
      if ( pos <= previousPos )
        return false;
      previousPos = pos;
    }
    return true;
  };

  const QJsonObject properties = body.value( QStringLiteral( "properties" ) ).toObject();
  QVERIFY( verifySerializedInOrder( body ) );
  QVERIFY( verifySerializedInOrder( properties ) );
  QVERIFY( verifySerializedInOrder( properties.value( QStringLiteral( "plan" ) ).toObject() ) );
}

void TestUsageReportController::testSnapshotHasNoPersonalData()
{
  // the provider name and address are set by the user and can contain their name
  const QString providerName = QStringLiteral( "John Smith's Leica GS18" );
  const QString providerAddress = QStringLiteral( "AA:BB:CC:DD:EE:FF" );
  mController->trackExternalProvider( providerAddress, QStringLiteral( "external_bt" ), providerName );

  QVariantMap sentData;
  const QJsonObject body = mController->buildSnapshot( sentData );
  const QString json = QString::fromUtf8( QJsonDocument( body ).toJson( QJsonDocument::Compact ) );

  QCOMPARE( body.value( QStringLiteral( "properties" ) ).toObject().value( QStringLiteral( "external_receiver_brand" ) ).toString(), QStringLiteral( "Leica" ) );
  QVERIFY( !json.contains( QStringLiteral( "John" ), Qt::CaseInsensitive ) );
  QVERIFY( !json.contains( QStringLiteral( "Smith" ), Qt::CaseInsensitive ) );
  QVERIFY( !json.contains( providerAddress, Qt::CaseInsensitive ) );

  // the snapshot is identified by its own random id, never by the device id
  const QString telemetryId = body.value( QStringLiteral( "telemetry_id" ) ).toString();
  QVERIFY( !QUuid::fromString( telemetryId ).isNull() );
  QVERIFY( telemetryId != CoreUtils::deviceUuid() );
  QVERIFY( !json.contains( CoreUtils::deviceUuid(), Qt::CaseInsensitive ) );

  // the telemetry id stays the same until the user opts out
  QCOMPARE( mController->buildSnapshot( sentData ).value( QStringLiteral( "telemetry_id" ) ).toString(), telemetryId );
}

void TestUsageReportController::testSnapshotValues()
{
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ), 2 );

  QSettings().setValue( usageDataKey( QStringLiteral( "total_load_time_ms" ) ), 300 );
  QSettings().setValue( usageDataKey( QStringLiteral( "load_count" ) ), 3 );

  QVariantMap sentData;
  const QJsonObject properties = mController->buildSnapshot( sentData ).value( QStringLiteral( "properties" ) ).toObject();

  QCOMPARE( properties.value( QStringLiteral( "filtering" ) ).toBool(), true );
  QCOMPARE( properties.value( QStringLiteral( "map_sketching" ) ).toBool(), false );
  QCOMPARE( properties.value( QStringLiteral( "captured_images" ) ).toInt(), 2 );
  QCOMPARE( properties.value( QStringLiteral( "attached_images" ) ).toInt(), 0 );
  QCOMPARE( properties.value( QStringLiteral( "avg_project_load_time_ms" ) ).toInt(), 100 );
  QCOMPARE( properties.value( QStringLiteral( "last_reported_at" ) ).toString(), QString() );

  // every stored value is reported, so it can be reset once sent
  QCOMPARE( sentData.value( QStringLiteral( "captured_images" ) ).toInt(), 2 );
  QVERIFY( sentData.contains( QStringLiteral( "filtering" ) ) );
  QVERIFY( sentData.contains( QStringLiteral( "total_load_time_ms" ) ) );
}

void TestUsageReportController::testAutosyncIsStatic()
{
  const bool originalAutosync = mAppSettings->autosyncAllowed();
  QVariantMap sentData;

  // the setting at the time of the snapshot is reported
  mAppSettings->setAutosyncAllowed( true );
  QCOMPARE( mController->buildSnapshot( sentData ).value( QStringLiteral( "properties" ) ).toObject().value( QStringLiteral( "autosync" ) ).toBool(), true );

  // turning it on and off again within the period is not reported
  mAppSettings->setAutosyncAllowed( false );
  QCOMPARE( mController->buildSnapshot( sentData ).value( QStringLiteral( "properties" ) ).toObject().value( QStringLiteral( "autosync" ) ).toBool(), false );

  mAppSettings->setAutosyncAllowed( originalAutosync );
}

void TestUsageReportController::testHighestRole()
{
  QCOMPARE( UsageReportController::highestRole( {} ), QString() );
  QCOMPARE( UsageReportController::highestRole( { QString(), QString() } ), QString() );

  // roles are ordered reader < editor < writer < owner, whatever their order in the list
  QCOMPARE( UsageReportController::highestRole( { "reader", "editor" } ), QStringLiteral( "editor" ) );
  QCOMPARE( UsageReportController::highestRole( { "writer", "reader", "editor" } ), QStringLiteral( "writer" ) );
  QCOMPARE( UsageReportController::highestRole( { "owner", "writer", QString() } ), QStringLiteral( "owner" ) );

  // an unknown role is reported only when there is no known role
  QCOMPARE( UsageReportController::highestRole( { "superuser" } ), QStringLiteral( "superuser" ) );
  QCOMPARE( UsageReportController::highestRole( { "superuser", "reader" } ), QStringLiteral( "reader" ) );
  QCOMPARE( UsageReportController::highestRole( { "reader", "superuser" } ), QStringLiteral( "reader" ) );
}

void TestUsageReportController::testSentDataResetAfterSuccess()
{
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ), 2 );

  QVariantMap sentData;
  mController->buildSnapshot( sentData );
  mController->mSnapshotInFlight = true;
  mController->mSentData = sentData;

  // the user takes another photo while the snapshot is being sent
  mController->incrementCounter( QStringLiteral( "captured_images" ) );

  QSignalSpy spy( mController, &UsageReportController::snapshotSubmitted );
  mController->onUsageReportSent( true );

  QCOMPARE( spy.count(), 1 );
  QVERIFY( !mController->mSnapshotInFlight );

  QSettings settings;
  QVERIFY( !settings.contains( usageDataKey( QStringLiteral( "filtering" ) ) ) );
  QCOMPARE( settings.value( usageDataKey( QStringLiteral( "captured_images" ) ) ).toInt(), 1 ); // only the new photo is left
  QVERIFY( settings.value( usageReportKey( QStringLiteral( "last_reported_at" ) ) ).toDateTime().isValid() );
}

void TestUsageReportController::testSentDataKeptAfterFailure()
{
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ), 2 );

  QVariantMap sentData;
  mController->buildSnapshot( sentData );
  mController->mSnapshotInFlight = true;
  mController->mSentData = sentData;

  QSignalSpy spy( mController, &UsageReportController::snapshotSubmitted );
  mController->onUsageReportSent( false );

  QCOMPARE( spy.count(), 0 );
  QVERIFY( !mController->mSnapshotInFlight );

  QSettings settings;
  QVERIFY( settings.value( usageDataKey( QStringLiteral( "filtering" ) ) ).toBool() );
  QCOMPARE( settings.value( usageDataKey( QStringLiteral( "captured_images" ) ) ).toInt(), 2 );
  QVERIFY( !settings.contains( usageReportKey( QStringLiteral( "last_reported_at" ) ) ) );
}

void TestUsageReportController::testSnapshotDiscardedAfterOptOut()
{
  mController->trackFeature( QStringLiteral( "filtering" ) );

  QVariantMap sentData;
  mController->buildSnapshot( sentData );
  mController->mSnapshotInFlight = true;
  mController->mSentData = sentData;

  // the user opts out and in again while the snapshot is being sent, and uses filtering again
  mAppSettings->setUsageReportEnabled( false );
  mAppSettings->setUsageReportEnabled( true );
  mController->trackFeature( QStringLiteral( "filtering" ) );

  QSignalSpy spy( mController, &UsageReportController::snapshotSubmitted );
  mController->onUsageReportSent( true );

  QCOMPARE( spy.count(), 0 );
  QVERIFY( !mController->mSnapshotInFlight );
  QVERIFY( !mController->mSnapshotDiscarded );

  // the data collected after opting in again belongs to the next snapshot
  QSettings settings;
  QVERIFY( settings.value( usageDataKey( QStringLiteral( "filtering" ) ) ).toBool() );
  QVERIFY( !settings.contains( usageReportKey( QStringLiteral( "last_reported_at" ) ) ) );
}

void TestUsageReportController::testOptOutClearsData()
{
  // every kind of accumulated data: feature flag, counter, string, load time
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ) );
  mController->trackExternalProvider( QStringLiteral( "AA:BB:CC:DD:EE:FF" ), QStringLiteral( "external_bt" ), QStringLiteral( "Emlid Reach" ) );
  mController->startProjectLoadTimer();
  mController->finishProjectLoadTimer();
  QVariantMap sentData;
  mController->buildSnapshot( sentData ); // creates the telemetry id
  QSettings().setValue( usageReportKey( QStringLiteral( "last_reported_at" ) ), QDateTime::currentDateTimeUtc() );
  {
    QSettings seeded;
    QVERIFY( seeded.contains( usageDataKey( QStringLiteral( "filtering" ) ) ) );
    QVERIFY( seeded.contains( usageDataKey( QStringLiteral( "captured_images" ) ) ) );
    QVERIFY( seeded.contains( usageDataKey( QStringLiteral( "external_receiver_type" ) ) ) );
    QVERIFY( seeded.contains( usageDataKey( QStringLiteral( "total_load_time_ms" ) ) ) );
    QVERIFY( seeded.contains( usageReportKey( QStringLiteral( "telemetry_id" ) ) ) );
  }
  const bool originalAutosync = mAppSettings->autosyncAllowed();
  const bool originalConsentAsked = mAppSettings->usageReportConsentAsked();
  mAppSettings->setUsageReportConsentAsked( true );

  mAppSettings->setUsageReportEnabled( false );

  QSettings settings;
  // the whole group is cleared, only the opt-out state and the consent asked flag are kept
  settings.beginGroup( AppSettings::USAGE_REPORT_GROUP );
  QStringList remainingKeys = settings.allKeys();
  settings.endGroup();
  remainingKeys.sort();
  QCOMPARE( remainingKeys, QStringList( { QStringLiteral( "consent_asked" ), QStringLiteral( "enabled" ) } ) );
  QCOMPARE( settings.value( usageReportKey( QStringLiteral( "consent_asked" ) ) ).toBool(), true );
  mAppSettings->setUsageReportConsentAsked( originalConsentAsked );
  QVERIFY( !settings.contains( usageDataKey( QStringLiteral( "filtering" ) ) ) );
  QVERIFY( !settings.contains( usageReportKey( QStringLiteral( "telemetry_id" ) ) ) );
  QVERIFY( !settings.contains( usageReportKey( QStringLiteral( "last_reported_at" ) ) ) );
  QVERIFY( !settings.contains( usageReportKey( QStringLiteral( "period_started_at" ) ) ) );
  QCOMPARE( settings.value( usageReportKey( QStringLiteral( "enabled" ) ) ).toBool(), false );

  // settings outside the usage report group are kept
  QCOMPARE( mAppSettings->autosyncAllowed(), originalAutosync );
  QCOMPARE( AppSettings().autosyncAllowed(), originalAutosync );

  // nothing is recorded while opted out
  mController->trackFeature( QStringLiteral( "filtering" ) );
  mController->incrementCounter( QStringLiteral( "captured_images" ) );
  QVERIFY( !settings.contains( usageDataKey( QStringLiteral( "filtering" ) ) ) );
  QVERIFY( !settings.contains( usageDataKey( QStringLiteral( "captured_images" ) ) ) );
}
