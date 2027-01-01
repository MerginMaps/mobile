/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "trackingstore.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>

#include <sqlite3.h>

#include "coreutils.h"
#include "trackingrules.h"

using namespace Tracking;

namespace
{
  const QString LOG_TOPIC = QStringLiteral( "PositionTracking" );

  //! Columns read by readSession(), in this order
  const char *SESSION_COLUMNS =
    "id, uuid, project_key, layer_id, state, state_changed_at, state_cause, started_at, stopped_at, recorded_ms, "
    "stretch_started_at, current_stretch, distance_m, battery_optimized, power_save, live_activity_id, saved_fid, "
    "labels_json, distance_format_json";

  //! Columns read by readPosition(), in this order
  const char *POSITION_COLUMNS =
    "id, session_id, stretch, time, lon, lat, ellipsoidal_h, h_acc, v_acc, speed, kept, distance_m, source";

  //! States in which a session is open, as an SQL list
  const char *OPEN_STATES_SQL = "('recording', 'paused', 'interrupted', 'stopped')";

  const char *SCHEMA_V1[] =
  {
    "CREATE TABLE sessions ("
    "  id                   INTEGER PRIMARY KEY,"
    "  uuid                 TEXT NOT NULL UNIQUE,"
    "  project_key          TEXT NOT NULL,"
    "  layer_id             TEXT NOT NULL,"
    "  state                TEXT NOT NULL,"
    "  state_changed_at     TEXT NOT NULL,"
    "  state_cause          TEXT,"
    "  started_at           TEXT NOT NULL,"
    "  stopped_at           TEXT,"
    "  recorded_ms          INTEGER NOT NULL DEFAULT 0,"
    "  stretch_started_at   TEXT,"
    "  current_stretch      INTEGER NOT NULL DEFAULT 0,"
    "  distance_m           REAL NOT NULL DEFAULT 0,"
    "  battery_optimized    BOOLEAN CHECK (battery_optimized IN (0, 1)),"
    "  power_save           BOOLEAN CHECK (power_save IN (0, 1)),"
    "  live_activity_id     TEXT,"
    "  saved_fid            INTEGER,"
    "  labels_json          TEXT,"
    "  distance_format_json TEXT"
    ")",

    "CREATE TABLE positions ("
    "  id            INTEGER PRIMARY KEY,"
    "  session_id    INTEGER NOT NULL REFERENCES sessions(id),"
    "  stretch       INTEGER NOT NULL,"
    "  time          TEXT NOT NULL,"
    "  lon           REAL NOT NULL,"
    "  lat           REAL NOT NULL,"
    "  ellipsoidal_h REAL,"
    "  h_acc         REAL,"
    "  v_acc         REAL,"
    "  speed         REAL,"
    "  kept          BOOLEAN NOT NULL CHECK (kept IN (0, 1)),"
    "  distance_m    REAL NOT NULL,"
    "  source        INTEGER NOT NULL DEFAULT 0"
    ")",

    "CREATE INDEX positions_session ON positions(session_id, id)",

    "CREATE TABLE events ("
    "  id          INTEGER PRIMARY KEY,"
    "  session_id  INTEGER NOT NULL REFERENCES sessions(id),"
    "  time        TEXT NOT NULL,"
    "  type        TEXT NOT NULL,"
    "  origin      TEXT NOT NULL,"
    "  details     TEXT"
    ")",

    "CREATE INDEX events_session ON events(session_id, id)",

    "CREATE TABLE diagnostics_outbox ("
    "  id          INTEGER PRIMARY KEY,"
    "  session_id  INTEGER,"
    "  time        TEXT NOT NULL,"
    "  message     TEXT NOT NULL"
    ")",
  };

  //! RAII prepared statement
  class Statement
  {
    public:
      Statement( sqlite3 *db, const char *sql )
        : mDb( db )
      {
        if ( mDb )
          mPrepareRc = sqlite3_prepare_v2( mDb, sql, -1, &mStmt, nullptr );
        mRc = mPrepareRc;
      }

      Statement( sqlite3 *db, const QString &sql )
        : Statement( db, sql.toUtf8().constData() )
      {
      }

      ~Statement()
      {
        sqlite3_finalize( mStmt );
      }

      Statement( const Statement & ) = delete;
      Statement &operator=( const Statement & ) = delete;

      bool isValid() const { return mStmt && mPrepareRc == SQLITE_OK; }

      //! Result of the last prepare or step
      int rc() const { return mRc; }

      Statement &bind( int index, qint64 value )
      {
        if ( isValid() ) sqlite3_bind_int64( mStmt, index, value );
        return *this;
      }

      Statement &bind( int index, int value )
      {
        return bind( index, static_cast<qint64>( value ) );
      }

      Statement &bind( int index, double value )
      {
        if ( isValid() ) sqlite3_bind_double( mStmt, index, value );
        return *this;
      }

      Statement &bind( int index, const QString &value )
      {
        if ( !isValid() )
          return *this;

        if ( value.isNull() )
        {
          sqlite3_bind_null( mStmt, index );
        }
        else
        {
          const QByteArray utf8 = value.toUtf8();
          sqlite3_bind_text( mStmt, index, utf8.constData(), static_cast<int>( utf8.size() ), SQLITE_TRANSIENT );
        }
        return *this;
      }

      Statement &bind( int index, std::optional<double> value )
      {
        if ( !isValid() ) return *this;
        if ( value.has_value() ) sqlite3_bind_double( mStmt, index, *value );
        else sqlite3_bind_null( mStmt, index );
        return *this;
      }

      Statement &bind( int index, std::optional<bool> value )
      {
        if ( !isValid() ) return *this;
        if ( value.has_value() ) sqlite3_bind_int( mStmt, index, *value ? 1 : 0 );
        else sqlite3_bind_null( mStmt, index );
        return *this;
      }

      Statement &bind( int index, std::optional<qint64> value )
      {
        if ( !isValid() ) return *this;
        if ( value.has_value() ) sqlite3_bind_int64( mStmt, index, *value );
        else sqlite3_bind_null( mStmt, index );
        return *this;
      }

      //! Steps once; returns SQLITE_ROW, SQLITE_DONE or an error code
      int step()
      {
        if ( !isValid() )
          return mPrepareRc == SQLITE_OK ? SQLITE_ERROR : mPrepareRc;
        mRc = sqlite3_step( mStmt );
        return mRc;
      }

      //! Runs a statement that returns no rows
      bool run()
      {
        return step() == SQLITE_DONE;
      }

      bool isNull( int column ) const { return sqlite3_column_type( mStmt, column ) == SQLITE_NULL; }
      qint64 int64( int column ) const { return sqlite3_column_int64( mStmt, column ); }
      double real( int column ) const { return sqlite3_column_double( mStmt, column ); }

      QString text( int column ) const
      {
        if ( isNull( column ) )
          return QString();
        const char *data = reinterpret_cast<const char *>( sqlite3_column_text( mStmt, column ) );
        return QString::fromUtf8( data, sqlite3_column_bytes( mStmt, column ) );
      }

      std::optional<double> optReal( int column ) const
      {
        if ( isNull( column ) ) return std::nullopt;
        return real( column );
      }

      std::optional<bool> optBool( int column ) const
      {
        if ( isNull( column ) ) return std::nullopt;
        return int64( column ) != 0;
      }

      std::optional<qint64> optInt64( int column ) const
      {
        if ( isNull( column ) ) return std::nullopt;
        return int64( column );
      }

    private:
      sqlite3 *mDb = nullptr;
      sqlite3_stmt *mStmt = nullptr;
      int mPrepareRc = SQLITE_ERROR;
      int mRc = SQLITE_ERROR;
  };

  //! RAII write transaction (BEGIN IMMEDIATE), rolled back unless committed
  class Transaction
  {
    public:
      explicit Transaction( sqlite3 *db )
        : mDb( db )
      {
        mActive = mDb && sqlite3_exec( mDb, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr ) == SQLITE_OK;
      }

      ~Transaction()
      {
        if ( mActive )
          sqlite3_exec( mDb, "ROLLBACK", nullptr, nullptr, nullptr );
      }

      Transaction( const Transaction & ) = delete;
      Transaction &operator=( const Transaction & ) = delete;

      bool isActive() const { return mActive; }

      bool commit()
      {
        if ( !mActive )
          return false;
        // a failed COMMIT leaves the transaction open: keep mActive so the destructor rolls it back
        if ( sqlite3_exec( mDb, "COMMIT", nullptr, nullptr, nullptr ) != SQLITE_OK )
          return false;
        mActive = false;
        return true;
      }

    private:
      sqlite3 *mDb = nullptr;
      bool mActive = false;
  };

  QString detailsToJson( const QJsonObject &details )
  {
    if ( details.isEmpty() )
      return QString();
    return QString::fromUtf8( QJsonDocument( details ).toJson( QJsonDocument::Compact ) );
  }

  QJsonObject detailsFromJson( const QString &json )
  {
    if ( json.isEmpty() )
      return QJsonObject();
    return QJsonDocument::fromJson( json.toUtf8() ).object();
  }

  Session readSession( const Statement &stmt )
  {
    Session s;
    s.id = stmt.int64( 0 );
    s.uuid = stmt.text( 1 );
    s.projectKey = stmt.text( 2 );
    s.layerId = stmt.text( 3 );
    s.state = sessionStateFromString( stmt.text( 4 ) ).value_or( SessionState::Interrupted );
    s.stateChangedAt = parseTime( stmt.text( 5 ) );
    s.stateCause = stmt.text( 6 );
    s.startedAt = parseTime( stmt.text( 7 ) );
    s.stoppedAt = parseTime( stmt.text( 8 ) );
    s.recordedMs = stmt.int64( 9 );
    s.stretchStartedAt = parseTime( stmt.text( 10 ) );
    s.currentStretch = static_cast<int>( stmt.int64( 11 ) );
    s.distanceMeters = stmt.real( 12 );
    s.batteryOptimized = stmt.optBool( 13 );
    s.powerSave = stmt.optBool( 14 );
    s.liveActivityId = stmt.text( 15 );
    s.savedFid = stmt.optInt64( 16 );
    s.labelsJson = stmt.text( 17 );
    s.distanceFormatJson = stmt.text( 18 );
    return s;
  }

  Position readPosition( const Statement &stmt )
  {
    Position p;
    p.id = stmt.int64( 0 );
    p.sessionId = stmt.int64( 1 );
    p.stretch = static_cast<int>( stmt.int64( 2 ) );
    p.fix.time = parseTime( stmt.text( 3 ) );
    p.fix.longitude = stmt.real( 4 );
    p.fix.latitude = stmt.real( 5 );
    p.fix.ellipsoidalHeight = stmt.optReal( 6 );
    p.fix.horizontalAccuracy = stmt.optReal( 7 );
    p.fix.verticalAccuracy = stmt.optReal( 8 );
    p.fix.speed = stmt.optReal( 9 );
    p.kept = stmt.int64( 10 ) != 0;
    p.distanceMeters = stmt.real( 11 );
    p.source = stmt.int64( 12 ) == 1 ? PositionSource::FinalPoint : PositionSource::Provider;
    return p;
  }

  bool isBrokenFileError( int rc )
  {
    const int primary = rc & 0xff;
    return primary == SQLITE_NOTADB || primary == SQLITE_CORRUPT;
  }
}

TrackingStore::TrackingStore() = default;

TrackingStore::~TrackingStore()
{
  close();
}

QString TrackingStore::defaultPath()
{
  return QStandardPaths::writableLocation( QStandardPaths::AppDataLocation ) + QStringLiteral( "/tracking/tracking.db" );
}

TrackingStore::OpenResult TrackingStore::open( const QString &path )
{
  close();
  mPath = path;
  mLastError.clear();

  const QString dir = QFileInfo( path ).absolutePath();
  if ( !QDir().mkpath( dir ) )
  {
    mLastError = QStringLiteral( "Could not create directory %1" ).arg( dir );
    CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking store: %1" ).arg( mLastError ) );
    return OpenResult::Failed;
  }

  switch ( openAndPrepare() )
  {
    case PrepareResult::Ok:
      return OpenResult::Opened;

    case PrepareResult::NewerSchema:
      close();
      CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking store: %1 has a newer schema version, refusing to open it" ).arg( path ) );
      return OpenResult::NewerSchema;

    case PrepareResult::Failed:
    {
      const QString error = mLastError;
      close();
      mLastError = error;
      CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking store: could not open %1: %2" ).arg( path, error ) );
      return OpenResult::Failed;
    }

    case PrepareResult::Broken:
      break;
  }

  const QString brokenError = mLastError;
  close();
  moveBrokenFileAside();
  CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking store: %1 is broken (%2), moved aside and creating a fresh store" ).arg( path, brokenError ) );

  if ( openAndPrepare() == PrepareResult::Ok )
    return OpenResult::Recreated;

  const QString error = mLastError;
  close();
  mLastError = error;
  CoreUtils::log( LOG_TOPIC, QStringLiteral( "Tracking store: could not create a fresh store at %1: %2" ).arg( path, error ) );
  return OpenResult::Failed;
}

TrackingStore::PrepareResult TrackingStore::openAndPrepare()
{
  int rc = sqlite3_open_v2( mPath.toUtf8().constData(), &mDb, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr );
  if ( rc != SQLITE_OK )
  {
    setError( QStringLiteral( "open" ) );
    return isBrokenFileError( rc ) ? PrepareResult::Broken : PrepareResult::Failed;
  }

  sqlite3_extended_result_codes( mDb, 1 );
  sqlite3_busy_timeout( mDb, BUSY_TIMEOUT_MS );

  // journal_mode can't be changed inside a transaction; it's stored in the file, so later opens keep it.
  // Switching a new file to WAL needs an exclusive lock, and SQLite doesn't call the busy handler for it:
  // when another connection is creating the same file, it fails with SQLITE_BUSY (or leaves the mode
  // unchanged) straight away. Retry until the busy timeout, like every other statement waits.
  {
    const QDeadlineTimer deadline( BUSY_TIMEOUT_MS );
    while ( true )
    {
      Statement walStmt( mDb, "PRAGMA journal_mode=WAL" );
      rc = walStmt.step();
      const bool isWal = rc == SQLITE_ROW && walStmt.text( 0 ).compare( QLatin1String( "wal" ), Qt::CaseInsensitive ) == 0;
      if ( isWal )
        break;

      const bool busy = rc == SQLITE_ROW || ( rc & 0xff ) == SQLITE_BUSY || ( rc & 0xff ) == SQLITE_LOCKED;
      if ( busy && !deadline.hasExpired() )
      {
        QThread::msleep( 10 );
        continue;
      }

      if ( rc == SQLITE_ROW )
        mLastError = QStringLiteral( "journal_mode: could not switch to WAL, still %1" ).arg( walStmt.text( 0 ) );
      else
        setError( QStringLiteral( "journal_mode" ) );
      return isBrokenFileError( rc ) || isBrokenFileError( walStmt.rc() ) ? PrepareResult::Broken : PrepareResult::Failed;
    }
  }

  if ( !exec( "PRAGMA synchronous=FULL" ) || !exec( "PRAGMA foreign_keys=ON" ) )
  {
    return isBrokenFileError( sqlite3_extended_errcode( mDb ) ) ? PrepareResult::Broken : PrepareResult::Failed;
  }

  // create or migrate the schema in one transaction, so a file never ends up with half a schema;
  // a second connection opening at the same time waits for the lock, then sees the current version
  Transaction tx( mDb );
  if ( !tx.isActive() )
  {
    setError( QStringLiteral( "begin schema transaction" ) );
    return isBrokenFileError( sqlite3_extended_errcode( mDb ) ) ? PrepareResult::Broken : PrepareResult::Failed;
  }

  int version = -1;
  {
    Statement versionStmt( mDb, "PRAGMA user_version" );
    rc = versionStmt.step();
    if ( rc != SQLITE_ROW )
    {
      setError( QStringLiteral( "user_version" ) );
      return isBrokenFileError( rc ) ? PrepareResult::Broken : PrepareResult::Failed;
    }
    version = static_cast<int>( versionStmt.int64( 0 ) );
  }

  if ( version > SCHEMA_VERSION )
  {
    mLastError = QStringLiteral( "schema version %1 is newer than %2" ).arg( version ).arg( SCHEMA_VERSION );
    return PrepareResult::NewerSchema; // transaction rolled back, the file isn't touched
  }

  if ( version == 0 )
  {
    if ( !createSchemaV1() )
      return PrepareResult::Broken;
  }

  // migrations from older versions go here, in order: if ( version < 2 ) { ... }

  if ( version != SCHEMA_VERSION )
  {
    const QString pragma = QStringLiteral( "PRAGMA user_version=%1" ).arg( SCHEMA_VERSION );
    if ( !exec( pragma.toUtf8().constData() ) )
      return PrepareResult::Broken;
  }

  if ( !tx.commit() )
  {
    setError( QStringLiteral( "commit schema" ) );
    return isBrokenFileError( sqlite3_extended_errcode( mDb ) ) ? PrepareResult::Broken : PrepareResult::Failed;
  }

  return PrepareResult::Ok;
}

bool TrackingStore::createSchemaV1()
{
  for ( const char *sql : SCHEMA_V1 )
  {
    if ( !exec( sql ) )
      return false;
  }
  return true;
}

void TrackingStore::moveBrokenFileAside() const
{
  // no ':' in the suffix, so the name is valid on Windows too
  const QString suffix = QStringLiteral( ".broken-" ) + QDateTime::currentDateTimeUtc().toString( QStringLiteral( "yyyyMMddTHHmmsszzz" ) ) + QLatin1Char( 'Z' );

  for ( const QString &extension : { QString(), QStringLiteral( "-wal" ), QStringLiteral( "-shm" ) } )
  {
    const QString file = mPath + extension;
    if ( QFile::exists( file ) )
    {
      const QString target = mPath + suffix + extension;
      if ( !QFile::rename( file, target ) )
      {
        QFile::remove( file );
      }
    }
  }
}

void TrackingStore::close()
{
  if ( mDb )
  {
    sqlite3_close_v2( mDb );
    mDb = nullptr;
  }
}

bool TrackingStore::isOpen() const
{
  return mDb != nullptr;
}

QString TrackingStore::path() const
{
  return mPath;
}

QString TrackingStore::lastError() const
{
  return mLastError;
}

int TrackingStore::schemaVersion() const
{
  Statement stmt( mDb, "PRAGMA user_version" );
  if ( stmt.step() != SQLITE_ROW )
    return -1;
  return static_cast<int>( stmt.int64( 0 ) );
}

bool TrackingStore::exec( const char *sql )
{
  if ( !mDb )
  {
    mLastError = QStringLiteral( "store not open" );
    return false;
  }

  if ( sqlite3_exec( mDb, sql, nullptr, nullptr, nullptr ) != SQLITE_OK )
  {
    setError( QString::fromUtf8( sql ).left( 40 ) );
    return false;
  }
  return true;
}

void TrackingStore::setError( const QString &context )
{
  if ( mDb )
    mLastError = QStringLiteral( "%1: %2 (%3)" ).arg( context, QString::fromUtf8( sqlite3_errmsg( mDb ) ) ).arg( sqlite3_extended_errcode( mDb ) );
  else
    mLastError = QStringLiteral( "%1: store not open" ).arg( context );
}

// ---- controller writes ----

qint64 TrackingStore::createSession( const QString &projectKey, const QString &layerId, const QDateTime &time, const QJsonObject &startDetails )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
  {
    setError( QStringLiteral( "createSession" ) );
    return -1;
  }

  {
    Statement openStmt( mDb, QStringLiteral( "SELECT 1 FROM sessions WHERE state IN %1 LIMIT 1" ).arg( QLatin1String( OPEN_STATES_SQL ) ) );
    const int rc = openStmt.step();
    if ( rc == SQLITE_ROW )
    {
      mLastError = QStringLiteral( "another session is open" );
      return -1;
    }
    if ( rc != SQLITE_DONE )
    {
      setError( QStringLiteral( "createSession" ) );
      return -1;
    }
  }

  const QString timeString = formatTime( time );
  Statement insert( mDb,
                    "INSERT INTO sessions (uuid, project_key, layer_id, state, state_changed_at, started_at, stretch_started_at, current_stretch) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, 0)" );
  insert.bind( 1, QUuid::createUuid().toString( QUuid::WithoutBraces ) )
        .bind( 2, projectKey )
        .bind( 3, layerId )
        .bind( 4, toString( SessionState::Recording ) )
        .bind( 5, timeString )
        .bind( 6, timeString )
        .bind( 7, timeString );

  if ( !insert.run() )
  {
    setError( QStringLiteral( "createSession" ) );
    return -1;
  }

  const qint64 sessionId = sqlite3_last_insert_rowid( mDb );

  EventRecord start;
  start.type = EventType::Start;
  start.origin = EventOrigin::App;
  start.details = startDetails;
  if ( !insertEvent( sessionId, time, start ) )
    return -1;

  if ( !tx.commit() )
  {
    setError( QStringLiteral( "createSession commit" ) );
    return -1;
  }

  return sessionId;
}

bool TrackingStore::markInterrupted( qint64 sessionId, InterruptionCause cause, const QDateTime &time, const EventRecord &event )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
    return false;

  if ( !applyState( sessionId, { SessionState::Recording, SessionState::Paused }, SessionState::Interrupted, time, cause ) )
    return false;

  if ( !insertEvent( sessionId, time, event ) )
    return false;

  return tx.commit();
}

bool TrackingStore::markStopped( qint64 sessionId, const QDateTime &time, const EventRecord &event )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
    return false;

  if ( !applyState( sessionId, { SessionState::Interrupted, SessionState::Paused }, SessionState::Stopped, time, std::nullopt ) )
    return false;

  if ( !insertEvent( sessionId, time, event ) )
    return false;

  return tx.commit();
}

bool TrackingStore::markSaved( qint64 sessionId, qint64 fid, const QDateTime &time )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
    return false;

  if ( !applyState( sessionId, { SessionState::Stopped }, SessionState::Saved, time, std::nullopt ) )
    return false;

  Statement update( mDb, "UPDATE sessions SET saved_fid = ? WHERE id = ?" );
  update.bind( 1, fid ).bind( 2, sessionId );
  if ( !update.run() )
  {
    setError( QStringLiteral( "markSaved" ) );
    return false;
  }

  return tx.commit();
}

bool TrackingStore::markDiscarded( qint64 sessionId, const QDateTime &time, const std::optional<EventRecord> &event )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
    return false;

  if ( !applyState( sessionId, { SessionState::Recording, SessionState::Paused, SessionState::Interrupted, SessionState::Stopped },
                    SessionState::Discarded, time, std::nullopt ) )
    return false;

  if ( event.has_value() && !insertEvent( sessionId, time, *event ) )
    return false;

  // in the same transaction: a session can't end up discarded with its positions still stored
  if ( !deletePositions( sessionId ) )
    return false;

  return tx.commit();
}

bool TrackingStore::deletePositions( qint64 sessionId )
{
  Statement stmt( mDb, "DELETE FROM positions WHERE session_id = ?" );
  stmt.bind( 1, sessionId );
  if ( !stmt.run() )
  {
    setError( QStringLiteral( "deletePositions" ) );
    return false;
  }
  return true;
}

bool TrackingStore::deletePositionsOfProject( const QString &projectKey )
{
  Statement stmt( mDb, "DELETE FROM positions WHERE session_id IN (SELECT id FROM sessions WHERE project_key = ?)" );
  stmt.bind( 1, projectKey );
  if ( !stmt.run() )
  {
    setError( QStringLiteral( "deletePositionsOfProject" ) );
    return false;
  }
  return true;
}

bool TrackingStore::appendEvent( qint64 sessionId, const QDateTime &time, const EventRecord &event )
{
  return insertEvent( sessionId, time, event );
}

std::optional<Position> TrackingStore::insertFinalPoint( qint64 sessionId, const Fix &fix )
{
  return insertPosition( sessionId, fix, PositionSource::FinalPoint );
}

bool TrackingStore::setLabels( qint64 sessionId, const QString &labelsJson, const QString &distanceFormatJson )
{
  Statement stmt( mDb, "UPDATE sessions SET labels_json = ?, distance_format_json = ? WHERE id = ?" );
  stmt.bind( 1, labelsJson ).bind( 2, distanceFormatJson ).bind( 3, sessionId );
  if ( !stmt.run() )
  {
    setError( QStringLiteral( "setLabels" ) );
    return false;
  }
  return sqlite3_changes( mDb ) == 1;
}

// ---- tracking provider writes ----

std::optional<Position> TrackingStore::appendPosition( qint64 sessionId, const Fix &fix )
{
  return insertPosition( sessionId, fix, PositionSource::Provider );
}

std::optional<Position> TrackingStore::insertPosition( qint64 sessionId, const Fix &fix, PositionSource source )
{
  Transaction tx( mDb );
  if ( !tx.isActive() )
  {
    setError( QStringLiteral( "appendPosition" ) );
    return std::nullopt;
  }

  QString state;
  int stretch = 0;
  double distance = 0;
  {
    Statement sessionStmt( mDb, "SELECT state, current_stretch, distance_m FROM sessions WHERE id = ?" );
    sessionStmt.bind( 1, sessionId );
    if ( sessionStmt.step() != SQLITE_ROW )
    {
      mLastError = QStringLiteral( "appendPosition: no session %1" ).arg( sessionId );
      return std::nullopt;
    }
    state = sessionStmt.text( 0 );
    stretch = static_cast<int>( sessionStmt.int64( 1 ) );
    distance = sessionStmt.real( 2 );
  }

  const bool allowed = source == PositionSource::Provider
                       ? state == toString( SessionState::Recording )
                       : ( state == toString( SessionState::Recording ) || state == toString( SessionState::Paused ) || state == toString( SessionState::Stopped ) );
  if ( !allowed )
  {
    mLastError = QStringLiteral( "appendPosition: session %1 is %2" ).arg( sessionId ).arg( state );
    return std::nullopt;
  }

  const bool kept = TrackingRules::isKept( fix.horizontalAccuracy );
  if ( kept )
  {
    // the first kept position of a stretch adds 0, so jumps across pauses and interruptions don't count
    Statement previousStmt( mDb, "SELECT lon, lat FROM positions WHERE session_id = ? AND stretch = ? AND kept = 1 ORDER BY id DESC LIMIT 1" );
    previousStmt.bind( 1, sessionId ).bind( 2, stretch );
    const int rc = previousStmt.step();
    if ( rc == SQLITE_ROW )
    {
      distance += TrackingRules::distanceMeters( previousStmt.real( 0 ), previousStmt.real( 1 ), fix.longitude, fix.latitude );
    }
    else if ( rc != SQLITE_DONE )
    {
      setError( QStringLiteral( "appendPosition previous" ) );
      return std::nullopt;
    }
  }

  Statement insert( mDb,
                    "INSERT INTO positions (session_id, stretch, time, lon, lat, ellipsoidal_h, h_acc, v_acc, speed, kept, distance_m, source) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)" );
  insert.bind( 1, sessionId )
        .bind( 2, stretch )
        .bind( 3, formatTime( fix.time ) )
        .bind( 4, fix.longitude )
        .bind( 5, fix.latitude )
        .bind( 6, fix.ellipsoidalHeight )
        .bind( 7, fix.horizontalAccuracy )
        .bind( 8, fix.verticalAccuracy )
        .bind( 9, fix.speed )
        .bind( 10, kept ? 1 : 0 )
        .bind( 11, distance )
        .bind( 12, static_cast<int>( source ) );

  if ( !insert.run() )
  {
    setError( QStringLiteral( "appendPosition insert" ) );
    return std::nullopt;
  }

  Position position;
  position.id = sqlite3_last_insert_rowid( mDb );
  position.sessionId = sessionId;
  position.stretch = stretch;
  position.fix = fix;
  position.kept = kept;
  position.distanceMeters = distance;
  position.source = source;

  Statement update( mDb, "UPDATE sessions SET distance_m = ? WHERE id = ?" );
  update.bind( 1, distance ).bind( 2, sessionId );
  if ( !update.run() )
  {
    setError( QStringLiteral( "appendPosition distance" ) );
    return std::nullopt;
  }

  if ( !tx.commit() )
  {
    setError( QStringLiteral( "appendPosition commit" ) );
    return std::nullopt;
  }

  return position;
}

bool TrackingStore::setRecordingState( qint64 sessionId, SessionState state, const QDateTime &time, const EventRecord &event,
                                       std::optional<InterruptionCause> cause )
{
  QVector<SessionState> allowedFrom;
  switch ( state )
  {
    case SessionState::Recording:
      allowedFrom = { SessionState::Recording, SessionState::Paused, SessionState::Interrupted };
      break;
    case SessionState::Paused:
      allowedFrom = { SessionState::Recording };
      break;
    case SessionState::Stopped:
    case SessionState::Interrupted:
      allowedFrom = { SessionState::Recording, SessionState::Paused };
      break;
    case SessionState::Saved:
    case SessionState::Discarded:
      mLastError = QStringLiteral( "setRecordingState: %1 is not a recording state" ).arg( toString( state ) );
      return false;
  }

  Transaction tx( mDb );
  if ( !tx.isActive() )
  {
    setError( QStringLiteral( "setRecordingState" ) );
    return false;
  }

  if ( !applyState( sessionId, allowedFrom, state, time, cause ) )
    return false;

  if ( !insertEvent( sessionId, time, event ) )
    return false;

  if ( !tx.commit() )
  {
    setError( QStringLiteral( "setRecordingState commit" ) );
    return false;
  }
  return true;
}

bool TrackingStore::applyState( qint64 sessionId, const QVector<SessionState> &allowedFrom, SessionState target,
                                const QDateTime &time, std::optional<InterruptionCause> cause )
{
  Statement read( mDb, "SELECT state, recorded_ms, stretch_started_at, current_stretch FROM sessions WHERE id = ?" );
  read.bind( 1, sessionId );
  if ( read.step() != SQLITE_ROW )
  {
    mLastError = QStringLiteral( "no session %1" ).arg( sessionId );
    return false;
  }

  const std::optional<SessionState> current = sessionStateFromString( read.text( 0 ) );
  if ( !current.has_value() || !allowedFrom.contains( *current ) )
  {
    mLastError = QStringLiteral( "session %1 can't change from %2 to %3" ).arg( sessionId ).arg( read.text( 0 ), toString( target ) );
    return false;
  }

  qint64 recordedMs = read.int64( 1 );
  QDateTime stretchStartedAt = parseTime( read.text( 2 ) );
  int stretch = static_cast<int>( read.int64( 3 ) );

  if ( target == SessionState::Recording )
  {
    if ( *current != SessionState::Recording )
    {
      // resume: a new stretch
      stretch += 1;
      stretchStartedAt = time;
    }
  }
  else if ( *current == SessionState::Recording )
  {
    // leaving recording: fold the open stretch into the recorded time
    recordedMs = TrackingRules::closeStretch( recordedMs, stretchStartedAt, time );
    stretchStartedAt = QDateTime();
  }

  const bool stops = target == SessionState::Stopped || target == SessionState::Discarded;

  Statement update( mDb,
                    "UPDATE sessions SET state = ?, state_changed_at = ?, state_cause = ?, recorded_ms = ?, stretch_started_at = ?, "
                    "current_stretch = ?, stopped_at = CASE WHEN ? THEN COALESCE(stopped_at, ?) ELSE stopped_at END WHERE id = ?" );
  update.bind( 1, toString( target ) )
        .bind( 2, formatTime( time ) )
        .bind( 3, cause.has_value() ? toString( *cause ) : QString() )
        .bind( 4, recordedMs )
        .bind( 5, formatTime( stretchStartedAt ) )
        .bind( 6, stretch )
        .bind( 7, stops ? 1 : 0 )
        .bind( 8, formatTime( time ) )
        .bind( 9, sessionId );

  if ( !update.run() )
  {
    setError( QStringLiteral( "state change" ) );
    return false;
  }
  return true;
}

bool TrackingStore::insertEvent( qint64 sessionId, const QDateTime &time, const EventRecord &event )
{
  Statement insert( mDb, "INSERT INTO events (session_id, time, type, origin, details) VALUES (?, ?, ?, ?, ?)" );
  insert.bind( 1, sessionId )
        .bind( 2, formatTime( time ) )
        .bind( 3, toString( event.type ) )
        .bind( 4, toString( event.origin ) )
        .bind( 5, detailsToJson( event.details ) );

  if ( !insert.run() )
  {
    setError( QStringLiteral( "appendEvent" ) );
    return false;
  }
  return true;
}

bool TrackingStore::setContextFlags( qint64 sessionId, std::optional<bool> batteryOptimized, std::optional<bool> powerSave )
{
  Statement stmt( mDb, "UPDATE sessions SET battery_optimized = ?, power_save = ? WHERE id = ?" );
  stmt.bind( 1, batteryOptimized ).bind( 2, powerSave ).bind( 3, sessionId );
  if ( !stmt.run() )
  {
    setError( QStringLiteral( "setContextFlags" ) );
    return false;
  }
  return sqlite3_changes( mDb ) == 1;
}

bool TrackingStore::appendOutbox( std::optional<qint64> sessionId, const QDateTime &time, const QString &message )
{
  Statement stmt( mDb, "INSERT INTO diagnostics_outbox (session_id, time, message) VALUES (?, ?, ?)" );
  stmt.bind( 1, sessionId ).bind( 2, formatTime( time ) ).bind( 3, message );
  if ( !stmt.run() )
  {
    setError( QStringLiteral( "appendOutbox" ) );
    return false;
  }
  return true;
}

// ---- reads ----

std::optional<Session> TrackingStore::openSession( bool *ok ) const
{
  Statement stmt( mDb, QStringLiteral( "SELECT %1 FROM sessions WHERE state IN %2 ORDER BY id DESC LIMIT 1" )
                  .arg( QLatin1String( SESSION_COLUMNS ), QLatin1String( OPEN_STATES_SQL ) ) );
  const int rc = stmt.step();
  if ( ok )
    *ok = rc == SQLITE_ROW || rc == SQLITE_DONE;
  if ( rc != SQLITE_ROW )
    return std::nullopt;
  return readSession( stmt );
}

std::optional<Session> TrackingStore::session( qint64 sessionId, bool *ok ) const
{
  Statement stmt( mDb, QStringLiteral( "SELECT %1 FROM sessions WHERE id = ?" ).arg( QLatin1String( SESSION_COLUMNS ) ) );
  stmt.bind( 1, sessionId );
  const int rc = stmt.step();
  if ( ok )
    *ok = rc == SQLITE_ROW || rc == SQLITE_DONE;
  if ( rc != SQLITE_ROW )
    return std::nullopt;
  return readSession( stmt );
}

QVector<Position> TrackingStore::positionsAfter( qint64 sessionId, qint64 rowId, int limit ) const
{
  QVector<Position> positions;
  Statement stmt( mDb, QStringLiteral( "SELECT %1 FROM positions WHERE session_id = ? AND id > ? ORDER BY id LIMIT ?" ).arg( QLatin1String( POSITION_COLUMNS ) ) );
  stmt.bind( 1, sessionId ).bind( 2, rowId ).bind( 3, limit );
  while ( stmt.step() == SQLITE_ROW )
    positions.append( readPosition( stmt ) );
  return positions;
}

std::optional<Position> TrackingStore::lastPosition( qint64 sessionId, std::optional<int> stretch ) const
{
  const QString sql = stretch.has_value()
                      ? QStringLiteral( "SELECT %1 FROM positions WHERE session_id = ? AND stretch = ? ORDER BY id DESC LIMIT 1" )
                      : QStringLiteral( "SELECT %1 FROM positions WHERE session_id = ? ORDER BY id DESC LIMIT 1" );
  Statement stmt( mDb, sql.arg( QLatin1String( POSITION_COLUMNS ) ) );
  stmt.bind( 1, sessionId );
  if ( stretch.has_value() )
    stmt.bind( 2, *stretch );
  if ( stmt.step() != SQLITE_ROW )
    return std::nullopt;
  return readPosition( stmt );
}

qint64 TrackingStore::positionCount( qint64 sessionId ) const
{
  Statement stmt( mDb, "SELECT COUNT(*) FROM positions WHERE session_id = ?" );
  stmt.bind( 1, sessionId );
  if ( stmt.step() != SQLITE_ROW )
    return 0;
  return stmt.int64( 0 );
}

QVector<Event> TrackingStore::eventsOf( qint64 sessionId ) const
{
  QVector<Event> events;
  Statement stmt( mDb, "SELECT id, session_id, time, type, origin, details FROM events WHERE session_id = ? ORDER BY id" );
  stmt.bind( 1, sessionId );
  while ( stmt.step() == SQLITE_ROW )
  {
    Event e;
    e.id = stmt.int64( 0 );
    e.sessionId = stmt.int64( 1 );
    e.time = parseTime( stmt.text( 2 ) );
    e.type = stmt.text( 3 );
    e.origin = stmt.text( 4 );
    e.details = detailsFromJson( stmt.text( 5 ) );
    events.append( e );
  }
  return events;
}

QVector<Session> TrackingStore::sessions() const
{
  QVector<Session> result;
  Statement stmt( mDb, QStringLiteral( "SELECT %1 FROM sessions ORDER BY started_at DESC, id DESC" ).arg( QLatin1String( SESSION_COLUMNS ) ) );
  while ( stmt.step() == SQLITE_ROW )
    result.append( readSession( stmt ) );
  return result;
}

QVector<OutboxEntry> TrackingStore::takeOutbox()
{
  QVector<OutboxEntry> entries;

  // check without a write lock first: the poll runs every second and the outbox is usually empty
  {
    Statement probe( mDb, "SELECT 1 FROM diagnostics_outbox LIMIT 1" );
    if ( probe.step() != SQLITE_ROW )
      return entries;
  }

  Transaction tx( mDb );
  if ( !tx.isActive() )
    return entries;

  {
    Statement stmt( mDb, "SELECT id, session_id, time, message FROM diagnostics_outbox ORDER BY id" );
    while ( stmt.step() == SQLITE_ROW )
    {
      OutboxEntry entry;
      entry.id = stmt.int64( 0 );
      entry.sessionId = stmt.optInt64( 1 );
      entry.time = parseTime( stmt.text( 2 ) );
      entry.message = stmt.text( 3 );
      entries.append( entry );
    }
  }

  if ( entries.isEmpty() )
    return entries;

  Statement remove( mDb, "DELETE FROM diagnostics_outbox WHERE id <= ?" );
  remove.bind( 1, entries.last().id );
  if ( !remove.run() || !tx.commit() )
  {
    setError( QStringLiteral( "takeOutbox" ) );
    return {};
  }

  return entries;
}
