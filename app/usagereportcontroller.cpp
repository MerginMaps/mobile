/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "usagereportcontroller.h"
#include "appsettings.h"
#include "coreutils.h"
#include "inpututils.h"
#include "merginapi.h"
#include "merginservertype.h"
#include "merginworkspaceinfo.h"
#include "localprojectsmanager.h"
#include "merginprojectmetadata.h"

#include <QDateTime>
#include <QJSEngine>
#include <QQmlEngine>
#include <QJsonObject>
#include <QSettings>
#include <QSysInfo>
#include <QUuid>

static const int USAGE_REPORT_INTERVAL_SECS = 7 * 24 * 3600; // 1 week
static const int SNAPSHOT_CHECK_INTERVAL_MS = 60 * 60 * 1000; // 1 hour, also the delay before retrying a failed snapshot
static const int SNAPSHOT_FIRST_CHECK_DELAY_MS = 60 * 1000; // give MerginApi time to fetch the server info after start-up
static const int CONNECTIVITY_CHECK_INTERVAL_MS = 5 * 60 * 1000; // 5 minutes

//! Key of the usage report setting, relative to the QSettings root
static QString usageReportKey( const QString &key )
{
  return AppSettings::USAGE_REPORT_GROUP + QStringLiteral( "/" ) + key;
}

//! Key of the accumulated data entry, relative to the QSettings root
static QString usageDataKey( const QString &key )
{
  return usageReportKey( QStringLiteral( "data" ) + QStringLiteral( "/" ) + key );
}

UsageReportController::UsageReportController( AppSettings *appSettings,
    LocalProjectsManager *localProjectsManager,
    MerginApi *merginApi,
    QObject *parent )
  : QObject( parent )
  , mAppSettings( appSettings )
  , mLocalProjectsManager( localProjectsManager )
  , mMerginApi( merginApi )
{
  Q_ASSERT( !sInstance );
  sInstance = this;

  connect( &mPingTimer, &QTimer::timeout, this, &UsageReportController::checkConnectivity );
  connect( mMerginApi, &MerginApi::internetConnectionChecked, this, &UsageReportController::onInternetConnectionChecked );
  connect( mMerginApi, &MerginApi::usageReportSent, this, &UsageReportController::onUsageReportSent );
  connect( mMerginApi, &MerginApi::workspaceServiceDetailsFinished, this, &UsageReportController::onWorkspaceServiceDetailsFinished );
  connect( &mSnapshotTimer, &QTimer::timeout, this, &UsageReportController::trySubmitSnapshot );

  connect( mAppSettings, &AppSettings::usageReportEnabledChanged, this, [this]( bool enabled )
  {
    if ( !enabled )
    {
      mPingTimer.stop();
      mSnapshotTimer.stop();

      // opt-out cleared the data, the result of a snapshot in flight must not reset data collected after opting in again
      if ( mSnapshotInFlight )
        mSnapshotDiscarded = true;
      mSentData.clear();
    }
    else
    {
      mPingTimer.start( CONNECTIVITY_CHECK_INTERVAL_MS );
      startSnapshotTimer();
    }
  } );
}

UsageReportController::~UsageReportController()
{
  if ( sInstance == this )
    sInstance = nullptr;
}

UsageReportController *UsageReportController::create( QQmlEngine *, QJSEngine *jsEngine )
{
  Q_ASSERT( sInstance );
  // the engine has to have the same thread affinity as the singleton
  Q_ASSERT( jsEngine->thread() == sInstance->thread() );

  // owned by main(), the engine must not delete it
  QJSEngine::setObjectOwnership( sInstance, QJSEngine::CppOwnership );
  return sInstance;
}

bool UsageReportController::isEnabled() const
{
  return mAppSettings && mLocalProjectsManager && mMerginApi && mAppSettings->usageReportEnabled();
}

void UsageReportController::trackFeature( const QString &key )
{
  if ( !isEnabled() ) return;
  QSettings().setValue( usageDataKey( key ), true );
}

void UsageReportController::incrementCounter( const QString &key, int amount )
{
  if ( !isEnabled() ) return;
  QSettings s;
  const QString fullKey = usageDataKey( key );
  s.setValue( fullKey, s.value( fullKey, 0 ).toInt() + amount );
}

void UsageReportController::setData( const QString &key, const QVariant &value )
{
  if ( !isEnabled() ) return;
  QSettings().setValue( usageDataKey( key ), value );
}

void UsageReportController::trackExternalProvider( const QString &providerId, const QString &providerType, const QString &providerName )
{
  if ( !isEnabled() ) return;

  const QString connectionType = InputUtils::externalConnectionType( providerId, providerType );
  if ( connectionType.isEmpty() )
    return;

  trackFeature( QStringLiteral( "external_gps" ) );
  setData( QStringLiteral( "external_receiver_type" ), connectionType );
  setData( QStringLiteral( "external_receiver_brand" ), InputUtils::externalProviderBrand( providerType, providerName ) );
}

void UsageReportController::startProjectLoadTimer()
{
  if ( !isEnabled() ) return;
  mProjectLoadTimer.start();
}

void UsageReportController::finishProjectLoadTimer()
{
  if ( !isEnabled() || !mProjectLoadTimer.isValid() ) return;

  const qint64 elapsed = mProjectLoadTimer.elapsed();
  QSettings s;
  const QString totalTimeKey = usageDataKey( QStringLiteral( "total_load_time_ms" ) );
  const QString loadCountKey = usageDataKey( QStringLiteral( "load_count" ) );
  s.setValue( totalTimeKey, s.value( totalTimeKey, 0 ).toLongLong() + elapsed );
  s.setValue( loadCountKey, s.value( loadCountKey, 0 ).toInt() + 1 );
  mProjectLoadTimer.invalidate();
}

void UsageReportController::startPingTimer()
{
  if ( !isEnabled() ) return;
  mPingTimer.start( CONNECTIVITY_CHECK_INTERVAL_MS );
}

void UsageReportController::startSnapshotTimer()
{
  if ( !isEnabled() ) return;

  // Start the first period right away, the check below is delayed
  QSettings settings;
  if ( !settings.contains( usageReportKey( QStringLiteral( "last_reported_at" ) ) ) && !settings.contains( usageReportKey( QStringLiteral( "period_started_at" ) ) ) )
    settings.setValue( usageReportKey( QStringLiteral( "period_started_at" ) ), QDateTime::currentDateTimeUtc() );

  // The snapshot is checked once shortly after start-up and then every hour. This covers long-running
  // sessions (common on mobile) and retries a failed snapshot, as a failed attempt keeps the snapshot due.
  mSnapshotTimer.start( SNAPSHOT_CHECK_INTERVAL_MS );
  QTimer::singleShot( SNAPSHOT_FIRST_CHECK_DELAY_MS, this, &UsageReportController::trySubmitSnapshot );
}

void UsageReportController::checkConnectivity()
{
  if ( !isEnabled() ) return;

  // the result is counted in onInternetConnectionChecked()
  mMerginApi->checkInternetConnection();
}

void UsageReportController::onInternetConnectionChecked( bool isOnline )
{
  incrementCounter( QStringLiteral( "ping_total_count" ) );
  incrementCounter( isOnline ? QStringLiteral( "ping_success_count" ) : QStringLiteral( "ping_fail_count" ) );
}

QVariantMap UsageReportController::emptyUsageDataMap() const
{
  QVariantMap data;

  // Boolean feature flags
  data.insert( QStringLiteral( "filtering" ), false );
  data.insert( QStringLiteral( "map_sketching" ), false );
  data.insert( QStringLiteral( "map_measuring" ), false );
  data.insert( QStringLiteral( "external_gps" ), false );
  data.insert( QStringLiteral( "reuse_last_value" ), false );
  data.insert( QStringLiteral( "bulk_editing" ), false );
  data.insert( QStringLiteral( "photo_sketching" ), false );
  data.insert( QStringLiteral( "created_project" ), false );
  data.insert( QStringLiteral( "stakeout" ), false );
  data.insert( QStringLiteral( "layers_search" ), false );
  data.insert( QStringLiteral( "features_search" ), false );

  // Numeric counters
  data.insert( QStringLiteral( "captured_images" ), 0 );
  data.insert( QStringLiteral( "attached_images" ), 0 );
  data.insert( QStringLiteral( "workspace_switches" ), 0 );
  data.insert( QStringLiteral( "ping_success_count" ), 0 );
  data.insert( QStringLiteral( "ping_fail_count" ), 0 );
  data.insert( QStringLiteral( "ping_total_count" ), 0 );
  data.insert( QStringLiteral( "avg_project_load_time_ms" ), 0 );

  // String data
  data.insert( QStringLiteral( "external_receiver_type" ), QString() );
  data.insert( QStringLiteral( "external_receiver_brand" ), QString() );
  data.insert( QStringLiteral( "industry" ), mMerginApi->workspaceInfo()->industry() );

  return data;
}

// Temporary: bypass interval check for testing
void UsageReportController::forceSubmitSnapshot()
{
  submitSnapshot( true );
}

// Temporary: indirection to support forceSubmitSnapshot — collapse back to trySubmitSnapshot() when removing
void UsageReportController::trySubmitSnapshot()
{
  submitSnapshot( false );
}

void UsageReportController::submitSnapshot( bool force )
{
  if ( !isEnabled() || mSnapshotInFlight )
    return;

  QSettings settings;
  const QDateTime lastReported = settings.value( usageReportKey( QStringLiteral( "last_reported_at" ) ) ).toDateTime();
  const QDateTime now = QDateTime::currentDateTimeUtc();

  if ( !force )
  {
    // The first period starts when the user opts in, there is no data to report before that
    QDateTime periodStart = lastReported;
    if ( !periodStart.isValid() )
    {
      periodStart = settings.value( usageReportKey( QStringLiteral( "period_started_at" ) ) ).toDateTime();
      if ( !periodStart.isValid() )
      {
        settings.setValue( usageReportKey( QStringLiteral( "period_started_at" ) ), now );
        return;
      }
    }

    if ( periodStart.secsTo( now ) < USAGE_REPORT_INTERVAL_SECS )
      return;
  }

  // plan and industry are fetched only for the snapshot, the snapshot is sent in onWorkspaceServiceDetailsFinished()
  mSnapshotInFlight = true;
  mFetchingServiceDetails = true;
  mMerginApi->getWorkspaceServiceDetails();
}

void UsageReportController::onWorkspaceServiceDetailsFinished()
{
  if ( !mFetchingServiceDetails )
    return;

  mFetchingServiceDetails = false;

  if ( mSnapshotDiscarded || !isEnabled() )
  {
    mSnapshotInFlight = false;
    mSnapshotDiscarded = false;
    return;
  }

  QVariantMap sentData;
  const QJsonObject body = buildSnapshot( sentData );

  mSentData = sentData;
  mMerginApi->sendUsageReport( body );
}

QJsonObject UsageReportController::buildSnapshot( QVariantMap &sentData )
{
  QSettings settings;
  const QDateTime lastReported = settings.value( usageReportKey( QStringLiteral( "last_reported_at" ) ) ).toDateTime();
  const QDateTime now = QDateTime::currentDateTimeUtc();

  // Ensure telemetry UUID exists (separate from the device UUID)
  QString telemetryId = settings.value( usageReportKey( QStringLiteral( "telemetry_id" ) ) ).toString();
  if ( telemetryId.isEmpty() )
  {
    telemetryId = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );
    settings.setValue( usageReportKey( QStringLiteral( "telemetry_id" ) ), telemetryId );
  }

  // Collect static data
  QVariantMap properties;
  properties.insert( QStringLiteral( "app_language" ), QLocale().name() );
  properties.insert( QStringLiteral( "system_language" ), QLocale::system().name() );
  properties.insert( QStringLiteral( "device_manufacturer" ), InputUtils::getManufacturer() );
  properties.insert( QStringLiteral( "device_model" ), InputUtils::getDeviceModel() );
  properties.insert( QStringLiteral( "app_version" ), CoreUtils::appVersion() );
  properties.insert( QStringLiteral( "platform" ), InputUtils::appPlatform() );
  properties.insert( QStringLiteral( "os_version" ), QSysInfo::productVersion() );
  properties.insert( QStringLiteral( "project_count" ), mLocalProjectsManager->projects().count() );

  // Only external providers are saved, the internal ones are always available
  properties.insert( QStringLiteral( "num_external_providers" ), mAppSettings->savedPositionProviders().count() );
  properties.insert( QStringLiteral( "autosync" ), mAppSettings->autosyncAllowed() );
  properties.insert( QStringLiteral( "project_highest_role" ), projectHighestRole() );

  // Server info
  const MerginServerType::ServerType serverType = mMerginApi->serverType();
  QString serverTypeStr;
  switch ( serverType )
  {
    case MerginServerType::SAAS: serverTypeStr = QStringLiteral( "saas" ); break;
    case MerginServerType::EE:   serverTypeStr = QStringLiteral( "ee" );   break;
    case MerginServerType::CE:   serverTypeStr = QStringLiteral( "ce" );   break;
    default:                     serverTypeStr = QStringLiteral( "old" );  break;
  }
  properties.insert( QStringLiteral( "server_type" ), serverTypeStr );
  properties.insert( QStringLiteral( "server_version" ), mMerginApi->apiVersion() );
  properties.insert( QStringLiteral( "plan" ), QVariantMap
  {
    { QStringLiteral( "name" ), mMerginApi->workspaceInfo()->planName() },
    { QStringLiteral( "alias" ), mMerginApi->workspaceInfo()->planAlias() }
  } );

  // Defaults for all dynamic fields, this ensures every key is always present in the snapshot
  // Actual values from QSettings will overwrite these below
  properties.insert( emptyUsageDataMap() );

  // Merge accumulated dynamic data (overwrites defaults with actual values)
  settings.beginGroup( usageReportKey( QStringLiteral( "data" ) ) );
  const QStringList keys = settings.childKeys();
  sentData.clear();
  for ( const QString &key : keys )
  {
    const QVariant stored = settings.value( key );
    sentData.insert( key, stored );

    // Not every platform keeps value types in QSettings (e.g. ini files on Android), values can be read back as strings.
    // Send the type of the default, so the payload is the same on all platforms.
    QVariant value = stored;
    const QVariant defaultValue = properties.value( key );
    if ( defaultValue.isValid() && value.metaType() != defaultValue.metaType() )
      value.convert( defaultValue.metaType() );
    properties.insert( key, value );
  }
  settings.endGroup();

  // Compute average project load time from running totals
  const qint64 totalMs = properties.value( QStringLiteral( "total_load_time_ms" ), 0 ).toLongLong();
  const int loadCount = properties.value( QStringLiteral( "load_count" ), 0 ).toInt();
  if ( loadCount > 0 )
    properties.insert( QStringLiteral( "avg_project_load_time_ms" ), totalMs / loadCount );
  properties.remove( QStringLiteral( "total_load_time_ms" ) );
  properties.remove( QStringLiteral( "load_count" ) );

  // Last reported at
  properties.insert( QStringLiteral( "last_reported_at" ), lastReported.isValid() ? lastReported.toString( Qt::ISODate ) : QString() );

  // QJsonObject keeps its keys sorted, so the snapshot is serialized in alphabetical order on every level
  return QJsonObject
  {
    { QStringLiteral( "telemetry_id" ), telemetryId },
    { QStringLiteral( "timestamp" ), now.toString( Qt::ISODate ) },
    { QStringLiteral( "properties" ), QJsonObject::fromVariantMap( properties ) }
  };
}

void UsageReportController::onUsageReportSent( bool success )
{
  if ( !mSnapshotInFlight || mFetchingServiceDetails )
    return;

  mSnapshotInFlight = false;
  const QVariantMap sentData = mSentData;
  mSentData.clear();
  const bool discarded = mSnapshotDiscarded;
  mSnapshotDiscarded = false;

  // On failure the data is kept for the next attempt
  // Skip if the user opted out meanwhile, opt-out already cleared the data (even if they opted in again since)
  if ( !success || discarded || !isEnabled() )
    return;

  QSettings s;
  // Reset sent data, keeping whatever changed while the request was in flight
  s.beginGroup( usageReportKey( QStringLiteral( "data" ) ) );
  for ( auto it = sentData.cbegin(); it != sentData.cend(); ++it )
  {
    const QVariant current = s.value( it.key() );
    if ( current == it.value() )
    {
      s.remove( it.key() );
      continue;
    }

    // counters incremented in the meantime keep only the new increments,
    // a lower value means the counter was reset (opt-out and back in), keep it as is
    bool sentIsNumber = false;
    bool currentIsNumber = false;
    const qlonglong sentNumber = it.value().toLongLong( &sentIsNumber );
    const qlonglong currentNumber = current.toLongLong( &currentIsNumber );
    if ( sentIsNumber && currentIsNumber && currentNumber >= sentNumber )
      s.setValue( it.key(), currentNumber - sentNumber );
  }
  s.endGroup();
  // Update last reported
  s.setValue( usageReportKey( QStringLiteral( "last_reported_at" ) ), QDateTime::currentDateTimeUtc() );
  emit snapshotSubmitted();
}

QString UsageReportController::projectHighestRole() const
{
  QStringList roles;
  const LocalProjectsList projects = mLocalProjectsManager->projects();
  for ( const LocalProject &project : projects )
    roles << MerginProjectMetadata::fromCachedJson( CoreUtils::getProjectMetadataPath( project.projectDir ) ).role;

  return highestRole( roles );
}

QString UsageReportController::highestRole( const QStringList &roles )
{
  // project roles from the lowest to the highest, same order as ProjectRole on the server
  static const QStringList ORDERED_ROLES = { QStringLiteral( "reader" ), QStringLiteral( "editor" ), QStringLiteral( "writer" ), QStringLiteral( "owner" ) };

  QString highest;
  for ( const QString &role : roles )
  {
    if ( role.isEmpty() )
      continue;

    if ( highest.isEmpty() || ORDERED_ROLES.indexOf( role ) > ORDERED_ROLES.indexOf( highest ) )
      highest = role;
  }
  return highest;
}
