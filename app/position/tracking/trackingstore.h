/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TRACKINGSTORE_H
#define TRACKINGSTORE_H

#include <QString>
#include <QVector>

#include <optional>

#include "trackingtypes.h"

struct sqlite3;

/**
 * One connection to the tracking store, the SQLite database that holds tracking sessions,
 * their positions, events and the diagnostics outbox.
 *
 * Every component that writes to the store holds its own connection: the tracking controller,
 * and the tracking provider (on Android in another process, written in Java; on iOS in Swift).
 * Only this class creates the file and the schema, and only it migrates.
 *
 * Writes that belong together run in one transaction. Uses the SQLite C API directly (no Qt SQL),
 * so the Java and Swift code can mirror it statement by statement.
 *
 * Not thread safe: one instance is used from one thread.
 */
class TrackingStore
{
  public:
    //! Schema version stored in PRAGMA user_version
    static constexpr int SCHEMA_VERSION = 1;

    //! Busy timeout for each connection: the Android tracking service writes from another process
    static constexpr int BUSY_TIMEOUT_MS = 5000;

    enum class OpenResult
    {
      Opened,      //!< opened an existing store, or created a new one
      Recreated,   //!< the file was broken; it was moved aside and a fresh store created
      NewerSchema, //!< the file has a newer schema version (app downgrade); not opened, file untouched
      Failed,      //!< could not open, see lastError()
    };

    TrackingStore();
    ~TrackingStore();

    TrackingStore( const TrackingStore & ) = delete;
    TrackingStore &operator=( const TrackingStore & ) = delete;

    //! Default location: AppDataLocation + /tracking/tracking.db
    static QString defaultPath();

    /**
     * Opens the store at \a path, creating the directory, the file and the schema if needed,
     * or migrating an older schema. A broken file is moved aside as tracking.db.broken-<UTC time>
     * (with its -wal and -shm files) and replaced by a fresh store.
     */
    OpenResult open( const QString &path );
    void close();
    bool isOpen() const;
    QString path() const;
    QString lastError() const;

    //! Returns PRAGMA user_version of the open store, -1 if not open
    int schemaVersion() const;

    // ---- controller writes ----

    /**
     * Creates a session in the recording state, with its "start" event (origin app), in one transaction.
     * Refuses (returns -1) if another session is open: at most one session is open at a time.
     */
    qint64 createSession( const QString &projectKey, const QString &layerId, const QDateTime &time, const QJsonObject &startDetails = QJsonObject() );

    /**
     * Marks an orphaned session interrupted, closing the open stretch at \a time (the time of the last stored
     * position, see TrackingRules::closeStretch), and appends \a event in the same transaction.
     * Changes the session only if it's still recording or paused; returns whether it changed.
     */
    bool markInterrupted( qint64 sessionId, Tracking::InterruptionCause cause, const QDateTime &time, const Tracking::EventRecord &event );

    //! Marks an interrupted or paused session stopped (no tracking provider running), with \a event in the same transaction
    bool markStopped( qint64 sessionId, const QDateTime &time, const Tracking::EventRecord &event );

    //! Marks a stopped session saved to the feature \a fid (step 2)
    bool markSaved( qint64 sessionId, qint64 fid, const QDateTime &time );

    //! Marks an open session discarded and deletes its positions, with the optional \a event, all in one transaction
    bool markDiscarded( qint64 sessionId, const QDateTime &time, const std::optional<Tracking::EventRecord> &event = std::nullopt );

    //! Deletes the positions of a session; the session row and its events stay
    bool deletePositions( qint64 sessionId );

    //! Deletes the positions of all sessions of a project (project removed); session rows and events stay
    bool deletePositionsOfProject( const QString &projectKey );

    bool appendEvent( qint64 sessionId, const QDateTime &time, const Tracking::EventRecord &event );

    //! Stores the final Stop point (source = final point), applying the same rules as appendPosition (step 2)
    std::optional<Tracking::Position> insertFinalPoint( qint64 sessionId, const Tracking::Fix &fix );

    //! Stores the translated labels and the distance format the native notification / Live Activity use
    bool setLabels( qint64 sessionId, const QString &labelsJson, const QString &distanceFormatJson );

    // ---- tracking provider writes ----

    /**
     * Stores one position of a recording session, applying the tracking rules: the 20 m filter and the
     * running distance within the current stretch. Position and session distance are written in one transaction.
     * Returns the stored position, or nothing if the session isn't recording or on error.
     */
    std::optional<Tracking::Position> appendPosition( qint64 sessionId, const Tracking::Fix &fix );

    /**
     * Changes the recording state and appends \a event in the same transaction.
     * - recording: from recording (first start, only the event is written), or from paused / interrupted
     *   (resume: opens a new stretch at \a time);
     * - paused: from recording, closes the stretch at \a time;
     * - stopped: from recording (closes the stretch) or paused;
     * - interrupted: from recording (closes the stretch) or paused, with \a cause (a cause the provider recorded itself).
     * Returns false for any other transition.
     */
    bool setRecordingState( qint64 sessionId, Tracking::SessionState state, const QDateTime &time, const Tracking::EventRecord &event,
                            std::optional<Tracking::InterruptionCause> cause = std::nullopt );

    //! Stores the context flags (nullopt = unknown)
    bool setContextFlags( qint64 sessionId, std::optional<bool> batteryOptimized, std::optional<bool> powerSave );

    //! Queues a diagnostic message; the controller moves it to the app's diagnostic log. Never put coordinates here.
    bool appendOutbox( std::optional<qint64> sessionId, const QDateTime &time, const QString &message );

    // ---- reads ----

    /**
     * The open session (recording, paused, interrupted or stopped), if any.
     * \a ok (optional) is set to false if the read failed (e.g. SQLITE_BUSY or an I/O error):
     * nullopt then doesn't mean there's no open session.
     */
    std::optional<Tracking::Session> openSession( bool *ok = nullptr ) const;

    //! The session with \a sessionId, if any; \a ok as in openSession()
    std::optional<Tracking::Session> session( qint64 sessionId, bool *ok = nullptr ) const;

    //! Positions with row id > \a rowId, oldest first, at most \a limit
    QVector<Tracking::Position> positionsAfter( qint64 sessionId, qint64 rowId, int limit ) const;

    //! The last stored position of the session, or of one of its stretches
    std::optional<Tracking::Position> lastPosition( qint64 sessionId, std::optional<int> stretch = std::nullopt ) const;

    qint64 positionCount( qint64 sessionId ) const;

    //! Events of a session, oldest first
    QVector<Tracking::Event> eventsOf( qint64 sessionId ) const;

    //! All sessions, newest first (tracking history)
    QVector<Tracking::Session> sessions() const;

    //! Reads and deletes the queued diagnostic messages, in one transaction
    QVector<Tracking::OutboxEntry> takeOutbox();

  private:
    enum class PrepareResult
    {
      Ok,
      NewerSchema,
      Broken, // the file can't be used: move it aside and start over
      Failed, // e.g. locked by another process: leave the file alone
    };

    PrepareResult openAndPrepare();
    bool createSchemaV1();
    void moveBrokenFileAside() const;

    std::optional<Tracking::Position> insertPosition( qint64 sessionId, const Tracking::Fix &fix, Tracking::PositionSource source );

    //! Shared implementation of all state changes; runs in the caller's transaction
    bool applyState( qint64 sessionId, const QVector<Tracking::SessionState> &allowedFrom, Tracking::SessionState target,
                     const QDateTime &time, std::optional<Tracking::InterruptionCause> cause );

    bool insertEvent( qint64 sessionId, const QDateTime &time, const Tracking::EventRecord &event );

    bool exec( const char *sql );
    void setError( const QString &context );

    sqlite3 *mDb = nullptr;
    QString mPath;
    QString mLastError;

};

#endif // TRACKINGSTORE_H
