/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "trackingtypes.h"

#include <QTimeZone>

#include <array>
#include <utility>

namespace
{
  template<typename E, std::size_t N>
  QString enumToString( const std::array<std::pair<E, const char *>, N> &table, E value )
  {
    for ( const auto &entry : table )
    {
      if ( entry.first == value )
        return QString::fromLatin1( entry.second );
    }
    return QString();
  }

  template<typename E, std::size_t N>
  std::optional<E> enumFromString( const std::array<std::pair<E, const char *>, N> &table, const QString &value )
  {
    for ( const auto &entry : table )
    {
      if ( value == QLatin1String( entry.second ) )
        return entry.first;
    }
    return std::nullopt;
  }

  using Tracking::SessionState;
  using Tracking::InterruptionCause;
  using Tracking::EventType;
  using Tracking::EventOrigin;

  const std::array<std::pair<SessionState, const char *>, 6> SESSION_STATES =
  {
    {
      { SessionState::Recording, "recording" },
      { SessionState::Paused, "paused" },
      { SessionState::Interrupted, "interrupted" },
      { SessionState::Stopped, "stopped" },
      { SessionState::Saved, "saved" },
      { SessionState::Discarded, "discarded" },
    }
  };

  const std::array<std::pair<InterruptionCause, const char *>, 9> INTERRUPTION_CAUSES =
  {
    {
      { InterruptionCause::Unknown, "unknown" },
      { InterruptionCause::UserClose, "user_close" },
      { InterruptionCause::PermissionRevoked, "permission_revoked" },
      { InterruptionCause::LocationOff, "location_off" },
      { InterruptionCause::Crash, "crash" },
      { InterruptionCause::LowMemory, "low_memory" },
      { InterruptionCause::AppUpdate, "app_update" },
      { InterruptionCause::KilledBySystem, "killed_by_system" },
      { InterruptionCause::Reboot, "reboot" },
    }
  };

  const std::array<std::pair<EventType, const char *>, 17> EVENT_TYPES =
  {
    {
      { EventType::Start, "start" },
      { EventType::ProviderStarted, "provider_started" },
      { EventType::Pause, "pause" },
      { EventType::Resume, "resume" },
      { EventType::Stop, "stop" },
      { EventType::Interruption, "interruption" },
      { EventType::RecoveryChoice, "recovery_choice" },
      { EventType::Discard, "discard" },
      { EventType::PermissionChange, "permission_change" },
      { EventType::LocationServicesChange, "location_services_change" },
      { EventType::LocationAvailabilityChange, "location_availability_change" },
      { EventType::ServiceRestart, "service_restart" },
      { EventType::ProcessRestart, "process_restart" },
      { EventType::ReceiverFired, "receiver_fired" },
      { EventType::LiveActivityStart, "live_activity_start" },
      { EventType::LiveActivityEnd, "live_activity_end" },
      { EventType::SaveAttempt, "save_attempt" },
    }
  };

  const std::array<std::pair<EventOrigin, const char *>, 6> EVENT_ORIGINS =
  {
    {
      { EventOrigin::Provider, "provider" },
      { EventOrigin::Controller, "controller" },
      { EventOrigin::Notification, "notification" },
      { EventOrigin::LiveActivity, "live_activity" },
      { EventOrigin::Receiver, "receiver" },
      { EventOrigin::App, "app" },
    }
  };

  const QString TIME_FORMAT = QStringLiteral( "yyyy-MM-ddTHH:mm:ss.zzz" );
}

namespace Tracking
{
  QString toString( SessionState state ) { return enumToString( SESSION_STATES, state ); }
  QString toString( InterruptionCause cause ) { return enumToString( INTERRUPTION_CAUSES, cause ); }
  QString toString( EventType type ) { return enumToString( EVENT_TYPES, type ); }
  QString toString( EventOrigin origin ) { return enumToString( EVENT_ORIGINS, origin ); }

  std::optional<SessionState> sessionStateFromString( const QString &value ) { return enumFromString( SESSION_STATES, value ); }
  std::optional<InterruptionCause> interruptionCauseFromString( const QString &value ) { return enumFromString( INTERRUPTION_CAUSES, value ); }
  std::optional<EventType> eventTypeFromString( const QString &value ) { return enumFromString( EVENT_TYPES, value ); }
  std::optional<EventOrigin> eventOriginFromString( const QString &value ) { return enumFromString( EVENT_ORIGINS, value ); }

  QString formatTime( const QDateTime &time )
  {
    if ( !time.isValid() )
      return QString();

    return time.toUTC().toString( TIME_FORMAT ) + QLatin1Char( 'Z' );
  }

  QDateTime parseTime( const QString &value )
  {
    // only the fixed width "yyyy-MM-ddTHH:mm:ss.zzzZ" written by formatTime() is accepted
    if ( value.size() != 24 || !value.endsWith( u'Z' ) )
      return QDateTime();

    const QDateTime time = QDateTime::fromString( value, Qt::ISODateWithMs );
    return time.isValid() ? time.toUTC() : QDateTime();
  }

  QDateTime systemNow()
  {
    return QDateTime::currentDateTimeUtc();
  }

  bool Session::isOpen() const
  {
    return state == SessionState::Recording
           || state == SessionState::Paused
           || state == SessionState::Interrupted
           || state == SessionState::Stopped;
  }
}
