/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TRACKINGTYPES_H
#define TRACKINGTYPES_H

#include <QDateTime>
#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

/**
 * Plain types shared by the tracking store, the tracking providers and the tracking controller.
 *
 * Enum values are stored in the database as the stable lowercase strings returned by the
 * toString() functions below. The Android and iOS tracking providers write the same strings,
 * so the strings must never change once released.
 *
 * Event details are a JSON object; its keys are listed next to the event types below.
 * Details never hold coordinates.
 */
namespace Tracking
{
  //! State of a tracking session, column sessions.state
  enum class SessionState
  {
    Recording,   //!< "recording"
    Paused,      //!< "paused"
    Interrupted, //!< "interrupted"
    Stopped,     //!< "stopped": stopped by the user, not saved yet
    Saved,       //!< "saved"
    Discarded,   //!< "discarded"
  };

  //! Why a session was interrupted, column sessions.state_cause and the "cause" key of interruption events
  enum class InterruptionCause
  {
    Unknown,           //!< "unknown"
    UserClose,         //!< "user_close": swipe-away, force-quit or force stop
    PermissionRevoked, //!< "permission_revoked"
    LocationOff,       //!< "location_off"
    Crash,             //!< "crash"
    LowMemory,         //!< "low_memory"
    AppUpdate,         //!< "app_update"
    KilledBySystem,    //!< "killed_by_system"
    Reboot,            //!< "reboot"
  };

  /**
   * Type of a session event, column events.type
   *
   * Details keys (all optional unless stated):
   * - start: "position_provider" (string), "battery_optimized" (bool), "power_save" (bool)
   * - provider_started: "location_source" (string), "fallback_reason" (string), "restart" (bool)
   * - pause, resume, stop: none
   * - interruption: "cause" (string, required), "exit_reason" (int), "exit_status" (int), "exit_description" (string),
   *   "battery_optimized" (bool), "power_save" (bool), "last_position_time" (timestamp string), "position_count" (int)
   * - recovery_choice: "choice" (string, required): "resume" | "stop" | "discard"
   * - discard: none
   * - the remaining types are written by the platform tracking providers (steps 4–7) and define their keys there
   */
  enum class EventType
  {
    Start,                      //!< "start"
    ProviderStarted,            //!< "provider_started"
    Pause,                      //!< "pause"
    Resume,                     //!< "resume"
    Stop,                       //!< "stop"
    Interruption,               //!< "interruption"
    RecoveryChoice,             //!< "recovery_choice"
    Discard,                    //!< "discard"
    PermissionChange,           //!< "permission_change"
    LocationServicesChange,     //!< "location_services_change"
    LocationAvailabilityChange, //!< "location_availability_change"
    ServiceRestart,             //!< "service_restart"
    ProcessRestart,             //!< "process_restart"
    ReceiverFired,              //!< "receiver_fired"
    LiveActivityStart,          //!< "live_activity_start"
    LiveActivityEnd,            //!< "live_activity_end"
    SaveAttempt,                //!< "save_attempt"
  };

  //! Who caused an event, column events.origin
  enum class EventOrigin
  {
    Provider,     //!< "provider"
    Controller,   //!< "controller"
    Notification, //!< "notification"
    LiveActivity, //!< "live_activity"
    Receiver,     //!< "receiver"
    App,          //!< "app"
  };

  //! Where a stored position came from, column positions.source
  enum class PositionSource
  {
    Provider = 0,   //!< recorded by the tracking provider
    FinalPoint = 1, //!< the final Stop point, taken from the map position (step 2)
  };

  QString toString( SessionState state );
  QString toString( InterruptionCause cause );
  QString toString( EventType type );
  QString toString( EventOrigin origin );

  std::optional<SessionState> sessionStateFromString( const QString &value );
  std::optional<InterruptionCause> interruptionCauseFromString( const QString &value );
  std::optional<EventType> eventTypeFromString( const QString &value );
  std::optional<EventOrigin> eventOriginFromString( const QString &value );

  /**
   * Formats a timestamp in the store's only format: ISO 8601, UTC, always with milliseconds
   * and a "Z" suffix, e.g. 2026-12-16T08:10:03.250Z. Returns an empty string for an invalid time.
   */
  QString formatTime( const QDateTime &time );

  //! Parses a timestamp written by formatTime(); returns an invalid QDateTime on any other input
  QDateTime parseTime( const QString &value );

  //! Source of the current time; injectable so tests can control it
  using Clock = std::function<QDateTime()>;

  //! Returns the current UTC time
  QDateTime systemNow();

  //! One position as delivered by a position source, before the tracking rules are applied
  struct Fix
  {
    QDateTime time; //!< provider time, UTC
    double longitude = 0;
    double latitude = 0;
    std::optional<double> ellipsoidalHeight;
    std::optional<double> horizontalAccuracy; //!< metres; missing or 0 means unknown
    std::optional<double> verticalAccuracy;
    std::optional<double> speed; //!< m/s
  };

  //! One stored position, row of the positions table
  struct Position
  {
    qint64 id = -1;
    qint64 sessionId = -1;
    int stretch = 0;
    Fix fix;
    bool kept = false;
    double distanceMeters = 0; //!< running session distance at this position
    PositionSource source = PositionSource::Provider;
  };

  //! Row of the sessions table
  struct Session
  {
    qint64 id = -1;
    QString uuid;
    QString projectKey;
    QString layerId;
    SessionState state = SessionState::Recording;
    QDateTime stateChangedAt;
    QString stateCause;
    QDateTime startedAt;
    QDateTime stoppedAt;
    qint64 recordedMs = 0;
    QDateTime stretchStartedAt;
    int currentStretch = 0;
    double distanceMeters = 0;
    std::optional<bool> batteryOptimized;
    std::optional<bool> powerSave;
    QString liveActivityId;
    std::optional<qint64> savedFid;
    QString labelsJson;
    QString distanceFormatJson;

    //! True for the states in which a session is still open (only one can be open at a time)
    bool isOpen() const;
  };

  //! An event to write to the events table
  struct EventRecord
  {
    EventType type = EventType::Start;
    EventOrigin origin = EventOrigin::App;
    QJsonObject details;
  };

  //! Row of the events table
  struct Event
  {
    qint64 id = -1;
    qint64 sessionId = -1;
    QDateTime time;
    QString type;   //!< kept as a string, so events written by newer tracking providers can still be read
    QString origin;
    QJsonObject details;
  };

  //! Row of the diagnostics_outbox table
  struct OutboxEntry
  {
    qint64 id = -1;
    std::optional<qint64> sessionId;
    QDateTime time;
    QString message;
  };
}

Q_DECLARE_METATYPE( Tracking::Position )

#endif // TRACKINGTYPES_H
