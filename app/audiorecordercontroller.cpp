/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "audiorecordercontroller.h"

#include <QAudioDevice>
#include <QAudioInput>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QPermissions>
#include <QUuid>

#include <utility>

#include "coreutils.h"
#include "inpututils.h"
#include "featurelayerpair.h"
#include "attributeformmodel.h"
#include "attributeformproxymodel.h"

#include "qgsproject.h"

namespace
{
  const QString LOG_CONTEXT = QStringLiteral( "Audio recorder" );

  // good enough for speech, about 0.5 MB per minute
  constexpr int AUDIO_SAMPLE_RATE = 44100;
  constexpr int AUDIO_BIT_RATE = 64000;
  constexpr int AUDIO_CHANNEL_COUNT = 1;

  const QStringList &supportedAudioSuffixes()
  {
    static const QStringList suffixes =
    {
      QStringLiteral( "m4a" ),
      QStringLiteral( "aac" ),
      QStringLiteral( "mp3" ),
      QStringLiteral( "wav" ),
      QStringLiteral( "ogg" ),
      QStringLiteral( "opus" ),
      QStringLiteral( "flac" )
    };
    return suffixes;
  }

  // .m4a only plays once the recorder finalises it, .aac (ADTS) plays up to the last written frame,
  // so on Android we use .aac and a cut off recording is not lost. iOS cannot write ADTS.
  QMediaFormat recordingFormat()
  {
#ifdef Q_OS_ANDROID
    QMediaFormat adts( QMediaFormat::AAC );
    adts.setAudioCodec( QMediaFormat::AudioCodec::AAC );
    if ( adts.isSupported( QMediaFormat::Encode ) )
      return adts;
#endif

    QMediaFormat mpeg4( QMediaFormat::MPEG4 );
    mpeg4.setAudioCodec( QMediaFormat::AudioCodec::AAC );
    return mpeg4;
  }
}

AudioRecorderController::AudioRecorderController( QObject *parent )
  : QObject( parent )
{
  if ( QGuiApplication *app = qobject_cast<QGuiApplication *>( QCoreApplication::instance() ) )
  {
    connect( app, &QGuiApplication::applicationStateChanged, this, &AudioRecorderController::onApplicationStateChanged );
  }

  mWatchdog.setSingleShot( true );
  connect( &mWatchdog, &QTimer::timeout, this, &AudioRecorderController::onWatchdogTimeout );
}

AudioRecorderController::~AudioRecorderController()
{
  // form is closing, drop the unfinished recording
  if ( mRecorder && mState != State::Idle )
  {
    mRecorder->disconnect( this );
    mRecorder->stop();
    QFile::remove( mOutputPath );

    // the recorder may change the file name
    const QString actualPath = mRecorder->actualLocation().toLocalFile();
    if ( !actualPath.isEmpty() && actualPath != mOutputPath )
    {
      QFile::remove( actualPath );
    }
  }

  discardAllPendingAudio();
}

AttributeController *AudioRecorderController::attributeController() const
{
  return mAttributeController;
}

void AudioRecorderController::setAttributeController( AttributeController *controller )
{
  if ( mAttributeController == controller )
    return;

  if ( mAttributeController )
  {
    disconnect( mAttributeController.data(), nullptr, this, nullptr );
  }

  mAttributeController = controller;

  if ( mAttributeController )
  {
    connect( mAttributeController.data(), &AttributeController::changesCommited, this, &AudioRecorderController::onChangesCommitted );
  }
  emit attributeControllerChanged();
}

QgsProject *AudioRecorderController::project() const
{
  return mProject;
}

void AudioRecorderController::setProject( QgsProject *project )
{
  if ( mProject == project )
    return;

  mProject = project;
  emit projectChanged();
}

bool AudioRecorderController::hasActiveRecording() const
{
  return mState != State::Idle;
}

bool AudioRecorderController::isPaused() const
{
  return mState == State::Paused;
}

qint64 AudioRecorderController::duration() const
{
  return mDuration;
}

QString AudioRecorderController::activeFieldItemId() const
{
  return mActiveFieldItemId;
}

QString AudioRecorderController::activeFieldTitle() const
{
  return mActiveFieldTitle;
}

void AudioRecorderController::startRecording( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace )
{
  if ( fieldItemId.isEmpty() )
    return;

  if ( !mAttributeController )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Cannot record without an attribute controller" ) );
    emit recordingFailed( fieldItemId, tr( "Could not start the recording" ) );
    return;
  }

  if ( mState != State::Idle )
  {
    if ( mActiveFieldItemId == fieldItemId )
      return;

    if ( mState == State::Paused )
    {
      // finish the paused one first, the new one starts in finishRecording()
      mRecordingAfterPause = RecordingRequest { fieldItemId, fieldTitle, fileToReplace };
      stopRecording();
      return;
    }

    emit recordingBusy( fieldItemId );
    return;
  }

  // permission dialog is already open
  if ( mPermissionRequestPending )
    return;

  const QMicrophonePermission permission;
  switch ( qApp->checkPermission( permission ) )
  {
    case Qt::PermissionStatus::Undetermined:
      mPermissionRequestPending = true;
      qApp->requestPermission( permission, this, [this, fieldItemId, fieldTitle, fileToReplace]( const QPermission & result )
      {
        mPermissionRequestPending = false;

        if ( result.status() != Qt::PermissionStatus::Granted )
        {
          emit microphonePermissionDenied();
        }
        else if ( QGuiApplication::applicationState() == Qt::ApplicationActive )
        {
          record( fieldItemId, fieldTitle, fileToReplace );
        }
        else
        {
          // on Android the dialog still covers the app here, start once we are back in the foreground
          mRecordingAfterPermission = RecordingRequest { fieldItemId, fieldTitle, fileToReplace };
        }
      } );
      return;
    case Qt::PermissionStatus::Denied:
      emit microphonePermissionDenied();
      return;
    case Qt::PermissionStatus::Granted:
      break;
  }

  record( fieldItemId, fieldTitle, fileToReplace );
}

void AudioRecorderController::pauseRecording()
{
  if ( mState != State::Recording )
    return;

  if ( mRecorder )
  {
    mRecorder->pause();

    // not every backend can pause
    if ( mRecorder->recorderState() != QMediaRecorder::PausedState )
    {
      CoreUtils::log( LOG_CONTEXT, QStringLiteral( "The recording could not be paused" ) );
      return;
    }
  }
  setState( State::Paused );
}

void AudioRecorderController::resumeRecording()
{
  if ( mState != State::Paused )
    return;

  setState( State::Recording );

  if ( mRecorder )
  {
    mRecorder->record();
  }
}

void AudioRecorderController::stopRecording()
{
  if ( mState != State::Recording && mState != State::Paused )
    return;

  setState( State::Stopping );

  if ( mRecorder )
  {
    mRecorder->stop();
  }

  // some backends never report stopped when nothing was recorded
  if ( ( !mRecorder || mRecorder->recorderState() == QMediaRecorder::StoppedState ) && mState == State::Stopping )
  {
    finishRecording();
  }
}

void AudioRecorderController::interruptRecording( const QString &message )
{
  if ( mState != State::Recording && mState != State::Paused )
    return;

  if ( mInterruptionMessage.isEmpty() )
  {
    mInterruptionMessage = message;
  }
  mRecordingAfterPause.reset();
  stopRecording();
}

bool AudioRecorderController::recordingBlocksExternalActivity()
{
#ifdef Q_OS_ANDROID
  // another activity would suspend the app and stop the recording
  if ( mState != State::Idle )
  {
    emit recordingBusy( QString() );
    return true;
  }
#endif
  return false;
}

void AudioRecorderController::discardRecording()
{
  if ( mState == State::Idle )
    return;

  mDiscardRequested = true;
  mRecordingAfterPause.reset();

  stopRecording();
}

void AudioRecorderController::importAudio( const QString &fieldItemId, const QUrl &source )
{
  if ( !mAttributeController || fieldItemId.isEmpty() )
    return;

  // QFile can open content:// URIs on Android
  const QString sourcePath = source.isLocalFile() ? source.toLocalFile() : source.toString();
  const QString fileName = QFileInfo( sourcePath ).fileName();

  if ( !isSupportedAudioFile( fileName ) )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Unsupported audio file %1" ).arg( sourcePath ) );
    emit importFailed( fieldItemId, tr( "This audio format is not supported" ) );
    return;
  }

  if ( !QDir().mkpath( temporaryAudioDir() ) )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not create directory %1" ).arg( temporaryAudioDir() ) );
    emit importFailed( fieldItemId, tr( "Could not copy the audio file" ) );
    return;
  }

  const QString tempPath = QDir( temporaryAudioDir() ).filePath( QStringLiteral( "%1.%2" ).arg( QUuid::createUuid().toString( QUuid::WithoutBraces ), QFileInfo( fileName ).suffix().toLower() ) );

  if ( !QFile::copy( sourcePath, tempPath ) )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not copy audio file from %1 to %2" ).arg( sourcePath, tempPath ) );
    emit importFailed( fieldItemId, tr( "Could not copy the audio file" ) );
    return;
  }

  if ( !addPendingAudio( fieldItemId, tempPath, fileName ) )
  {
    QFile::remove( tempPath );
    emit importFailed( fieldItemId, tr( "Could not assign the audio file to the field" ) );
  }
}

QString AudioRecorderController::absoluteAudioPath( const QString &fieldItemId, const QString &value ) const
{
  const FormItem *item = mAttributeController ? mAttributeController->formItem( QUuid::fromString( fieldItemId ) ) : nullptr;
  if ( !item || value.isEmpty() )
    return QString();

  QString targetDir, prefix;
  resolvePaths( item->editorWidgetConfig(), targetDir, prefix );
  return InputUtils::getAbsolutePath( value, prefix );
}

QString AudioRecorderController::playbackPath( const QString &fieldItemId, const QString &absolutePath ) const
{
  const QString pending = pendingAudioPath( fieldItemId );
  return pending.isEmpty() ? absolutePath : pending;
}

bool AudioRecorderController::addPendingAudio( const QString &formItemId, const QString &tempFilePath, const QString &preferredName )
{
  if ( !mProject )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Cannot resolve the folder of the audio file without a project" ) );
    return false;
  }

  const QUuid id = QUuid::fromString( formItemId );
  const FormItem *item = mAttributeController ? mAttributeController->formItem( id ) : nullptr;
  if ( !item || item->type() != FormItem::Field )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not find the field %1 for the audio file" ).arg( formItemId ) );
    return false;
  }

  const QFileInfo tempFile( tempFilePath );
  if ( !tempFile.isFile() )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Audio file %1 does not exist" ).arg( tempFilePath ) );
    return false;
  }

  QString targetDir, prefix;
  resolvePaths( item->editorWidgetConfig(), targetDir, prefix );

  QString fileName = InputUtils::sanitizeNode( preferredName );
  if ( fileName.trimmed().isEmpty() )
  {
    fileName = QStringLiteral( "audio_%1" ).arg( QDateTime::currentDateTime().toString( QStringLiteral( "yyyyMMdd_HHmmss" ) ) );
    if ( !tempFile.suffix().isEmpty() )
      fileName += QStringLiteral( "." ) + tempFile.suffix();
  }

  const QString dst = CoreUtils::findUniquePath( InputUtils::getAbsolutePath( fileName, targetDir ) );
  const QString value = InputUtils::getRelativePath( dst, prefix );

  // e.g. relative paths with the default path outside of the project
  if ( value.isEmpty() )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not make the path of %1 relative to %2" ).arg( dst, prefix ) );
    return false;
  }

  // replaces the previous unsaved recording
  const auto existing = mPendingAudio.constFind( id );
  if ( existing != mPendingAudio.constEnd() && existing.value().second != tempFile.absoluteFilePath() )
  {
    discardPendingAudio( formItemId );
  }

  mPendingAudio.insert( id, { value, tempFile.absoluteFilePath() } );
  mAttributeController->setFormValue( id, value );
  return true;
}

QString AudioRecorderController::pendingAudioPath( const QString &formItemId ) const
{
  const QUuid id = QUuid::fromString( formItemId );
  const auto it = mPendingAudio.constFind( id );
  if ( it == mPendingAudio.constEnd() )
    return QString();

  const FormItem *item = mAttributeController ? mAttributeController->formItem( id ) : nullptr;
  if ( !item || item->rawValue().toString() != it.value().first )
    return QString();

  return it.value().second;
}

void AudioRecorderController::discardPendingAudio( const QString &formItemId )
{
  const auto it = mPendingAudio.find( QUuid::fromString( formItemId ) );
  if ( it == mPendingAudio.end() )
    return;

  InputUtils::removeFile( it.value().second );
  mPendingAudio.erase( it );
}

void AudioRecorderController::scheduleFileRemoval( const QString &absolutePath )
{
  if ( !absolutePath.isEmpty() )
  {
    mFilesToRemove.insert( absolutePath );
  }
}

bool AudioRecorderController::movePendingAudio()
{
  if ( !mAttributeController || !mProject )
    return mPendingAudio.isEmpty();

  bool allMoved = true;
  QVector<QPair<QUuid, QString>> changedValues;
  const QgsFeature feature = mAttributeController->featureLayerPair().feature();

  auto it = mPendingAudio.begin();
  while ( it != mPendingAudio.end() )
  {
    const QString currentPath = it.value().second;
    const FormItem *item = mAttributeController->formItem( it.key() );

    // removed or replaced by the user
    if ( !item || feature.attribute( item->fieldIndex() ).toString() != it.value().first )
    {
      InputUtils::removeFile( currentPath );
      it = mPendingAudio.erase( it );
      continue;
    }

    QString targetDir, prefix;
    resolvePaths( item->editorWidgetConfig(), targetDir, prefix );

    const QString fileName = QFileInfo( it.value().first ).fileName();
    QString dst = QDir::cleanPath( InputUtils::getAbsolutePath( fileName, targetDir ) );

    // already moved by a previous save that failed
    if ( dst != QDir::cleanPath( currentPath ) )
    {
      dst = CoreUtils::findUniquePath( dst );

      if ( !InputUtils::renameFile( currentPath, dst ) )
      {
        // keep it registered, so the save can be repeated
        CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not move audio file from %1 to %2" ).arg( currentPath, dst ) );
        allMoved = false;
        ++it;
        continue;
      }
    }

    const QString newValue = InputUtils::getRelativePath( dst, prefix );
    if ( newValue != it.value().first )
    {
      changedValues.append( { it.key(), newValue } );
    }

    // stays registered until commit, so discarding after a failed save still removes it
    it.value() = { newValue, dst };
    ++it;
  }

  // set after the loop, the form reacts to the new values
  for ( const QPair<QUuid, QString> &changedValue : std::as_const( changedValues ) )
  {
    mAttributeController->setFormValue( changedValue.first, changedValue.second );
  }

  return allMoved;
}

void AudioRecorderController::discardAllPendingAudio()
{
  for ( auto it = mPendingAudio.constBegin(); it != mPendingAudio.constEnd(); ++it )
  {
    InputUtils::removeFile( it.value().second );
  }
  mPendingAudio.clear();

  mFilesToRemove.clear();
}

void AudioRecorderController::onChangesCommitted()
{
  mPendingAudio.clear();

  for ( const QString &path : std::as_const( mFilesToRemove ) )
  {
    InputUtils::removeFile( path );
  }
  mFilesToRemove.clear();
}

void AudioRecorderController::resolvePaths( const QVariantMap &config, QString &targetDir, QString &prefix ) const
{
  const QString homePath = mProject ? mProject->homePath() : QString();
  const int relativeStorage = config.value( QStringLiteral( "RelativeStorage" ) ).toInt();

  const AttributeController *parentController = mAttributeController->parentController();
  const FeatureLayerPair parentPair = parentController ? parentController->featureLayerPair() : FeatureLayerPair();

  targetDir = InputUtils::resolveTargetDir( homePath, config, mAttributeController->featureLayerPair(), parentPair, mProject.data() );

  // may depend on values not filled in yet, resolved again on save
  if ( targetDir.isEmpty() )
  {
    targetDir = homePath;
  }

  prefix = InputUtils::resolvePrefixForRelativePath( relativeStorage, homePath, targetDir );
}


QVariantMap AudioRecorderController::activeFieldLocation() const
{
  if ( !mAttributeController || mActiveFieldItemId.isEmpty() )
    return QVariantMap();

  for ( int tab = 0; tab < mAttributeController->tabCount(); ++tab )
  {
    const AttributeFormProxyModel *formModel = mAttributeController->attributeFormProxyModelForTab( tab );
    if ( !formModel )
      continue;

    for ( int row = 0; row < formModel->rowCount(); ++row )
    {
      if ( formModel->data( formModel->index( row, 0 ), AttributeFormModel::FormItemId ).toString() == mActiveFieldItemId )
      {
        return { { QStringLiteral( "tab" ), tab }, { QStringLiteral( "row" ), row } };
      }
    }
  }

  return QVariantMap();
}

bool AudioRecorderController::hasMicrophone()
{
  return !QMediaDevices::audioInputs().isEmpty();
}

bool AudioRecorderController::isSupportedAudioFile( const QString &path )
{
  return supportedAudioSuffixes().contains( QFileInfo( path ).suffix().toLower() );
}

QStringList AudioRecorderController::audioNameFilters()
{
  QStringList filters;
  for ( const QString &suffix : supportedAudioSuffixes() )
  {
    filters << QStringLiteral( "*.%1" ).arg( suffix );
  }
  return filters;
}

QString AudioRecorderController::temporaryAudioDir()
{
  return QDir::temp().absoluteFilePath( QStringLiteral( "mergin-audio" ) );
}

void AudioRecorderController::removeTemporaryFiles()
{
  // e.g. the app was closed with a form open
  QDir dir( temporaryAudioDir() );
  const qsizetype leftovers = dir.entryList( QDir::Files ).count();
  if ( leftovers > 0 )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Removing %1 unsaved audio file(s) left by the previous run" ).arg( leftovers ) );
  }
  dir.removeRecursively();
}

void AudioRecorderController::onWatchdogTimeout()
{
  if ( mState == State::Recording )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "The recording duration did not advance for %1 ms, stopping" ).arg( STALLED_TIMEOUT_MS ) );
    interruptRecording( tr( "Recording stopped because the microphone was interrupted" ) );
  }
  else if ( mState == State::Stopping )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "The recorder did not report it stopped, finishing anyway" ) );
    finishRecording();
  }
}

void AudioRecorderController::onRecorderStateChanged( QMediaRecorder::RecorderState state )
{
  if ( state == QMediaRecorder::StoppedState && mState != State::Idle )
  {
    finishRecording();
  }
}

void AudioRecorderController::onRecorderError( QMediaRecorder::Error error, const QString &errorString )
{
  if ( error == QMediaRecorder::NoError )
    return;

  CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Recording error %1: %2" ).arg( static_cast<int>( error ) ).arg( errorString ) );

  if ( mState == State::Idle )
    return;

  // e.g. another app took the microphone
  if ( mInterruptionMessage.isEmpty() )
  {
    mInterruptionMessage = tr( "Recording stopped: %1" ).arg( errorString );
  }

  if ( mState == State::Recording || mState == State::Paused )
  {
    stopRecording();
  }
  else if ( mRecorder->recorderState() == QMediaRecorder::StoppedState )
  {
    finishRecording();
  }
}

void AudioRecorderController::onRecorderDurationChanged( qint64 duration )
{
  if ( mState != State::Recording )
    return;

  if ( duration != mDuration )
  {
    mWatchdog.start( STALLED_TIMEOUT_MS );
  }

  setDuration( duration );

  if ( duration >= mNextReminderMs )
  {
    // 10 min, then 30, 60, 90...
    mNextReminderMs = ( duration / REMINDER_INTERVAL_MS + 1 ) * REMINDER_INTERVAL_MS;
    emit stillRecordingReminder( duration );
  }
}

void AudioRecorderController::onApplicationStateChanged( Qt::ApplicationState state )
{
  if ( state == Qt::ApplicationActive )
  {
    // timers do not run while suspended
    if ( mWatchdog.isActive() )
    {
      mWatchdog.start();
    }

    if ( mRecordingAfterPermission )
    {
      const RecordingRequest request = *std::exchange( mRecordingAfterPermission, std::nullopt );
      record( request.fieldItemId, request.fieldTitle, request.fileToReplace );
    }
    return;
  }

  // short interruptions like the permission dialog or Control Center, keep recording
  if ( state == Qt::ApplicationInactive )
    return;

  mRecordingAfterPermission.reset();

  // no background recording for now
  interruptRecording( tr( "Recording stopped because the app went to the background" ) );
}

void AudioRecorderController::setupRecorder()
{
  mAudioInput = std::make_unique<QAudioInput>();
  mRecorder = std::make_unique<QMediaRecorder>();
  mCaptureSession = std::make_unique<QMediaCaptureSession>();

  mCaptureSession->setAudioInput( mAudioInput.get() );
  mCaptureSession->setRecorder( mRecorder.get() );

  mRecorder->setMediaFormat( recordingFormat() );
  mRecorder->setAudioChannelCount( AUDIO_CHANNEL_COUNT );
  mRecorder->setAudioSampleRate( AUDIO_SAMPLE_RATE );
  mRecorder->setAudioBitRate( AUDIO_BIT_RATE );
  mRecorder->setEncodingMode( QMediaRecorder::ConstantBitRateEncoding );

  connect( mRecorder.get(), &QMediaRecorder::recorderStateChanged, this, &AudioRecorderController::onRecorderStateChanged );
  connect( mRecorder.get(), &QMediaRecorder::errorOccurred, this, &AudioRecorderController::onRecorderError );
  connect( mRecorder.get(), &QMediaRecorder::durationChanged, this, &AudioRecorderController::onRecorderDurationChanged );
}

void AudioRecorderController::record( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace )
{
  // permission came back after another recording started
  if ( mState != State::Idle )
    return;

  if ( !hasMicrophone() )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "No audio input available" ) );
    emit recordingFailed( fieldItemId, tr( "No microphone found" ) );
    return;
  }

  if ( !QDir().mkpath( temporaryAudioDir() ) )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Could not create directory %1" ).arg( temporaryAudioDir() ) );
    emit recordingFailed( fieldItemId, tr( "Could not start the recording" ) );
    return;
  }

  if ( !mRecorder )
  {
    setupRecorder();
  }

  const QString suffix = mRecorder->mediaFormat().fileFormat() == QMediaFormat::AAC ? QStringLiteral( "aac" ) : QStringLiteral( "m4a" );
  const QString path = QDir( temporaryAudioDir() ).filePath( QStringLiteral( "%1.%2" ).arg( QUuid::createUuid().toString( QUuid::WithoutBraces ), suffix ) );

  mDiscardRequested = false;
  mNextReminderMs = FIRST_REMINDER_MS;
  mInterruptionMessage.clear();
  mFileToReplace = fileToReplace;
  setDuration( 0 );
  mOutputPath = path;
  setActiveField( fieldItemId, fieldTitle );
  // set before record(), so the players release the audio session first
  setState( State::Recording );

  // errors from record() end up in finishRecording()
  mRecorder->setOutputLocation( QUrl::fromLocalFile( path ) );
  mRecorder->record();
}

void AudioRecorderController::finishRecording()
{
  const QString fieldItemId = mActiveFieldItemId;
  const QString interruptionMessage = mInterruptionMessage;
  const QString fileToReplace = std::exchange( mFileToReplace, QString() );

  QString path = mRecorder ? mRecorder->actualLocation().toLocalFile() : QString();
  if ( path.isEmpty() )
  {
    path = mOutputPath;
  }

  enum class Result { Finished, Discarded, Failed };
  Result result = Result::Finished;

  if ( mDiscardRequested )
  {
    QFile::remove( path );
    result = Result::Discarded;
  }
  else if ( QFileInfo( path ).size() <= 0 )
  {
    CoreUtils::log( LOG_CONTEXT, QStringLiteral( "Recording produced no file at %1" ).arg( path ) );
    QFile::remove( path );
    result = Result::Failed;
  }
  else if ( !addPendingAudio( fieldItemId, path ) )
  {
    QFile::remove( path );
    result = Result::Failed;
  }
  else if ( !fileToReplace.isEmpty() )
  {
    // only a kept recording replaces the old file
    scheduleFileRemoval( fileToReplace );
  }

  // done before the signals, so the form can save right from recordingFinished()
  mDiscardRequested = false;
  mInterruptionMessage.clear();
  setActiveField( QString(), QString() );
  mOutputPath.clear();
  setState( State::Idle );

  switch ( result )
  {
    case Result::Finished:
      if ( !interruptionMessage.isEmpty() )
      {
        emit recordingInterrupted( fieldItemId, interruptionMessage );
      }
      emit recordingFinished( fieldItemId );
      break;
    case Result::Discarded:
      break;
    case Result::Failed:
      emit recordingFailed( fieldItemId, tr( "Recording failed" ) );
      break;
  }

  // another field asked to record while we were paused
  if ( mRecordingAfterPause && mState == State::Idle )
  {
    const RecordingRequest request = *std::exchange( mRecordingAfterPause, std::nullopt );
    record( request.fieldItemId, request.fieldTitle, request.fileToReplace );
  }
}

void AudioRecorderController::setState( State state )
{
  const bool wasRecording = hasActiveRecording();
  const bool wasPaused = isPaused();
  mState = state;

  switch ( state )
  {
    case State::Recording:
      mWatchdog.start( STALLED_TIMEOUT_MS );
      break;
    case State::Stopping:
      mWatchdog.start( STOP_TIMEOUT_MS );
      break;
    case State::Paused: // no sound is expected
    case State::Idle:
      mWatchdog.stop();
      break;
  }

  if ( wasPaused != isPaused() )
  {
    emit isPausedChanged();
  }

  if ( wasRecording != hasActiveRecording() )
  {
    emit hasActiveRecordingChanged();
  }
}

void AudioRecorderController::setActiveField( const QString &fieldItemId, const QString &fieldTitle )
{
  if ( mActiveFieldItemId == fieldItemId && mActiveFieldTitle == fieldTitle )
    return;

  mActiveFieldItemId = fieldItemId;
  mActiveFieldTitle = fieldTitle;
  emit activeFieldItemIdChanged();
}


void AudioRecorderController::setDuration( qint64 duration )
{
  if ( mDuration == duration )
    return;

  mDuration = duration;
  emit durationChanged();
}
