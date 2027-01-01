/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "desktoptrackingprovider.h"

#include <QJsonObject>

#include <cmath>

#include "trackingrules.h"

using namespace Tracking;

namespace
{
  constexpr double DEG_TO_RAD = 3.14159265358979323846 / 180.0;
  constexpr double RAD_TO_DEG = 180.0 / 3.14159265358979323846;
}

// ---- SimulatedTrackSource ----

SimulatedTrackSource::SimulatedTrackSource( const Settings &settings, Clock clock, QObject *parent )
  : QObject( parent )
  , mSettings( settings )
  , mClock( clock ? std::move( clock ) : Clock( &Tracking::systemNow ) )
{
  if ( mSettings.intervalMs <= 0 )
    mSettings.intervalMs = 1000;
  if ( mSettings.radiusMeters <= 0 )
    mSettings.radiusMeters = 100;
  if ( mSettings.accuracyPattern.isEmpty() )
    mSettings.accuracyPattern = { 5.0 };

  const quint32 seed = mSettings.seed != 0 ? mSettings.seed : std::random_device()();
  mGenerator.seed( seed );

  mTimer.setInterval( mSettings.intervalMs );
  connect( &mTimer, &QTimer::timeout, this, &SimulatedTrackSource::onTimer );
}

SimulatedTrackSource::~SimulatedTrackSource() = default;

const SimulatedTrackSource::Settings &SimulatedTrackSource::settings() const
{
  return mSettings;
}

void SimulatedTrackSource::start()
{
  if ( !mSettings.useTimer || mTimer.isActive() )
    return;

  // keep moving during the pause, so the gap between stretches is visible
  if ( mStoppedAt.isValid() )
  {
    const qint64 pausedMs = std::max<qint64>( 0, mStoppedAt.msecsTo( mClock() ) );
    advance( mSettings.speedMetersPerSecond * pausedMs / 1000.0 );
    mStoppedAt = QDateTime();
  }

  mTimer.start();
}

void SimulatedTrackSource::stop()
{
  if ( !mTimer.isActive() )
    return;

  mTimer.stop();
  mStoppedAt = mClock();
}

bool SimulatedTrackSource::isRunning() const
{
  return mTimer.isActive();
}

void SimulatedTrackSource::step( int count )
{
  for ( int i = 0; i < count; ++i )
  {
    const QDateTime time = mSettings.startTime.addMSecs( static_cast<qint64>( mStepIndex ) * mSettings.intervalMs );
    ++mStepIndex;
    emit fixProduced( makeFix( time ) );
  }
}

void SimulatedTrackSource::skip( int count )
{
  for ( int i = 0; i < count; ++i )
  {
    ++mStepIndex;
    advance( mSettings.speedMetersPerSecond * mSettings.intervalMs / 1000.0 );
  }
}

int SimulatedTrackSource::producedCount() const
{
  return mProducedCount;
}

void SimulatedTrackSource::onTimer()
{
  emit fixProduced( makeFix( mClock() ) );
}

void SimulatedTrackSource::advance( double meters )
{
  mTravelledMeters += meters;
}

Fix SimulatedTrackSource::makeFix( const QDateTime &time )
{
  std::uniform_real_distribution<double> accuracyNoise( 0.0, 0.5 );
  std::uniform_real_distribution<double> heightNoise( -1.0, 1.0 );

  // position on the circle around the start point, on a local tangent plane
  const double angle = mTravelledMeters / mSettings.radiusMeters;
  const double east = mSettings.radiusMeters * std::cos( angle );
  const double north = mSettings.radiusMeters * std::sin( angle );
  const double latitudeRad = mSettings.startLatitude * DEG_TO_RAD;

  Fix fix;
  fix.time = time.toUTC();
  fix.latitude = mSettings.startLatitude + ( north / TrackingRules::EARTH_MEAN_RADIUS_M ) * RAD_TO_DEG;
  fix.longitude = mSettings.startLongitude + ( east / ( TrackingRules::EARTH_MEAN_RADIUS_M * std::cos( latitudeRad ) ) ) * RAD_TO_DEG;
  fix.ellipsoidalHeight = mSettings.baseEllipsoidalHeight + heightNoise( mGenerator );
  fix.speed = mSettings.speedMetersPerSecond;

  const double accuracy = mSettings.accuracyPattern.at( mProducedCount % mSettings.accuracyPattern.size() );
  const double noise = accuracyNoise( mGenerator ); // always drawn, so the sequence doesn't depend on the pattern
  if ( accuracy > 0 )
  {
    fix.horizontalAccuracy = accuracy + noise;
    fix.verticalAccuracy = ( accuracy + noise ) * 1.5;
  }

  ++mProducedCount;
  advance( mSettings.speedMetersPerSecond * mSettings.intervalMs / 1000.0 );
  return fix;
}

// ---- DesktopTrackingProvider ----

DesktopTrackingProvider::DesktopTrackingProvider( const QString &storePath, const SimulatedTrackSource::Settings &settings, Clock clock, QObject *parent )
  : AbstractTrackingProvider( parent )
  , mStorePath( storePath )
  , mClock( clock ? std::move( clock ) : Clock( &Tracking::systemNow ) )
{
  mSource = std::make_unique<SimulatedTrackSource>( settings, mClock );
  connect( mSource.get(), &SimulatedTrackSource::fixProduced, this, &DesktopTrackingProvider::onFix );
}

DesktopTrackingProvider::~DesktopTrackingProvider()
{
  // intentionally writes nothing: a provider destroyed without stop() looks like a killed one
  mSource->stop();
}

QString DesktopTrackingProvider::name() const
{
  return QStringLiteral( "desktop" );
}

bool DesktopTrackingProvider::start( qint64 sessionId )
{
  if ( mAlive )
    return false;

  if ( !mStore.isOpen() )
  {
    const TrackingStore::OpenResult result = mStore.open( mStorePath );
    if ( result != TrackingStore::OpenResult::Opened && result != TrackingStore::OpenResult::Recreated )
      return false;
  }

  EventRecord event;
  event.type = EventType::ProviderStarted;
  event.origin = EventOrigin::Provider;
  event.details = QJsonObject { { QStringLiteral( "location_source" ), QStringLiteral( "simulated" ) } };

  if ( !mStore.setRecordingState( sessionId, SessionState::Recording, now(), event ) )
    return false;

  mSessionId = sessionId;
  mAlive = true;
  mPaused = false;
  mReportedWriteError = false;

  // no start point here: diagnostics never hold coordinates
  const SimulatedTrackSource::Settings &s = mSource->settings();
  outbox( QStringLiteral( "Desktop tracking provider started: simulated source, interval %1 ms, radius %2 m, speed %3 m/s, timer %4" )
          .arg( s.intervalMs )
          .arg( s.radiusMeters )
          .arg( s.speedMetersPerSecond )
          .arg( s.useTimer ? QStringLiteral( "on" ) : QStringLiteral( "off" ) ) );

  mSource->start();
  return true;
}

bool DesktopTrackingProvider::pause( EventOrigin origin )
{
  if ( !mAlive || mPaused )
    return false;

  // the state first: if the write fails, the source keeps producing and everything still says recording
  EventRecord event;
  event.type = EventType::Pause;
  event.origin = origin;
  if ( !mStore.setRecordingState( mSessionId, SessionState::Paused, now(), event ) )
    return false;

  mSource->stop();

  mPaused = true;
  return true;
}

bool DesktopTrackingProvider::resume( EventOrigin origin )
{
  if ( !mAlive || !mPaused )
    return false;

  EventRecord event;
  event.type = EventType::Resume;
  event.origin = origin;
  if ( !mStore.setRecordingState( mSessionId, SessionState::Recording, now(), event ) )
    return false;

  mPaused = false;
  mSource->start();
  return true;
}

bool DesktopTrackingProvider::stop( EventOrigin origin )
{
  if ( !mAlive )
    return false;

  // the state first: if the write fails, the source keeps producing and everything still says recording
  EventRecord event;
  event.type = EventType::Stop;
  event.origin = origin;
  if ( !mStore.setRecordingState( mSessionId, SessionState::Stopped, now(), event ) )
    return false;

  mSource->stop();

  outbox( QStringLiteral( "Desktop tracking provider stopped after %1 positions" ).arg( mSource->producedCount() ) );

  mAlive = false;
  mPaused = false;
  return true;
}

bool DesktopTrackingProvider::isAlive() const
{
  return mAlive;
}

SimulatedTrackSource *DesktopTrackingProvider::source() const
{
  return mSource.get();
}

qint64 DesktopTrackingProvider::sessionId() const
{
  return mSessionId;
}

void DesktopTrackingProvider::onFix( const Fix &fix )
{
  if ( !mAlive || mPaused )
    return;

  if ( !mStore.appendPosition( mSessionId, fix ).has_value() && !mReportedWriteError )
  {
    // report the first failure only, not one per second
    mReportedWriteError = true;
    outbox( QStringLiteral( "Desktop tracking provider could not store a position: %1" ).arg( mStore.lastError() ) );
  }
}

void DesktopTrackingProvider::outbox( const QString &message )
{
  mStore.appendOutbox( mSessionId, now(), message );
}

QDateTime DesktopTrackingProvider::now() const
{
  return mClock();
}
