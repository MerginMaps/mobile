/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef DESKTOPTRACKINGPROVIDER_H
#define DESKTOPTRACKINGPROVIDER_H

#include <QObject>
#include <QTimeZone>
#include <QTimer>
#include <QVector>

#include <memory>
#include <random>

#include "abstracttrackingprovider.h"
#include "trackingstore.h"
#include "trackingtypes.h"

/**
 * Generates simulated positions for the desktop tracking provider.
 *
 * Positions come out directly in the store's terms: WGS84 longitude / latitude, ellipsoidal height,
 * accuracies, speed and a UTC timestamp. No geoid or antenna-height conversion and no QGIS.
 *
 * The source moves along a circle around the start point at a constant speed. Horizontal accuracy
 * follows a repeating pattern that mixes good positions with some above 20 m and some with unknown
 * accuracy, so the tracking rules are exercised in every run.
 *
 * Two ways to run it:
 * - timer: start() / stop() drive a QTimer with the interval; positions are stamped with the clock's time.
 *   While stopped, the source keeps moving with time, so a pause shows as a gap in the line.
 * - steps (tests): step( count ) produces positions synchronously, stamped startTime + n * interval;
 *   skip( count ) moves on without producing positions. The same seed gives the same track.
 */
class SimulatedTrackSource : public QObject
{
    Q_OBJECT

  public:
    struct Settings
    {
      //! Start point; default is the point SimulatedPositionProvider uses
      double startLongitude = 17.107137342092614;
      double startLatitude = 48.10301740375036;

      //! Time of the first position produced by step()
      QDateTime startTime = QDateTime( QDate( 2026, 1, 1 ), QTime( 8, 0 ), QTimeZone::UTC );

      //! When false, start() / stop() don't run a timer; positions only come from step()
      bool useTimer = true;

      double radiusMeters = 100;
      double speedMetersPerSecond = 1.4;
      int intervalMs = 1000;
      double baseEllipsoidalHeight = 200;

      //! Random seed for the small noise on accuracy and height; 0 picks a random seed
      quint32 seed = 0;

      //! Horizontal accuracies in metres, repeated; 0 means unknown accuracy
      QVector<double> accuracyPattern = { 3.0, 4.0, 5.0, 25.0, 4.0, 0.0, 6.0, 3.5 };
    };

    explicit SimulatedTrackSource( const Settings &settings, Tracking::Clock clock = {}, QObject *parent = nullptr );
    ~SimulatedTrackSource() override;

    const Settings &settings() const;

    //! Starts producing positions on the timer (if useTimer)
    void start();

    //! Stops the timer
    void stop();

    bool isRunning() const;

    //! Produces \a count positions synchronously
    void step( int count = 1 );

    //! Moves on by \a count intervals without producing positions
    void skip( int count = 1 );

    //! Number of positions produced so far
    int producedCount() const;

  signals:
    void fixProduced( const Tracking::Fix &fix );

  private:
    Tracking::Fix makeFix( const QDateTime &time );
    void advance( double meters );
    void onTimer();

    Settings mSettings;
    Tracking::Clock mClock;
    QTimer mTimer;
    std::mt19937 mGenerator;

    int mStepIndex = 0;      //!< intervals passed in step mode (produced or skipped)
    int mProducedCount = 0;
    double mTravelledMeters = 0;
    QDateTime mStoppedAt;    //!< timer mode: when the source was stopped, to move on during the pause
};

/**
 * Tracking provider for desktop, running in the app's process.
 *
 * It doesn't use PositionKit: like the platform tracking providers, it owns its position source
 * (here a SimulatedTrackSource) and writes every position into the store through its own
 * store connection. It exists to exercise the store, the controller and the UI on desktop and in CI,
 * not to record real tracks.
 *
 * Its destructor writes nothing: destroying it without stop() leaves the session recording,
 * which is exactly how a killed tracking provider looks to the controller.
 */
class DesktopTrackingProvider : public AbstractTrackingProvider
{
    Q_OBJECT

  public:
    explicit DesktopTrackingProvider( const QString &storePath, const SimulatedTrackSource::Settings &settings = SimulatedTrackSource::Settings(),
                                      Tracking::Clock clock = {}, QObject *parent = nullptr );
    ~DesktopTrackingProvider() override;

    QString name() const override;
    bool start( qint64 sessionId ) override;
    bool pause( Tracking::EventOrigin origin ) override;
    bool resume( Tracking::EventOrigin origin ) override;
    bool stop( Tracking::EventOrigin origin ) override;
    bool isAlive() const override;

    qint64 sessionId() const;

  private:
    //! The position source; tests drive it with step()
    SimulatedTrackSource *source() const;

    void onFix( const Tracking::Fix &fix );
    void outbox( const QString &message );
    QDateTime now() const;

    QString mStorePath;
    TrackingStore mStore;
    std::unique_ptr<SimulatedTrackSource> mSource;
    Tracking::Clock mClock;

    qint64 mSessionId = -1;
    bool mAlive = false;
    bool mPaused = false;
    bool mReportedWriteError = false;

    friend class TestPosition;
};

#endif // DESKTOPTRACKINGPROVIDER_H
