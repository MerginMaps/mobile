/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "appsettings.h"
#include "coreutils.h"

#include <QSettings>
#include <QFileInfo>

const QString AppSettings::POSITION_PROVIDERS_GROUP = QStringLiteral( "inputApp/positionProviders" );
const QString AppSettings::USAGE_REPORT_GROUP = QStringLiteral( "inputApp/usageReport" );
const QString AppSettings::USAGE_REPORT_DATA_KEY = QStringLiteral( "data" );
const QString AppSettings::USAGE_REPORT_TELEMETRY_ID_KEY = QStringLiteral( "telemetry_id" );
const QString AppSettings::USAGE_REPORT_LAST_REPORTED_KEY = QStringLiteral( "last_reported_at" );
const QString AppSettings::USAGE_REPORT_PERIOD_STARTED_KEY = QStringLiteral( "period_started_at" );
const QString AppSettings::USAGE_REPORT_ENABLED_KEY = QStringLiteral( "enabled" );
const QString AppSettings::USAGE_REPORT_CONSENT_ASKED_KEY = QStringLiteral( "consent_asked" );

AppSettings::AppSettings( QObject *parent ): QObject( parent )
{
  {
    QSettings settings;
    settings.beginGroup( USAGE_REPORT_GROUP );
    mUsageReportEnabled = settings.value( USAGE_REPORT_ENABLED_KEY, false ).toBool();
    mUsageReportConsentAsked = settings.value( USAGE_REPORT_CONSENT_ASKED_KEY, false ).toBool();
    settings.endGroup();
  }

  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  const QString path = settings.value( QStringLiteral( "defaultProject" ), "" ).toString();
  const QString layer = settings.value( QStringLiteral( "defaultLayer/" ) + path, "" ).toString();
  const double gpsTolerance = settings.value( QStringLiteral( "gpsTolerance" ), 10 ).toDouble();
  const int lineRecordingInterval = settings.value( QStringLiteral( "lineRecordingInterval" ), 3 ).toInt();
  int streamingIntervalType = settings.value( QStringLiteral( "intervalType" ), 0 ).toInt();
  const StreamingIntervalType::IntervalType intervalType = static_cast<StreamingIntervalType::IntervalType>( streamingIntervalType );
  const bool reuseLastEnteredValues = settings.value( QStringLiteral( "reuseLastEnteredValues" ), false ).toBool();
  const QString savedAppVersion = settings.value( QStringLiteral( "appVersion" ), QString() ).toString();
  const QString activeProviderId = settings.value( QStringLiteral( "activePositionProviderId" ) ).toString();
  const bool autosync = settings.value( QStringLiteral( "autosyncAllowed" ), false ).toBool();
  const double gpsHeight = settings.value( QStringLiteral( "gpsHeight" ), 0 ).toDouble();
  const QString ignoreMigrateVersion = settings.value( QStringLiteral( "ignoreMigrateVersion" ) ).toString();
  const bool autolockPosition = settings.value( QStringLiteral( "autolockPosition" ), true ).toBool();
  const bool mapRotationEnabled = settings.value( QStringLiteral( "mapRotationEnabled" ), false ).toBool();
  int hapticsTypeInt = settings.value( QStringLiteral( "hapticsType" ), 0 ).toInt();
  const HapticsType hapticsType = static_cast<HapticsType>( hapticsTypeInt );
  int startupBehaviorInt = settings.value( QStringLiteral( "startupBehavior" ), 0 ).toInt();
  const StartupBehavior startupBehavior = static_cast<StartupBehavior>( startupBehaviorInt );

  settings.endGroup();

  setDefaultProject( path );
  setActiveProject( path );
  setDefaultLayer( layer );
  setGpsAccuracyTolerance( gpsTolerance );
  setLineRecordingInterval( lineRecordingInterval );
  setIntervalType( intervalType );
  setReuseLastEnteredValues( reuseLastEnteredValues );
  setAppVersion( savedAppVersion );
  setActivePositionProviderId( activeProviderId );
  setAutosyncAllowed( autosync );
  setGpsAntennaHeight( gpsHeight );
  setIgnoreMigrateVersion( ignoreMigrateVersion );
  setAutolockPosition( autolockPosition );
  setMapRotationEnabled( mapRotationEnabled );
  setHapticsType( hapticsType );
  setStartupBehavior( startupBehavior );
}

QString AppSettings::defaultLayer() const
{
  return mDefaultLayers.value( mActiveProject );
}

void AppSettings::setDefaultLayer( const QString &value )
{
  if ( defaultLayer() != value )
  {
    setValue( QStringLiteral( "defaultLayer/" ) + mActiveProject, value );
    mDefaultLayers.insert( mActiveProject, value );
    emit defaultLayerChanged();
  }
}

QString AppSettings::defaultProject() const
{
  return mDefaultProject;
}

void AppSettings::setDefaultProject( const QString &value )
{
  if ( mDefaultProject != value )
  {
    mDefaultProject = value;
    setValue( "defaultProject", value );

    emit defaultProjectChanged();
  }
}

QString AppSettings::activeProject() const
{
  return mActiveProject;
}

void AppSettings::setActiveProject( const QString &value )
{
  if ( mActiveProject != value )
  {
    mActiveProject = value;

    emit activeProjectChanged();
  }
}

QString AppSettings::defaultProjectName() const
{
  if ( !mDefaultProject.isEmpty() )
  {
    const QFileInfo info( mDefaultProject );
    return info.baseName();
  }
  return { "" };
}

double AppSettings::gpsAccuracyTolerance() const
{
  return mGpsAccuracyTolerance;
}

void AppSettings::setGpsAccuracyTolerance( double value )
{
  if ( mGpsAccuracyTolerance != value )
  {
    mGpsAccuracyTolerance = value;
    setValue( "gpsTolerance", value );

    emit gpsAccuracyToleranceChanged();
  }
}

int AppSettings::lineRecordingInterval() const
{
  return mLineRecordingInterval;
}

void AppSettings::setLineRecordingInterval( int value )
{
  if ( mLineRecordingInterval != value )
  {
    mLineRecordingInterval = value;
    setValue( "lineRecordingInterval", value );

    emit lineRecordingIntervalChanged();
  }
}

StreamingIntervalType::IntervalType AppSettings::intervalType() const
{
  return mIntervalType;
}

void AppSettings::setIntervalType( const StreamingIntervalType::IntervalType intervalType )
{
  if ( mIntervalType != intervalType )
  {
    mIntervalType = intervalType;
    setValue( "intervalType", intervalType );

    emit intervalTypeChanged();
  }
}

bool AppSettings::reuseLastEnteredValues() const
{
  return mReuseLastEnteredValues;
}

void AppSettings::setReuseLastEnteredValues( const bool reuseLastEnteredValues )
{
  if ( mReuseLastEnteredValues != reuseLastEnteredValues )
  {
    setValue( "reuseLastEnteredValues", reuseLastEnteredValues );
    mReuseLastEnteredValues = reuseLastEnteredValues;
    emit reuseLastEnteredValuesChanged( mReuseLastEnteredValues );
  }
}

QString AppSettings::appVersion() const
{
  return mAppVersion;
}

void AppSettings::setAppVersion( const QString &newAppVersion )
{
  if ( mAppVersion == newAppVersion )
    return;

  mAppVersion = newAppVersion;
  setValue( QStringLiteral( "appVersion" ), newAppVersion );
  emit appVersionChanged( mAppVersion );
}

const QString &AppSettings::activePositionProviderId() const
{
  return mActivePositionProviderId;
}

void AppSettings::setActivePositionProviderId( const QString &id )
{
  if ( mActivePositionProviderId == id )
    return;

  mActivePositionProviderId = id;
  setValue( QStringLiteral( "activePositionProviderId" ), id );
  emit activePositionProviderIdChanged( mActivePositionProviderId );
}

QVariantList AppSettings::savedPositionProviders() const
{
  QSettings settings;
  QVariantList providers;

  const int size = settings.beginReadArray( POSITION_PROVIDERS_GROUP );

  for ( int i = 0; i < size; i++ )
  {
    settings.setArrayIndex( i );
    QStringList provider;
    provider << settings.value( "providerName" ).toString();
    provider << settings.value( "providerAddress" ).toString();
    provider << settings.value( "providerType" ).toString();
    providers.push_back( provider );
  }

  settings.endArray();

  return providers;
}

void AppSettings::savePositionProviders( const QVariantList &providers )
{
  QSettings settings;

  if ( settings.contains( POSITION_PROVIDERS_GROUP ) )
  {
    settings.remove( POSITION_PROVIDERS_GROUP );
  }

  settings.beginWriteArray( POSITION_PROVIDERS_GROUP );

  for ( int i = 0; i < providers.count(); i++ )
  {
    QVariantList provider = providers[i].toList();

    if ( provider.length() < 3 )
    {
      CoreUtils::log( QStringLiteral( "AppSettings" ), QStringLiteral( "Tried to save provider without sufficient data" ) );
      continue;
    }
    settings.setArrayIndex( i );

    settings.setValue( "providerName", provider[0] );
    settings.setValue( "providerAddress", provider[1] );
    settings.setValue( "providerType", provider[2] );
  }
  settings.endArray();
}

void AppSettings::setValue( const QString &key, const QVariant &value )
{
  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  settings.setValue( key, value );
  settings.endGroup();
}

QVariant AppSettings::value( const QString &key, const QVariant &defaultValue ) const
{
  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  QVariant value = settings.value( key, defaultValue );
  settings.endGroup();

  return value;
}

bool AppSettings::autosyncAllowed() const
{
  return mAutosyncAllowed;
}

void AppSettings::setAutosyncAllowed( const bool newAutosyncAllowed )
{
  if ( mAutosyncAllowed == newAutosyncAllowed )
    return;

  mAutosyncAllowed = newAutosyncAllowed;
  setValue( QStringLiteral( "autosyncAllowed" ), newAutosyncAllowed );
  emit autosyncAllowedChanged( mAutosyncAllowed );
}

bool AppSettings::autolockPosition() const
{
  return mAutolockPosition;
}

void AppSettings::setAutolockPosition( bool autolockPosition )
{
  if ( mAutolockPosition == autolockPosition )
    return;

  mAutolockPosition = autolockPosition;
  setValue( QStringLiteral( "autolockPosition" ), autolockPosition );
  emit autolockPositionChanged( mAutolockPosition );
}

bool AppSettings::mapRotationEnabled() const
{
  return mMapRotationEnabled;
}

void AppSettings::setMapRotationEnabled( bool mapRotationEnabled )
{
  if ( mMapRotationEnabled == mapRotationEnabled )
    return;

  mMapRotationEnabled = mapRotationEnabled;
  setValue( QStringLiteral( "mapRotationEnabled" ), mapRotationEnabled );
  emit mapRotationEnabledChanged( mMapRotationEnabled );
}

AppSettings::HapticsType AppSettings::hapticsType() const
{
  return mHapticsType;
}

void AppSettings::setHapticsType( const HapticsType hapticsType )
{
  if ( mHapticsType == hapticsType )
    return;

  setValue( QStringLiteral( "hapticsType" ), hapticsType );
  mHapticsType = hapticsType;
  emit hapticsTypeChanged( hapticsType );
}

AppSettings::StartupBehavior AppSettings::startupBehavior() const
{
  return mStartupBehavior;
}

void AppSettings::setStartupBehavior( const StartupBehavior startupBehavior )
{
  if ( mStartupBehavior == startupBehavior )
    return;

  setValue( QStringLiteral( "startupBehavior" ), startupBehavior );
  mStartupBehavior = startupBehavior;
  emit startupBehaviorChanged( startupBehavior );
}

double AppSettings::gpsAntennaHeight() const
{
  return std::round( mGpsAntennaHeight / 0.001 ) * 0.001;
}

void AppSettings::setGpsAntennaHeight( const double gpsAntennaHeight )
{
  double height = gpsAntennaHeight;
  if ( height <= 0 )
  {
    height = 0;
  }
  else
  {
    // keep 3 decimal places
    height = std::round( gpsAntennaHeight / 0.001 ) * 0.001;
  }
  if ( mGpsAntennaHeight != height )
  {
    mGpsAntennaHeight = height;
    setValue( "gpsHeight", height );

    emit gpsAntennaHeightChanged( height );
  }
}

QString AppSettings::ignoreMigrateVersion() const
{
  return mIgnoreMigrateVersion;
}

void AppSettings::setIgnoreMigrateVersion( const QString &version )
{
  if ( mIgnoreMigrateVersion == version )
    return;

  mIgnoreMigrateVersion = version;
  setValue( QStringLiteral( "ignoreMigrateVersion" ), version );
  emit ignoreMigrateVersionChanged();
}

QList<QVariant> AppSettings::windowPosition() const
{
  QVariantList windowPosition = value( QStringLiteral( "windowPosition" ), QVariantList() ).toList();
  if ( windowPosition.size() != 4 )
  {
    return {};
  }

  return windowPosition;
}

void AppSettings::setWindowPosition( const QList<QVariant> &newWindowPosition )
{
  setValue( QStringLiteral( "windowPosition" ), QVariant::fromValue( newWindowPosition ) );

  emit windowPositionChanged();
}

bool AppSettings::usageReportEnabled() const
{
  return mUsageReportEnabled;
}

void AppSettings::setUsageReportEnabled( bool enabled )
{
  if ( mUsageReportEnabled == enabled )
    return;

  mUsageReportEnabled = enabled;

  QSettings settings;
  settings.beginGroup( USAGE_REPORT_GROUP );
  if ( !mUsageReportEnabled )
  {
    // Opt-out: clear accumulated data and identity, preserve the consent asked flag
    settings.remove( USAGE_REPORT_DATA_KEY );
    settings.remove( USAGE_REPORT_TELEMETRY_ID_KEY );
    settings.remove( USAGE_REPORT_LAST_REPORTED_KEY );
    settings.remove( USAGE_REPORT_PERIOD_STARTED_KEY );
    settings.setValue( USAGE_REPORT_ENABLED_KEY, false );
  }
  else
  {
    settings.setValue( USAGE_REPORT_ENABLED_KEY, true );
  }
  settings.endGroup();

  emit usageReportEnabledChanged( mUsageReportEnabled );
}

bool AppSettings::usageReportConsentAsked() const
{
  return mUsageReportConsentAsked;
}

void AppSettings::setUsageReportConsentAsked( bool asked )
{
  if ( mUsageReportConsentAsked == asked )
    return;

  mUsageReportConsentAsked = asked;

  QSettings settings;
  settings.beginGroup( USAGE_REPORT_GROUP );
  settings.setValue( USAGE_REPORT_CONSENT_ASKED_KEY, asked );
  settings.endGroup();

  emit usageReportConsentAskedChanged( mUsageReportConsentAsked );
}

// Temporary: request an immediate usage snapshot for testing
void AppSettings::requestImmediateUsageSnapshot()
{
  emit immediateUsageSnapshotRequested();
}
