/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "trackingcontroller.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QGuiApplication>
#include <QJsonObject>
#include <QThread>

#include "coreutils.h"
#include "interruptionclassifier.h"
#include "trackingrules.h"

using namespace Tracking;

namespace
{
  const QString LOG_TOPIC = QStringLiteral( "PositionTracking" );

  EventRecord recoveryChoice( const QString &choice )
  {
    EventRecord event;
    event.type = EventType::RecoveryChoice;
    event.origin = EventOrigin::App;
    event.details = QJsonObject { { QStringLiteral( "choice" ), choice } };
    return event;
  }
}

TrackingController::TrackingController( const QString &storePath, ProviderFactory providerFactory, Clock clock, QObject *parent )
  : QObject( parent )
  , mStorePath( storePath )
  , mProviderFactory( std::move( providerFactory ) )
  , mClock( clock ? std::move( clock ) : Clock( &Tracking::systemNow ) )
{
  ensureStoreOpen();

  mPollTimer.setInterval( POLL_INTERVAL_MS );
  connect( &mPollTimer, &QTimer::timeout, this, &TrackingController::refresh );

  if ( QGuiApplication *app = qobject_cast<QGuiApplication *>( QCoreApplication::instance() ) )
  {
    mAppActive = app->applicationState() == Qt::ApplicationActive;
    connect( app, &QGuiApplication::applicationStateChanged, this, &TrackingController::onApplicationStateChanged );
  }

  // runs before any project is loaded: the open session decides which project to open (step 3)
  checkProvider();
  refresh();
}

TrackingController::~TrackingController()
{
  // intentionally doesn't stop the provider: quitting the app is an interruption, not a Stop
  mProvider.reset();
}

TrackingController::State TrackingController::state() const
{
  if ( !mSession.has_value() )
    return Idle;

  switch ( mSession->state )
  {
    case SessionState::Recording:
      return Recording;
    case SessionState::Paused:
      return Paused;
    case SessionState::Interrupted:
      return Interrupted;
    case SessionState::Stopped:
      return StoppedUnsaved;
    case SessionState::Saved:
    case SessionState::Discarded:
      return Idle;
  }
  return Idle;
}

qint64 TrackingController::sessionId() const
{
  return mSession.has_value() ? mSession->id : -1;
}

QDateTime TrackingController::startedAt() const
{
  return mSession.has_value() ? mSession->startedAt : QDateTime();
}

QDateTime TrackingController::recordingTimeBase() const
{
  if ( !mSession.has_value() || mSession->state != SessionState::Recording || !mSession->stretchStartedAt.isValid() )
    return QDateTime();

  return mSession->stretchStartedAt.addMSecs( -mSession->recordedMs );
}

qint64 TrackingController::recordedMs() const
{
  return mSession.has_value() ? mSession->recordedMs : 0;
}

double TrackingController::distanceMeters() const
{
  return mSession.has_value() ? mSession->distanceMeters : 0;
}

QString TrackingController::interruptionCause() const
{
  if ( !mSession.has_value() || mSession->state != SessionState::Interrupted )
    return QString();
  return mSession->stateCause;
}

QDateTime TrackingController::interruptedAt() const
{
  if ( !mSession.has_value() || mSession->state != SessionState::Interrupted )
    return QDateTime();
  return mSession->stateChangedAt;
}

bool TrackingController::storeAvailable() const
{
  return mStoreAvailable;
}

QString TrackingController::projectKey() const
{
  return mProjectKey;
}

std::optional<Session> TrackingController::session() const
{
  return mSession;
}

AbstractTrackingProvider *TrackingController::provider() const
{
  return mProvider.get();
}

bool TrackingController::start( const QString &projectKey, const QString &layerId )
{
  if ( refuseWhileStopping( QStringLiteral( "Start" ) ) || !ensureStoreOpen() )
    return false;

  bool readOk = false;
  const bool sessionOpen = mStore.openSession( &readOk ).has_value();
  if ( !readOk )
  {
    log( QStringLiteral( "Start refused: could not read the open session" ) );
    return false;
  }
  if ( sessionOpen )
  {
    log( QStringLiteral( "Start refused: another session is open" ) );
    return false;
  }

  const qint64 sessionId = mStore.createSession( projectKey, layerId, now() );
  if ( sessionId < 0 )
  {
    log( QStringLiteral( "Start failed: %1" ).arg( mStore.lastError() ) );
    return false;
  }

  mProvider = mProviderFactory ? mProviderFactory() : nullptr;
  if ( !mProvider || !mProvider->start( sessionId ) )
  {
    // nothing was recorded: discard it, so no recovery is offered for a recording that never began
    mProvider.reset();

    EventRecord event;
    event.type = EventType::Discard;
    event.origin = EventOrigin::Controller;
    event.details = QJsonObject { { QStringLiteral( "reason" ), QStringLiteral( "provider_not_started" ) } };

    if ( mStore.markDiscarded( sessionId, now(), event ) )
    {
      log( QStringLiteral( "[session %1] Tracking provider did not start, session discarded" ).arg( sessionId ) );
    }
    else
    {
      // it mustn't stay "recording" without a provider: the alive check marks it interrupted
      log( QStringLiteral( "[session %1] Tracking provider did not start and the session could not be discarded: %2" )
           .arg( sessionId ).arg( mStore.lastError() ) );
      checkProvider();
    }
    refresh();
    return false;
  }

  log( QStringLiteral( "[session %1] Started with the %2 tracking provider" ).arg( sessionId ).arg( mProvider->name() ) );
  refresh();
  return true;
}

bool TrackingController::pause()
{
  if ( refuseWhileStopping( QStringLiteral( "Pause" ) ) )
    return false;

  if ( state() != Recording || !mProvider || !mProvider->isAlive() )
    return false;

  const bool ok = mProvider->pause( EventOrigin::App );
  refresh();
  return ok;
}

bool TrackingController::resume()
{
  if ( refuseWhileStopping( QStringLiteral( "Resume" ) ) )
    return false;

  if ( state() != Paused || !mProvider || !mProvider->isAlive() )
    return false;

  const bool ok = mProvider->resume( EventOrigin::App );
  refresh();
  return ok;
}

bool TrackingController::stop()
{
  if ( refuseWhileStopping( QStringLiteral( "Stop" ) ) )
    return false;

  const State current = state();
  if ( ( current != Recording && current != Paused ) || !mProvider || !mProvider->isAlive() )
    return false;

  const qint64 id = sessionId();

  // waitForState runs the event loop: until the stop is confirmed, other commands and the alive
  // check are refused, so nothing can change the session or release the provider underneath it
  mStopping = true;
  if ( !mProvider->stop( EventOrigin::App ) )
  {
    // refused (e.g. its state write failed): nothing will confirm it, so don't wait
    mStopping = false;
    log( QStringLiteral( "[session %1] Tracking provider refused the stop" ).arg( id ) );
    refresh();
    return false;
  }

  // desktop: already stopped; platform providers write it from their own process or thread
  const bool stopped = waitForState( id, SessionState::Stopped, STOP_TIMEOUT_MS );
  mStopping = false;
  if ( !stopped )
    log( QStringLiteral( "[session %1] Tracking provider did not confirm the stop within %2 ms" ).arg( id ).arg( STOP_TIMEOUT_MS ) );
  else
    mProvider.reset();

  refresh();
  return stopped;
}

bool TrackingController::resumeInterrupted()
{
  if ( refuseWhileStopping( QStringLiteral( "Resume after interruption" ) ) )
    return false;

  if ( state() != Interrupted )
    return false;

  const qint64 id = sessionId();
  mStore.appendEvent( id, now(), recoveryChoice( QStringLiteral( "resume" ) ) );

  mProvider = mProviderFactory ? mProviderFactory() : nullptr;
  if ( !mProvider || !mProvider->start( id ) )
  {
    log( QStringLiteral( "[session %1] Tracking provider did not start on resume" ).arg( id ) );
    mProvider.reset();
    refresh();
    return false;
  }

  log( QStringLiteral( "[session %1] Resumed after interruption" ).arg( id ) );
  refresh();
  return true;
}

bool TrackingController::stopInterrupted()
{
  if ( refuseWhileStopping( QStringLiteral( "Stop after interruption" ) ) )
    return false;

  if ( state() != Interrupted )
    return false;

  const qint64 id = sessionId();
  const bool ok = mStore.markStopped( id, now(), recoveryChoice( QStringLiteral( "stop" ) ) );
  if ( ok )
    log( QStringLiteral( "[session %1] Stopped after interruption" ).arg( id ) );
  refresh();
  return ok;
}

bool TrackingController::discard()
{
  if ( refuseWhileStopping( QStringLiteral( "Discard" ) ) )
    return false;

  const State current = state();
  if ( current == Idle )
    return false;

  const qint64 id = sessionId();

  if ( mProvider && mProvider->isAlive() )
    mProvider->stop( EventOrigin::App );
  mProvider.reset();

  std::optional<EventRecord> event;
  if ( current == Interrupted )
  {
    event = recoveryChoice( QStringLiteral( "discard" ) );
  }
  else
  {
    EventRecord discardEvent;
    discardEvent.type = EventType::Discard;
    discardEvent.origin = EventOrigin::App;
    event = discardEvent;
  }

  // marks it discarded and deletes its positions in one transaction
  const bool ok = mStore.markDiscarded( id, now(), event );
  log( ok ? QStringLiteral( "[session %1] Discarded" ).arg( id )
       : QStringLiteral( "[session %1] Discard failed: %2" ).arg( id ).arg( mStore.lastError() ) );
  refresh();
  return ok;
}

void TrackingController::setProject( const QString &projectKey )
{
  if ( mProjectKey == projectKey )
    return;

  mProjectKey = projectKey;
  emit projectKeyChanged();
}

void TrackingController::refresh()
{
  if ( !mStoreAvailable )
    return;

  bool readOk = false;
  const std::optional<Session> open = mStore.openSession( &readOk );
  if ( readOk )
    updateSession( open ); // a failed read keeps the last known session: it isn't "no session"
  else
    log( QStringLiteral( "Could not read the open session, keeping the last known state" ) );

  readNewPositions();
  drainOutbox();
  updateTimer();
}

void TrackingController::checkProvider()
{
  if ( mStopping )
    return; // the provider is confirming the stop; it isn't orphaned

  if ( !ensureStoreOpen() )
    return;

  const std::optional<Session> open = mStore.openSession();
  if ( !open.has_value() )
    return;

  if ( open->state != SessionState::Recording && open->state != SessionState::Paused )
    return; // interrupted (marked by the provider or a receiver) or stopped: only expose it

  if ( mProvider && mProvider->isAlive() )
    return; // attached, keep polling

  mProvider.reset();
  markOrphanedSessionInterrupted( *open );
}

void TrackingController::markOrphanedSessionInterrupted( const Session &session )
{
  const std::optional<Position> lastInStretch = mStore.lastPosition( session.id, session.currentStretch );
  const std::optional<Position> last = mStore.lastPosition( session.id );
  const qint64 count = mStore.positionCount( session.id );

  // close the stretch at the last stored position, not at "now", so the gap doesn't count as recording time
  QDateTime time;
  if ( session.state == SessionState::Recording )
  {
    time = session.stretchStartedAt.isValid() ? session.stretchStartedAt : session.stateChangedAt;
    if ( lastInStretch.has_value() && lastInStretch->fix.time > time )
      time = lastInStretch->fix.time;
  }
  else
  {
    time = now(); // paused: there's no open stretch
  }

  InterruptionClassifier::ContextFlags flags;
  flags.batteryOptimized = session.batteryOptimized;
  flags.powerSave = session.powerSave;

  // exit info comes from Android in step 4
  const InterruptionCause cause = InterruptionClassifier::classify( std::nullopt, std::nullopt, flags );

  EventRecord event;
  event.type = EventType::Interruption;
  event.origin = EventOrigin::Controller;
  event.details.insert( QStringLiteral( "cause" ), toString( cause ) );
  event.details.insert( QStringLiteral( "position_count" ), count );
  if ( last.has_value() )
    event.details.insert( QStringLiteral( "last_position_time" ), formatTime( last->fix.time ) );
  if ( flags.batteryOptimized.has_value() )
    event.details.insert( QStringLiteral( "battery_optimized" ), *flags.batteryOptimized );
  if ( flags.powerSave.has_value() )
    event.details.insert( QStringLiteral( "power_save" ), *flags.powerSave );

  if ( mStore.markInterrupted( session.id, cause, time, event ) )
  {
    log( QStringLiteral( "[session %1] Interrupted, tracking provider not running: cause %2, last position %3, %4 positions, battery optimised %5, power save %6" )
         .arg( session.id )
         .arg( toString( cause ) )
         .arg( last.has_value() ? formatTime( last->fix.time ) : QStringLiteral( "none" ) )
         .arg( count )
         .arg( flags.batteryOptimized.has_value() ? ( *flags.batteryOptimized ? QStringLiteral( "yes" ) : QStringLiteral( "no" ) ) : QStringLiteral( "unknown" ) )
         .arg( flags.powerSave.has_value() ? ( *flags.powerSave ? QStringLiteral( "yes" ) : QStringLiteral( "no" ) ) : QStringLiteral( "unknown" ) ) );
  }
}

void TrackingController::onApplicationStateChanged( Qt::ApplicationState state )
{
  const bool active = state == Qt::ApplicationActive;
  if ( active == mAppActive )
    return;

  mAppActive = active;
  if ( mAppActive )
  {
    checkProvider();
    refresh(); // one extra read on becoming active
  }
  else
  {
    updateTimer();
  }
}

void TrackingController::updateSession( const std::optional<Session> &session )
{
  const State oldState = state();
  const qint64 oldId = sessionId();

  const bool changed = session.has_value() != mSession.has_value()
                       || ( session.has_value() && (
                              session->id != mSession->id
                              || session->state != mSession->state
                              || session->stateChangedAt != mSession->stateChangedAt
                              || session->recordedMs != mSession->recordedMs
                              || session->stretchStartedAt != mSession->stretchStartedAt
                              || session->distanceMeters != mSession->distanceMeters ) );

  mSession = session;

  if ( sessionId() != oldId )
    mLastRowId = 0; // a new or re-attached session: the renderer needs all its positions

  if ( changed )
    emit sessionChanged();

  if ( state() != oldState )
    emit stateChanged();
}

void TrackingController::readNewPositions()
{
  if ( !mSession.has_value() )
    return;

  QVector<Position> kept;
  while ( true )
  {
    const QVector<Position> page = mStore.positionsAfter( mSession->id, mLastRowId, POSITIONS_PAGE_SIZE );
    for ( const Position &position : page )
    {
      mLastRowId = position.id;
      if ( position.kept )
        kept.append( position );
    }

    if ( page.size() < POSITIONS_PAGE_SIZE )
      break;
  }

  if ( !kept.isEmpty() )
    emit positionsAppended( kept );
}

void TrackingController::drainOutbox()
{
  const QVector<OutboxEntry> entries = mStore.takeOutbox();
  for ( const OutboxEntry &entry : entries )
  {
    const QString prefix = entry.sessionId.has_value() ? QStringLiteral( "[session %1] " ).arg( *entry.sessionId ) : QString();
    CoreUtils::log( LOG_TOPIC, QStringLiteral( "%1%2 (at %3)" ).arg( prefix, entry.message, formatTime( entry.time ) ) );
  }
}

void TrackingController::updateTimer()
{
  // only recording and paused sessions change outside the controller; every controller action calls refresh() itself
  const bool sessionLive = mSession.has_value()
                           && ( mSession->state == SessionState::Recording || mSession->state == SessionState::Paused );
  const bool shouldRun = mStoreAvailable && mAppActive && sessionLive;
  if ( shouldRun && !mPollTimer.isActive() )
    mPollTimer.start();
  else if ( !shouldRun && mPollTimer.isActive() )
    mPollTimer.stop();
}

bool TrackingController::ensureStoreOpen()
{
  if ( mStoreAvailable )
    return true;

  const TrackingStore::OpenResult result = mStore.open( mStorePath );
  if ( result != TrackingStore::OpenResult::Opened && result != TrackingStore::OpenResult::Recreated )
  {
    // retried on the next start and on every return to the foreground: a failure can be transient (e.g. locked)
    CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking is unavailable, the tracking store could not be opened: %1" ).arg( mStore.lastError() ) );
    return false;
  }

  mStoreAvailable = true;
  emit storeAvailableChanged();
  return true;
}

bool TrackingController::refuseWhileStopping( const QString &command ) const
{
  if ( !mStopping )
    return false;

  log( QStringLiteral( "%1 refused: waiting for the tracking provider to confirm the stop" ).arg( command ) );
  return true;
}

bool TrackingController::waitForState( qint64 sessionId, SessionState state, int timeoutMs )
{
  const QDeadlineTimer deadline( timeoutMs );
  while ( true )
  {
    const std::optional<Session> s = mStore.session( sessionId );
    if ( s.has_value() && s->state == state )
      return true;

    if ( deadline.hasExpired() )
      return false;

    // user input waits until the stop is done, so a tap right after Stop acts on the stopped session
    QCoreApplication::processEvents( QEventLoop::ExcludeUserInputEvents, 50 );
    QThread::msleep( 20 );
  }
}

void TrackingController::log( const QString &message ) const
{
  CoreUtils::log( LOG_TOPIC, message );
}

QDateTime TrackingController::now() const
{
  return mClock();
}
