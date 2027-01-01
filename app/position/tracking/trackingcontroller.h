/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TRACKINGCONTROLLER_H
#define TRACKINGCONTROLLER_H

#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

#include "abstracttrackingprovider.h"
#include "trackingstore.h"
#include "trackingtypes.h"

/**
 * The tracking controller: the app-side state machine of position tracking.
 *
 * Created once at app start and kept for the whole run, whatever project is loaded and whether
 * it has tracking enabled: it has to find an open or interrupted session before any project is
 * loaded, keep an open session controllable, and do the store-wide work (outbox, history).
 *
 * The state is always derived from the open session in the store; the controller never keeps its
 * own copy as the truth. Commands go to the tracking provider; what the provider produces is read
 * back from the store, once a second while a session is open and the app is active.
 *
 * On construction and on every return to the foreground the controller checks whether the open
 * session's tracking provider is still alive. If it isn't, the session is marked interrupted with
 * a cause from InterruptionClassifier.
 */
class TrackingController : public QObject
{
    Q_OBJECT

    Q_PROPERTY( State state READ state NOTIFY stateChanged )
    Q_PROPERTY( qint64 sessionId READ sessionId NOTIFY sessionChanged )
    Q_PROPERTY( QDateTime startedAt READ startedAt NOTIFY sessionChanged )
    Q_PROPERTY( QDateTime recordingTimeBase READ recordingTimeBase NOTIFY sessionChanged )
    Q_PROPERTY( qint64 recordedMs READ recordedMs NOTIFY sessionChanged )
    Q_PROPERTY( double distanceMeters READ distanceMeters NOTIFY sessionChanged )
    Q_PROPERTY( QString interruptionCause READ interruptionCause NOTIFY sessionChanged )
    Q_PROPERTY( QDateTime interruptedAt READ interruptedAt NOTIFY sessionChanged )
    Q_PROPERTY( bool storeAvailable READ storeAvailable NOTIFY storeAvailableChanged )
    Q_PROPERTY( QString projectKey READ projectKey NOTIFY projectKeyChanged )

  public:
    enum State
    {
      Idle,
      Recording,
      Paused,
      Interrupted,
      StoppedUnsaved,
    };
    Q_ENUM( State )

    //! Creates the tracking provider for a start or a resume after an interruption
    using ProviderFactory = std::function<std::unique_ptr<AbstractTrackingProvider>()>;

    static constexpr int POLL_INTERVAL_MS = 1000;
    static constexpr int POSITIONS_PAGE_SIZE = 1000;
    static constexpr int STOP_TIMEOUT_MS = 5000;

    TrackingController( const QString &storePath, ProviderFactory providerFactory, Tracking::Clock clock = {}, QObject *parent = nullptr );

    //! Doesn't stop the tracking provider: quitting the app is an interruption, not a Stop
    ~TrackingController() override;

    State state() const;
    qint64 sessionId() const;
    QDateTime startedAt() const;

    /**
     * While recording: the moment the recording clock would have started if there were no pauses
     * (stretch start - recorded time), so QML can tick the clock itself as now - recordingTimeBase.
     * Invalid when not recording; use recordedMs then.
     */
    QDateTime recordingTimeBase() const;
    qint64 recordedMs() const;
    double distanceMeters() const;
    QString interruptionCause() const;
    QDateTime interruptedAt() const;
    bool storeAvailable() const;
    QString projectKey() const;

    //! The current open session, if any
    std::optional<Tracking::Session> session() const;

    //! The tracking provider of the open session, if this controller started or attached one
    AbstractTrackingProvider *provider() const;

    /**
     * Starts a new session for \a layerId of the project \a projectKey: creates the session and its "start"
     * event in one transaction, then starts the tracking provider. Fails if a session is open.
     */
    Q_INVOKABLE bool start( const QString &projectKey, const QString &layerId );
    Q_INVOKABLE bool pause();
    Q_INVOKABLE bool resume();

    /**
     * Stops the tracking provider and waits until the store shows the session stopped. Saving comes in step 2.
     * While it waits, other commands and the alive check are refused.
     */
    Q_INVOKABLE bool stop();

    //! Recovery choice "Resume": a new tracking provider continues the interrupted session in a new stretch
    Q_INVOKABLE bool resumeInterrupted();

    //! Recovery choice "Stop & save": marks the interrupted session stopped, without a final point
    Q_INVOKABLE bool stopInterrupted();

    //! Discards the open session: marks it discarded and deletes its positions; events stay
    Q_INVOKABLE bool discard();

    //! Tells the controller which project is loaded (Project::id() / LocalProject::id())
    void setProject( const QString &projectKey );

    //! Reads new positions and the session from the store and drains the outbox (the 1 s poll)
    Q_INVOKABLE void refresh();

    //! Checks whether the open session's tracking provider is alive; marks the session interrupted if it isn't
    void checkProvider();

  signals:
    void stateChanged();
    void sessionChanged();
    void projectKeyChanged();
    void storeAvailableChanged();

    //! New kept positions of the open session, oldest first, for the track renderer
    void positionsAppended( const QVector<Tracking::Position> &positions );

  private:
    void onApplicationStateChanged( Qt::ApplicationState state );
    void updateSession( const std::optional<Tracking::Session> &session );
    void readNewPositions();
    void drainOutbox();
    void updateTimer();
    void markOrphanedSessionInterrupted( const Tracking::Session &session );

    //! Opens the store if it isn't open yet (a failed open is retried); returns whether it's available
    bool ensureStoreOpen();

    //! True (and logs) if a stop is waiting for the provider's confirmation; \a command is refused then
    bool refuseWhileStopping( const QString &command ) const;

    bool waitForState( qint64 sessionId, Tracking::SessionState state, int timeoutMs );
    void log( const QString &message ) const;
    QDateTime now() const;

    TrackingStore mStore;
    QString mStorePath;
    bool mStoreAvailable = false;
    bool mStopping = false;
    ProviderFactory mProviderFactory;
    Tracking::Clock mClock;
    std::unique_ptr<AbstractTrackingProvider> mProvider;

    std::optional<Tracking::Session> mSession;
    qint64 mLastRowId = 0;
    QString mProjectKey;

    QTimer mPollTimer;
    bool mAppActive = true;

    friend class TestPosition;
};

#endif // TRACKINGCONTROLLER_H
