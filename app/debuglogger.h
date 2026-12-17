/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef DEBUGLOGGER_H
#define DEBUGLOGGER_H

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <atomic>
#include <csignal>
#include <memory>

#include "position/geoposition.h"

class QQuickWindow;
class QThread;
class QgsMapLayer;
class QgsProject;
class QgsVectorLayer;
class ActiveLayer;
class ActiveProject;
class AppSettings;
class PositionKit;
class SynchronizationManager;

/**
 * Verbose diagnostics used to investigate crashes on low-end devices.
 *
 * Only observes the application, everything is written to the internal log file (see CoreUtils::log).
 * Attribute values, user names and full network urls are never logged.
 */
class DebugLogger : public QObject
{
    Q_OBJECT

  public:
    /**
     * Installs the Qt message handler, crash handlers and memory watcher and logs how the previous run ended.
     * \param dataDir writable directory where the run state file is kept
     */
    explicit DebugLogger( const QString &dataDir, QObject *parent = nullptr );
    ~DebugLogger() override;

    void watchProject( ActiveProject *activeProject );
    void watchActiveLayer( ActiveLayer *activeLayer );
    void watchPosition( PositionKit *positionKit );
    void watchSync( SynchronizationManager *syncManager );
    void watchNetwork();
    void watchWindow( QQuickWindow *window );
    void logSettings( const AppSettings &settings ) const;

    //! Returns one line summary of the current memory usage of the process, empty if not supported on the platform
    static QString memoryInfo();

    bool eventFilter( QObject *watched, QEvent *event ) override;

  private:
    struct MemoryUsage
    {
      qint64 used = -1; // bytes the system accounts to the app, iOS kills the app based on this number
      qint64 peak = -1;
      qint64 resident = -1;
      qint64 available = -1; // bytes left before the app gets killed (iOS) or free memory of the device (Android, Linux)
    };

    static MemoryUsage memoryUsage();
    static QString toMegabytes( qint64 bytes );

    static void messageHandler( QtMsgType type, const QMessageLogContext &context, const QString &message );
    static void terminateHandler();

    void logPreviousRun() const;
    void logDevice() const;
    void writeRunState( const QString &state ) const;
    void startWatcher();
    void watch() const;

    void logProject( const QgsProject *project );
    void logLayer( const QgsMapLayer *layer, int index ) const;
    void watchVectorLayer( QgsVectorLayer *layer );
    void logPosition( const GeoPosition &position );

#ifdef Q_OS_DARWIN
    static constexpr int CRASH_SIGNALS[] = { SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
    static constexpr int CRASH_SIGNALS_COUNT = 6;

    void installSignalHandlers() const;
    // only async-signal-safe calls are allowed in these
    static void signalHandler( int signalNumber, siginfo_t *info, void *context );
    static void writeRaw( const char *text );
    static void writeRawHex( quint64 number );

    static struct sigaction sPreviousActions[CRASH_SIGNALS_COUNT];
    static int sLogFd;
    static int sStateFd;
#endif

    static QtMessageHandler sPreviousMessageHandler;
    static std::terminate_handler sPreviousTerminateHandler;

    QString mStateFilePath;

    std::unique_ptr<QThread> mWatcher;
    std::atomic_bool mStopWatcher = false;
    QTimer mHeartbeatTimer;
    QElapsedTimer mClock;
    std::atomic<qint64> mLastHeartbeat = 0;

    GeoPosition mLastPosition;
    QElapsedTimer mLastPositionLogged;
    qsizetype mLastTouchPoints = 0;
};

#endif // DEBUGLOGGER_H
