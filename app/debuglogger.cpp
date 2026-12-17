/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "debuglogger.h"

#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QMutex>
#include <QQuickWindow>
#include <QScreen>
#include <QSGRendererInterface>
#include <QThread>
#include <QThreadPool>
#include <QTouchEvent>
#include <QtMath>

#include <cmath>
#include <exception>

#include "qgsvectorlayerlabeling.h"
#include "qgsexception.h"
#include "qgsrenderer.h"
#include "qgslabelingenginesettings.h"
#include "qgsnetworkaccessmanager.h"
#include "qgsnetworkreply.h"
#include "qgsproject.h"
#include "qgsvectorlayer.h"
#include "qgswkbtypes.h"

#include "activelayer.h"
#include "activeproject.h"
#include "appsettings.h"
#include "coreutils.h"
#include "inpututils.h"
#include "ios/iosutils.h"
#include "position/positionkit.h"
#include "synchronizationmanager.h"

#ifdef Q_OS_DARWIN
#include <TargetConditionals.h>
#include <execinfo.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <sys/sysctl.h>
#include <unistd.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#endif

constexpr int HEARTBEAT_INTERVAL = 100; // ms
constexpr int WATCHER_INTERVAL = 100; // ms
constexpr int MEMORY_LOG_INTERVAL = 1000; // ms
constexpr int MAIN_THREAD_BLOCKED_LIMIT = 500; // ms
constexpr int WATCHER_SUSPENDED_LIMIT = 3000; // ms
constexpr qint64 MEMORY_JUMP = 20 * 1024 * 1024; // bytes
constexpr qint64 PREVIOUS_LOG_TAIL = 128 * 1024; // bytes

QtMessageHandler DebugLogger::sPreviousMessageHandler = nullptr;
std::terminate_handler DebugLogger::sPreviousTerminateHandler = nullptr;

#ifdef Q_OS_DARWIN
struct sigaction DebugLogger::sPreviousActions[DebugLogger::CRASH_SIGNALS_COUNT];
int DebugLogger::sLogFd = -1;
int DebugLogger::sStateFd = -1;
#endif

DebugLogger::DebugLogger( const QString &dataDir, QObject *parent )
  : QObject( parent )
  , mStateFilePath( dataDir + QStringLiteral( "/.debug_run_state" ) )
{
  // needs to go first, before the state file is overwritten
  logPreviousRun();
  writeRunState( QStringLiteral( "ApplicationActive" ) );
  logDevice();

  sPreviousMessageHandler = qInstallMessageHandler( &DebugLogger::messageHandler );
  sPreviousTerminateHandler = std::set_terminate( &DebugLogger::terminateHandler );

#ifdef Q_OS_DARWIN
  installSignalHandlers();
#endif
#ifdef Q_OS_IOS
  IosUtils::logSystemEvents();
#endif

  connect( qGuiApp, &QGuiApplication::applicationStateChanged, this, [this]( Qt::ApplicationState state )
  {
    const QString stateName = QVariant::fromValue( state ).toString();
    writeRunState( stateName );
    CoreUtils::log( QStringLiteral( "AppState" ), QStringLiteral( "%1 | %2" ).arg( stateName, memoryInfo() ) );
  } );
  connect( qGuiApp, &QCoreApplication::aboutToQuit, this, [this]()
  {
    writeRunState( QStringLiteral( "quit" ) );
  } );

  startWatcher();
}

DebugLogger::~DebugLogger()
{
  mStopWatcher = true;
  if ( mWatcher )
  {
    mWatcher->wait();
  }

  qInstallMessageHandler( sPreviousMessageHandler );
  std::set_terminate( sPreviousTerminateHandler );
}

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------

DebugLogger::MemoryUsage DebugLogger::memoryUsage()
{
  MemoryUsage usage;

#if defined( Q_OS_DARWIN )
  task_vm_info_data_t info;
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  if ( task_info( mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>( &info ), &count ) == KERN_SUCCESS )
  {
    usage.used = static_cast<qint64>( info.phys_footprint );
    usage.resident = static_cast<qint64>( info.resident_size );
    usage.peak = static_cast<qint64>( info.ledger_phys_footprint_peak );
  }
#if TARGET_OS_IPHONE
  usage.available = static_cast<qint64>( os_proc_available_memory() );
#endif
#elif defined( Q_OS_LINUX )
  // returns the value of "Name:   1234 kB" in bytes
  const auto readValue = []( const QByteArray & content, const QByteArray & name ) -> qint64
  {
    const qsizetype start = content.indexOf( name );
    if ( start < 0 )
    {
      return -1;
    }
    const qsizetype valueStart = start + name.size();
    const qsizetype end = content.indexOf( "kB", valueStart );
    return content.mid( valueStart, end - valueStart ).trimmed().toLongLong() * 1024;
  };

  QFile status( QStringLiteral( "/proc/self/status" ) );
  if ( status.open( QIODevice::ReadOnly ) )
  {
    const QByteArray content = status.readAll();
    usage.resident = readValue( content, "VmRSS:" );
    usage.peak = readValue( content, "VmHWM:" );
    usage.used = usage.resident;
  }
  QFile meminfo( QStringLiteral( "/proc/meminfo" ) );
  if ( meminfo.open( QIODevice::ReadOnly ) )
  {
    usage.available = readValue( meminfo.readAll(), "MemAvailable:" );
  }
#endif

  return usage;
}

QString DebugLogger::toMegabytes( qint64 bytes )
{
  return bytes < 0 ? QStringLiteral( "?" ) : QString::number( bytes / ( 1024 * 1024 ) );
}

QString DebugLogger::memoryInfo()
{
  const MemoryUsage usage = memoryUsage();
  if ( usage.used < 0 )
  {
    return {};
  }

  return QStringLiteral( "mem used=%1MB peak=%2MB rss=%3MB left=%4MB" )
         .arg( toMegabytes( usage.used ), toMegabytes( usage.peak ), toMegabytes( usage.resident ), toMegabytes( usage.available ) );
}

void DebugLogger::startWatcher()
{
  mClock.start();

  mHeartbeatTimer.setInterval( HEARTBEAT_INTERVAL );
  connect( &mHeartbeatTimer, &QTimer::timeout, this, [this]()
  {
    mLastHeartbeat = mClock.elapsed();
  } );
  mHeartbeatTimer.start();

  mWatcher.reset( QThread::create( [this]() { watch(); } ) );
  mWatcher->setObjectName( QStringLiteral( "DebugLogger" ) );
  mWatcher->start();
}

void DebugLogger::watch() const
{
  qint64 lastLoop = mClock.elapsed();
  qint64 lastMemoryLog = -MEMORY_LOG_INTERVAL;
  qint64 lastUsed = 0;
  qint64 blockedSince = -1;
  qint64 lastBlockedLog = 0;
  qint64 ignoreHeartbeatUntil = 0;

  while ( !mStopWatcher )
  {
    const qint64 now = mClock.elapsed();

    // the system suspends all threads of the app in background, that is not a freeze
    if ( now - lastLoop > WATCHER_SUSPENDED_LIMIT )
    {
      CoreUtils::log( QStringLiteral( "Watcher" ), QStringLiteral( "Whole process was not running for %1 ms (suspended or starving)" ).arg( now - lastLoop ) );
      ignoreHeartbeatUntil = now + 1000;
      blockedSince = -1;
    }
    lastLoop = now;

    const MemoryUsage usage = memoryUsage();
    const bool memoryJumped = qAbs( usage.used - lastUsed ) > MEMORY_JUMP;
    if ( usage.used >= 0 && ( memoryJumped || now - lastMemoryLog >= MEMORY_LOG_INTERVAL ) )
    {
      CoreUtils::log( QStringLiteral( "Memory" ), QStringLiteral( "used=%1MB (%2MB) peak=%3MB rss=%4MB left=%5MB" )
                      .arg( toMegabytes( usage.used ) )
                      .arg( ( usage.used - lastUsed ) / ( 1024 * 1024 ) )
                      .arg( toMegabytes( usage.peak ), toMegabytes( usage.resident ), toMegabytes( usage.available ) ) );
      lastUsed = usage.used;
      lastMemoryLog = now;
    }

    const qint64 lastHeartbeat = mLastHeartbeat;
    const bool isBlocked = now > ignoreHeartbeatUntil && now - lastHeartbeat > MAIN_THREAD_BLOCKED_LIMIT;
    if ( isBlocked && ( blockedSince < 0 || now - lastBlockedLog > 1000 ) )
    {
      blockedSince = lastHeartbeat;
      lastBlockedLog = now;
      CoreUtils::log( QStringLiteral( "Watcher" ), QStringLiteral( "Main thread is blocked for %1 ms" ).arg( now - lastHeartbeat ) );
    }
    else if ( !isBlocked && blockedSince >= 0 )
    {
      CoreUtils::log( QStringLiteral( "Watcher" ), QStringLiteral( "Main thread runs again, was blocked for about %1 ms" ).arg( lastHeartbeat - blockedSince ) );
      blockedSince = -1;
    }

    QThread::msleep( WATCHER_INTERVAL );
  }
}

// ---------------------------------------------------------------------------
// Crashes and previous run
// ---------------------------------------------------------------------------

void DebugLogger::writeRunState( const QString &state ) const
{
  QFile file( mStateFilePath );
  if ( file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
  {
    file.write( state.toUtf8() );
  }
}

void DebugLogger::logPreviousRun() const
{
  const QString topic = QStringLiteral( "Previous run" );

  QFile stateFile( mStateFilePath );
  if ( !stateFile.open( QIODevice::ReadOnly ) )
  {
    CoreUtils::log( topic, QStringLiteral( "No information, this is the first run with debug logs" ) );
    return;
  }
  const QString state = QString::fromUtf8( stateFile.readAll() );

  QString verdict;
  if ( state == QStringLiteral( "quit" ) )
  {
    verdict = QStringLiteral( "quit normally" );
  }
  else if ( state == QStringLiteral( "crashed" ) )
  {
    verdict = QStringLiteral( "CRASHED, search for '*** CRASH' above" );
  }
  else if ( state == QStringLiteral( "ApplicationActive" ) )
  {
    verdict = QStringLiteral( "ENDED UNEXPECTEDLY IN FOREGROUND without a crash signal, most likely killed by the system (out of memory or frozen)" );
  }
  else
  {
    verdict = QStringLiteral( "ended in background (%1), closed by the user or by the system" ).arg( state );
  }
  CoreUtils::log( topic, verdict );

  QFile logFile( CoreUtils::logFilename() );
  if ( logFile.open( QIODevice::ReadOnly ) )
  {
    logFile.seek( qMax<qint64>( 0, logFile.size() - PREVIOUS_LOG_TAIL ) );
    const QList<QByteArray> lines = logFile.readAll().split( '\n' );
    for ( auto it = lines.crbegin(); it != lines.crend(); ++it )
    {
      if ( it->contains( " Memory: " ) )
      {
        CoreUtils::log( topic, QStringLiteral( "last memory record: %1" ).arg( QString::fromUtf8( *it ) ) );
        break;
      }
    }
  }
}

void DebugLogger::terminateHandler()
{
  QString reason = QStringLiteral( "no active exception" );
  if ( const std::exception_ptr exception = std::current_exception() )
  {
    try
    {
      std::rethrow_exception( exception );
    }
    catch ( const QgsException &e )
    {
      reason = QStringLiteral( "QgsException: %1" ).arg( e.what() );
    }
    catch ( const std::exception &e )
    {
      reason = QStringLiteral( "std::exception: %1" ).arg( QString::fromUtf8( e.what() ) );
    }
    catch ( ... )
    {
      reason = QStringLiteral( "unknown exception" );
    }
  }
  CoreUtils::log( QStringLiteral( "Crash" ), QStringLiteral( "std::terminate called, %1 | %2" ).arg( reason, memoryInfo() ) );

  if ( sPreviousTerminateHandler )
  {
    sPreviousTerminateHandler();
  }
  std::abort();
}

#ifdef Q_OS_DARWIN
void DebugLogger::installSignalHandlers() const
{
  sLogFd = ::open( QFile::encodeName( CoreUtils::logFilename() ).constData(), O_WRONLY | O_APPEND | O_CREAT, 0644 );
  sStateFd = ::open( QFile::encodeName( mStateFilePath ).constData(), O_WRONLY | O_CREAT, 0644 );

  // the handler needs its own stack, otherwise we would not be able to log a stack overflow
  static char alternativeStack[128 * 1024];
  stack_t stack = {};
  stack.ss_sp = alternativeStack;
  stack.ss_size = sizeof( alternativeStack );
  sigaltstack( &stack, nullptr );

  // the first call may allocate memory, which is not allowed in the handler
  void *frames[1];
  backtrace( frames, 1 );

  for ( int i = 0; i < CRASH_SIGNALS_COUNT; ++i )
  {
    struct sigaction action = {};
    action.sa_sigaction = &DebugLogger::signalHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset( &action.sa_mask );
    sigaction( CRASH_SIGNALS[i], &action, &sPreviousActions[i] );
  }

  CoreUtils::log( QStringLiteral( "Crash" ), QStringLiteral( "Handlers installed, image slide 0x%1" ).arg( _dyld_get_image_vmaddr_slide( 0 ), 0, 16 ) );
}

void DebugLogger::writeRaw( const char *text )
{
  size_t length = 0;
  while ( text[length] != '\0' )
  {
    ++length;
  }
  if ( ::write( sLogFd, text, length ) < 0 )
  {
    return; // nothing we can do about it here
  }
}

void DebugLogger::writeRawHex( quint64 number )
{
  char text[19];
  text[0] = '0';
  text[1] = 'x';
  for ( int i = 0; i < 16; ++i )
  {
    text[2 + i] = "0123456789abcdef"[( number >> ( 60 - 4 * i ) ) & 0xf];
  }
  text[18] = '\0';
  writeRaw( text );
}

void DebugLogger::signalHandler( int signalNumber, siginfo_t *info, void * )
{
  // give the signal back to the system first, so that a crash in this handler can not end in a loop
  for ( int i = 0; i < CRASH_SIGNALS_COUNT; ++i )
  {
    sigaction( CRASH_SIGNALS[i], &sPreviousActions[i], nullptr );
  }

  const char *name = "unknown";
  switch ( signalNumber )
  {
    case SIGSEGV: name = "SIGSEGV"; break;
    case SIGABRT: name = "SIGABRT"; break;
    case SIGBUS: name = "SIGBUS"; break;
    case SIGILL: name = "SIGILL"; break;
    case SIGFPE: name = "SIGFPE"; break;
    case SIGTRAP: name = "SIGTRAP"; break;
    default: break;
  }

  writeRaw( "\n*** CRASH signal " );
  writeRaw( name );
  writeRaw( " address " );
  writeRawHex( reinterpret_cast<quint64>( info->si_addr ) );
  writeRaw( pthread_main_np() ? " on main thread\n" : " on background thread\n" );

  if ( ::ftruncate( sStateFd, 0 ) == 0 && ::pwrite( sStateFd, "crashed", 7, 0 ) < 0 )
  {
    writeRaw( "*** could not write run state\n" );
  }

  void *frames[64];
  const int framesCount = backtrace( frames, 64 );
  backtrace_symbols_fd( frames, framesCount, sLogFd );
  writeRaw( "*** END OF CRASH\n" );

  // Let the system create its own crash report. A real fault happens again once this handler returns,
  // signals sent by a function call (abort, kill) need to be sent again.
  if ( signalNumber == SIGABRT || info->si_code <= 0 || info->si_code == SI_USER )
  {
    raise( signalNumber );
  }
}
#endif

void DebugLogger::messageHandler( QtMsgType type, const QMessageLogContext &context, const QString &message )
{
  if ( sPreviousMessageHandler )
  {
    sPreviousMessageHandler( type, context, message );
  }

  const QLatin1String category( context.category ? context.category : "" );
  if ( category == QLatin1String( CoreUtils::LOG_CATEGORY ) )
  {
    return; // console output of CoreUtils::log, it is already in the log file
  }

  // do not let one repeated message flood the log
  static QMutex mutex;
  static QString lastMessage;
  static int repeated = 0;
  int skipped = 0;
  {
    const QMutexLocker locker( &mutex );
    if ( message == lastMessage && type != QtFatalMsg )
    {
      ++repeated;
      if ( repeated > 20 && repeated % 100 != 0 )
      {
        return;
      }
    }
    else
    {
      skipped = repeated;
      repeated = 0;
      lastMessage = message;
    }
  }

  if ( skipped > 20 )
  {
    CoreUtils::log( QStringLiteral( "Qt" ), QStringLiteral( "(previous message was repeated %1 times)" ).arg( skipped ) );
  }

  QString level;
  switch ( type )
  {
    case QtDebugMsg: level = QStringLiteral( "debug" ); break;
    case QtInfoMsg: level = QStringLiteral( "info" ); break;
    case QtWarningMsg: level = QStringLiteral( "WARNING" ); break;
    case QtCriticalMsg: level = QStringLiteral( "CRITICAL" ); break;
    case QtFatalMsg: level = QStringLiteral( "FATAL" ); break;
  }
  CoreUtils::log( QStringLiteral( "Qt %1 [%2]" ).arg( level, category ), message );
}

// ---------------------------------------------------------------------------
// Device, window and settings
// ---------------------------------------------------------------------------

void DebugLogger::logDevice() const
{
  const QString topic = QStringLiteral( "Device" );
  CoreUtils::log( topic, QStringLiteral( "model=%1 system=%2 cpu=%3 cores=%4 render threads=%5" )
                  .arg( InputUtils::getDeviceModel(), QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture() )
                  .arg( QThread::idealThreadCount() )
                  .arg( QThreadPool::globalInstance()->maxThreadCount() ) );
#ifdef Q_OS_DARWIN
  quint64 deviceMemory = 0;
  size_t size = sizeof( deviceMemory );
  if ( sysctlbyname( "hw.memsize", &deviceMemory, &size, nullptr, 0 ) == 0 )
  {
    CoreUtils::log( topic, QStringLiteral( "total device memory=%1MB" ).arg( toMegabytes( static_cast<qint64>( deviceMemory ) ) ) );
  }
#endif
  CoreUtils::log( topic, QStringLiteral( "storage available=%1 total=%2" ).arg( CoreUtils::getAvailableDeviceStorage(), CoreUtils::getTotalDeviceStorage() ) );
  CoreUtils::log( topic, memoryInfo() );
}

void DebugLogger::logSettings( const AppSettings &settings ) const
{
  CoreUtils::log( QStringLiteral( "Settings" ), QStringLiteral( "autosync=%1 autolock position=%2 gps tolerance=%3 reuse values=%4 position provider=%5 antenna height=%6" )
                  .arg( settings.autosyncAllowed() )
                  .arg( settings.autolockPosition() )
                  .arg( settings.gpsAccuracyTolerance() )
                  .arg( settings.reuseLastEnteredValues() )
                  .arg( settings.activePositionProviderId() )
                  .arg( settings.gpsAntennaHeight() ) );
}

void DebugLogger::watchWindow( QQuickWindow *window )
{
  const QString topic = QStringLiteral( "Window" );

  // these signals come from the render thread
  connect( window, &QQuickWindow::sceneGraphInitialized, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "Scene graph initialized | %1" ).arg( memoryInfo() ) );
  }, Qt::DirectConnection );
  connect( window, &QQuickWindow::sceneGraphInvalidated, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "Scene graph invalidated | %1" ).arg( memoryInfo() ) );
  }, Qt::DirectConnection );

  if ( const QScreen *screen = window->screen() )
  {
    CoreUtils::log( topic, QStringLiteral( "window=%1x%2 screen=%3x%4 pixel ratio=%5 dpi=%6" )
                    .arg( window->width() ).arg( window->height() )
                    .arg( screen->size().width() ).arg( screen->size().height() )
                    .arg( screen->devicePixelRatio() ).arg( screen->physicalDotsPerInch() ) );
  }
  if ( const QSGRendererInterface *renderer = window->rendererInterface() )
  {
    CoreUtils::log( topic, QStringLiteral( "graphics api=%1" ).arg( static_cast<int>( renderer->graphicsApi() ) ) );
  }

  window->installEventFilter( this );
}

bool DebugLogger::eventFilter( QObject *watched, QEvent *event )
{
  const QString topic = QStringLiteral( "Input" );
  switch ( event->type() )
  {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    {
      const QList<QEventPoint> points = static_cast<const QTouchEvent *>( event )->points();
      const bool pointsChanged = points.size() != mLastTouchPoints;
      mLastTouchPoints = points.size();
      if ( event->type() == QEvent::TouchUpdate && !pointsChanged )
      {
        break; // finger is just moving
      }

      QStringList positions;
      for ( const QEventPoint &point : points )
      {
        positions << QStringLiteral( "[%1,%2]" ).arg( qRound( point.position().x() ) ).arg( qRound( point.position().y() ) );
      }
      QString phase = QStringLiteral( "fingers changed" );
      if ( event->type() == QEvent::TouchBegin )
      {
        phase = QStringLiteral( "begin" );
      }
      else if ( event->type() == QEvent::TouchEnd )
      {
        phase = QStringLiteral( "end" );
      }
      CoreUtils::log( topic, QStringLiteral( "touch %1 %2" ).arg( phase, positions.join( ' ' ) ) );
      break;
    }
    case QEvent::TouchCancel:
      CoreUtils::log( topic, QStringLiteral( "touch cancelled by the system" ) );
      break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    {
      const QPointF position = static_cast<const QMouseEvent *>( event )->position();
      CoreUtils::log( topic, QStringLiteral( "mouse %1 [%2,%3]" )
                      .arg( event->type() == QEvent::MouseButtonPress ? QStringLiteral( "press" ) : QStringLiteral( "release" ) )
                      .arg( qRound( position.x() ) ).arg( qRound( position.y() ) ) );
      break;
    }
    case QEvent::Resize:
    case QEvent::Expose:
    case QEvent::Close:
      CoreUtils::log( QStringLiteral( "Window" ), QStringLiteral( "event %1" ).arg( QVariant::fromValue( event->type() ).toString() ) );
      break;
    default:
      break;
  }
  return QObject::eventFilter( watched, event );
}

// ---------------------------------------------------------------------------
// Project and layers
// ---------------------------------------------------------------------------

void DebugLogger::watchProject( ActiveProject *activeProject )
{
  const QString topic = QStringLiteral( "Project" );

  connect( activeProject, &ActiveProject::loadingStarted, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "loading started | %1" ).arg( memoryInfo() ) );
  } );
  connect( activeProject, &ActiveProject::projectWillBeReloaded, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "will be reloaded | %1" ).arg( memoryInfo() ) );
  } );
  connect( activeProject, &ActiveProject::projectReloaded, this, &DebugLogger::logProject );
  connect( activeProject, &ActiveProject::loadingFinished, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "loading finished | %1" ).arg( memoryInfo() ) );
  } );
  connect( activeProject, &ActiveProject::mapThemeChanged, this, [topic]( const QString & theme )
  {
    CoreUtils::log( topic, QStringLiteral( "map theme changed to '%1' | %2" ).arg( theme, memoryInfo() ) );
  } );
}

void DebugLogger::watchActiveLayer( ActiveLayer *activeLayer )
{
  connect( activeLayer, &ActiveLayer::activeLayerChanged, this, []( const QString & name )
  {
    CoreUtils::log( QStringLiteral( "Layer" ), QStringLiteral( "active layer changed to '%1'" ).arg( name ) );
  } );
}

void DebugLogger::logProject( const QgsProject *project )
{
  const QString topic = QStringLiteral( "Project" );
  if ( !project )
  {
    return;
  }

  const QMap<QString, QgsMapLayer *> layers = project->mapLayers();
  CoreUtils::log( topic, QStringLiteral( "loaded file=%1 crs=%2 layers=%3 label candidates line=%4 polygon=%5 | %6" )
                  .arg( QFileInfo( project->fileName() ).fileName(), project->crs().authid() )
                  .arg( layers.size() )
                  .arg( project->labelingEngineSettings().maximumLineCandidatesPerCm() )
                  .arg( project->labelingEngineSettings().maximumPolygonCandidatesPerCmSquared() )
                  .arg( memoryInfo() ) );

  int index = 0;
  for ( QgsMapLayer *layer : layers )
  {
    ++index;
    logLayer( layer, index );
    if ( QgsVectorLayer *vectorLayer = qobject_cast<QgsVectorLayer *>( layer ) )
    {
      watchVectorLayer( vectorLayer );
    }
  }
}

void DebugLogger::logLayer( const QgsMapLayer *layer, int index ) const
{
  QString info = QStringLiteral( "#%1 '%2' id=%3 type=%4 provider=%5 valid=%6 crs=%7 opacity=%8" )
                 .arg( index )
                 .arg( layer->name(), layer->id(), QVariant::fromValue( layer->type() ).toString(), layer->providerType() )
                 .arg( layer->isValid() )
                 .arg( layer->crs().authid() )
                 .arg( layer->opacity() );

  if ( layer->hasScaleBasedVisibility() )
  {
    info += QStringLiteral( " scales=1:%1-1:%2" ).arg( layer->minimumScale(), 0, 'f', 0 ).arg( layer->maximumScale(), 0, 'f', 0 );
  }

  const QgsVectorLayer *vectorLayer = qobject_cast<const QgsVectorLayer *>( layer );
  if ( vectorLayer && vectorLayer->isValid() )
  {
    info += QStringLiteral( " geometry=%1 fields=%2 readonly=%3" )
            .arg( QgsWkbTypes::displayString( vectorLayer->wkbType() ) )
            .arg( vectorLayer->fields().count() )
            .arg( vectorLayer->readOnly() );

    if ( vectorLayer->renderer() )
    {
      info += QStringLiteral( " renderer=%1" ).arg( vectorLayer->renderer()->type() );
    }
    if ( vectorLayer->labelsEnabled() && vectorLayer->labeling() )
    {
      info += QStringLiteral( " labels=%1" ).arg( vectorLayer->labeling()->type() );
    }

    // counting features of remote layers would send network requests
    if ( vectorLayer->providerType() == QStringLiteral( "ogr" ) )
    {
      const QFileInfo source( vectorLayer->source().section( '|', 0, 0 ) );
      info += QStringLiteral( " features=%1 file=%2 (%3)" )
              .arg( vectorLayer->featureCount() )
              .arg( source.fileName(), CoreUtils::bytesToHumanSize( static_cast<double>( source.size() ) ) );
    }
  }
  CoreUtils::log( QStringLiteral( "Layer" ), info );
}

void DebugLogger::watchVectorLayer( QgsVectorLayer *layer )
{
  const QString topic = QStringLiteral( "Layer '%1'" ).arg( layer->name() );

  // the same layer can be passed more than once
  layer->disconnect( this );

  connect( layer, &QgsVectorLayer::editingStarted, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "editing started" ) );
  } );
  connect( layer, &QgsVectorLayer::editingStopped, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "editing stopped" ) );
  } );
  connect( layer, &QgsVectorLayer::editCommandStarted, this, [topic]( const QString & text )
  {
    CoreUtils::log( topic, QStringLiteral( "edit command '%1'" ).arg( text ) );
  } );
  connect( layer, &QgsVectorLayer::featureAdded, this, [topic]( QgsFeatureId fid )
  {
    CoreUtils::log( topic, QStringLiteral( "feature added to buffer, fid=%1" ).arg( fid ) );
  } );
  connect( layer, &QgsVectorLayer::featureDeleted, this, [topic]( QgsFeatureId fid )
  {
    CoreUtils::log( topic, QStringLiteral( "feature deleted from buffer, fid=%1" ).arg( fid ) );
  } );
  connect( layer, &QgsVectorLayer::geometryChanged, this, [topic]( QgsFeatureId fid, const QgsGeometry & )
  {
    CoreUtils::log( topic, QStringLiteral( "geometry changed, fid=%1" ).arg( fid ) );
  } );
  connect( layer, &QgsVectorLayer::beforeCommitChanges, this, [topic]( bool )
  {
    CoreUtils::log( topic, QStringLiteral( "COMMIT starts | %1" ).arg( memoryInfo() ) );
  } );
  connect( layer, &QgsVectorLayer::committedFeaturesAdded, this, [topic]( const QString &, const QgsFeatureList & features )
  {
    CoreUtils::log( topic, QStringLiteral( "committed %1 new features" ).arg( features.size() ) );
  } );
  connect( layer, &QgsVectorLayer::committedAttributeValuesChanges, this, [topic]( const QString &, const QgsChangedAttributesMap & changes )
  {
    CoreUtils::log( topic, QStringLiteral( "committed attribute changes of %1 features" ).arg( changes.size() ) );
  } );
  connect( layer, &QgsVectorLayer::committedGeometriesChanges, this, [topic]( const QString &, const QgsGeometryMap & changes )
  {
    CoreUtils::log( topic, QStringLiteral( "committed geometry changes of %1 features" ).arg( changes.size() ) );
  } );
  connect( layer, &QgsVectorLayer::afterCommitChanges, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "COMMIT finished | %1" ).arg( memoryInfo() ) );
  } );
  connect( layer, &QgsVectorLayer::beforeRollBack, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "rollback starts" ) );
  } );
  connect( layer, &QgsVectorLayer::afterRollBack, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "rollback finished" ) );
  } );
  connect( layer, &QgsVectorLayer::raiseError, this, [topic]( const QString & error )
  {
    CoreUtils::log( topic, QStringLiteral( "ERROR %1" ).arg( error ) );
  } );
  connect( layer, &QgsMapLayer::repaintRequested, this, [topic]( bool deferred )
  {
    CoreUtils::log( topic, QStringLiteral( "repaint requested, deferred=%1" ).arg( deferred ) );
  } );
  connect( layer, &QgsMapLayer::willBeDeleted, this, [topic]()
  {
    CoreUtils::log( topic, QStringLiteral( "will be deleted" ) );
  } );
}

// ---------------------------------------------------------------------------
// Position
// ---------------------------------------------------------------------------

void DebugLogger::watchPosition( PositionKit *positionKit )
{
  connect( positionKit, &PositionKit::positionChanged, this, &DebugLogger::logPosition );
  connect( positionKit, &PositionKit::hasPositionChanged, this, []( bool hasPosition )
  {
    CoreUtils::log( QStringLiteral( "GPS" ), QStringLiteral( "has position=%1" ).arg( hasPosition ) );
  } );
  connect( positionKit, &PositionKit::positionProviderChanged, this, [this]( AbstractPositionProvider * provider )
  {
    if ( !provider )
    {
      return;
    }
    connect( provider, &AbstractPositionProvider::stateChanged, this, []( AbstractPositionProvider::State state )
    {
      CoreUtils::log( QStringLiteral( "GPS" ), QStringLiteral( "provider state=%1" ).arg( QVariant::fromValue( state ).toString() ) );
    } );
  } );
}

void DebugLogger::logPosition( const GeoPosition &position )
{
  // rough conversion is good enough to see how much the position jumps
  const double metersNorth = ( position.latitude - mLastPosition.latitude ) * 111320.0;
  const double metersEast = ( position.longitude - mLastPosition.longitude ) * 111320.0 * std::cos( qDegreesToRadians( position.latitude ) );
  const double moved = std::hypot( metersNorth, metersEast );

  // providers emit several changes for one position (accuracy, satellites, ...)
  const bool isRecent = mLastPositionLogged.isValid() && mLastPositionLogged.elapsed() < 900;
  if ( isRecent && !( moved > 0.5 ) )
  {
    return;
  }

  CoreUtils::log( QStringLiteral( "GPS" ), QStringLiteral( "lat=%1 lon=%2 alt=%3 accuracy=%4m speed=%5 direction=%6 fix=%7 satellites=%8/%9" )
                  .arg( position.latitude, 0, 'f', 8 )
                  .arg( position.longitude, 0, 'f', 8 )
                  .arg( position.elevation, 0, 'f', 2 )
                  .arg( position.hacc, 0, 'f', 2 )
                  .arg( position.speed, 0, 'f', 2 )
                  .arg( position.direction, 0, 'f', 1 )
                  .arg( position.fixStatusString )
                  .arg( position.satellitesUsed )
                  .arg( position.satellitesVisible )
                  + QStringLiteral( " moved=%1m" ).arg( moved, 0, 'f', 2 ) );
  mLastPosition = position;
  mLastPositionLogged.start();
}

// ---------------------------------------------------------------------------
// Sync and network
// ---------------------------------------------------------------------------

// project names are logged without namespace, it can be a user name
void DebugLogger::watchSync( SynchronizationManager *syncManager )
{
  const QString topic = QStringLiteral( "Sync" );

  connect( syncManager, &SynchronizationManager::syncStarted, this, [topic]( const QString & project )
  {
    CoreUtils::log( topic, QStringLiteral( "started %1 | %2" ).arg( project.section( '/', -1 ), memoryInfo() ) );
  } );
  connect( syncManager, &SynchronizationManager::syncFinished, this, [topic]( const QString & project, bool success, int version, bool reloadNeeded )
  {
    CoreUtils::log( topic, QStringLiteral( "finished %1 success=%2 version=%3 reload needed=%4 | %5" )
                    .arg( project.section( '/', -1 ) ).arg( success ).arg( version ).arg( reloadNeeded ).arg( memoryInfo() ) );
  } );
  connect( syncManager, &SynchronizationManager::syncCancelled, this, [topic]( const QString & project )
  {
    CoreUtils::log( topic, QStringLiteral( "cancelled %1" ).arg( project.section( '/', -1 ) ) );
  } );
  connect( syncManager, &SynchronizationManager::syncError, this, [topic]( const QString & project, int errorType, bool willRetry, const QString & message )
  {
    CoreUtils::log( topic, QStringLiteral( "error %1 type=%2 will retry=%3: %4" ).arg( project.section( '/', -1 ) ).arg( errorType ).arg( willRetry ).arg( message ) );
  } );
}

void DebugLogger::watchNetwork()
{
  const QString topic = QStringLiteral( "Network" );
  QgsNetworkAccessManager *manager = QgsNetworkAccessManager::instance();

  // log only hosts, urls of map services often contain access tokens
  connect( manager, qOverload<QgsNetworkRequestParameters>( &QgsNetworkAccessManager::requestAboutToBeCreated ), this, [topic]( const QgsNetworkRequestParameters & request )
  {
    CoreUtils::log( topic, QStringLiteral( "request %1 to %2" ).arg( request.requestId() ).arg( request.request().url().host() ) );
  } );
  connect( manager, qOverload<QgsNetworkReplyContent>( &QgsNetworkAccessManager::finished ), this, [topic]( const QgsNetworkReplyContent & reply )
  {
    CoreUtils::log( topic, QStringLiteral( "reply %1 from %2 http=%3 error=%4 bytes=%5 cached=%6" )
                    .arg( reply.requestId() )
                    .arg( reply.request().url().host() )
                    .arg( reply.attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt() )
                    .arg( static_cast<int>( reply.error() ) )
                    .arg( reply.rawHeader( "Content-Length" ).toLongLong() )
                    .arg( reply.attribute( QNetworkRequest::SourceIsFromCacheAttribute ).toBool() ) );
  } );
  connect( manager, qOverload<QgsNetworkRequestParameters>( &QgsNetworkAccessManager::requestTimedOut ), this, [topic]( const QgsNetworkRequestParameters & request )
  {
    CoreUtils::log( topic, QStringLiteral( "request %1 to %2 TIMED OUT" ).arg( request.requestId() ).arg( request.request().url().host() ) );
  } );
}
