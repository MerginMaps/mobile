/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef AUDIORECORDERCONTROLLER_H
#define AUDIORECORDERCONTROLLER_H

#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QMediaRecorder>
#include <QTimer>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QUuid>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <optional>

#include "attributecontroller.h"
#include "qgsproject.h"

class QAudioInput;
class QMediaCaptureSession;

/**
 * Records audio for the audio fields of a feature form.
 *
 * Lives in the form page and not in the field editor, because editors are destroyed
 * when scrolled out of view and the recording has to keep going.
 *
 * Recordings stay in a temporary folder until the feature is saved, then movePendingAudio()
 * moves them to the project. One recording at a time, only while the app is in the foreground.
 */
class AudioRecorderController : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY( AttributeController *attributeController READ attributeController WRITE setAttributeController NOTIFY attributeControllerChanged )
    Q_PROPERTY( QgsProject *project READ project WRITE setProject NOTIFY projectChanged )
    Q_PROPERTY( bool hasActiveRecording READ hasActiveRecording NOTIFY hasActiveRecordingChanged ) // recording or paused
    Q_PROPERTY( bool isPaused READ isPaused NOTIFY isPausedChanged )
    Q_PROPERTY( qint64 duration READ duration NOTIFY durationChanged ) // milliseconds
    Q_PROPERTY( QString activeFieldItemId READ activeFieldItemId NOTIFY activeFieldItemIdChanged )
    Q_PROPERTY( QString activeFieldTitle READ activeFieldTitle NOTIFY activeFieldItemIdChanged ) // for messages

  public:
    // no length limit, we only remind the user in case the recording was forgotten
    static constexpr qint64 FIRST_REMINDER_MS = 10 * 60 * 1000;
    static constexpr qint64 REMINDER_INTERVAL_MS = 30 * 60 * 1000;

    explicit AudioRecorderController( QObject *parent = nullptr );
    ~AudioRecorderController() override;

    AttributeController *attributeController() const;
    void setAttributeController( AttributeController *controller );

    QgsProject *project() const;
    void setProject( QgsProject *project );

    bool hasActiveRecording() const;
    bool isPaused() const;
    qint64 duration() const;
    QString activeFieldItemId() const;
    QString activeFieldTitle() const;

    /**
     * Starts recording for the field, asks for the microphone permission if needed.
     * Emits recordingBusy() if another field is recording. A paused recording is finished and kept first.
     * \param fileToReplace current file when re-recording, removed on save if the new recording is kept
     */
    Q_INVOKABLE void startRecording( const QString &fieldItemId, const QString &fieldTitle = QString(), const QString &fileToReplace = QString() );

    Q_INVOKABLE void pauseRecording();
    Q_INVOKABLE void resumeRecording();

    //! Stops and keeps the file
    Q_INVOKABLE void stopRecording();

    //! Stops and removes the file
    Q_INVOKABLE void discardRecording();

    //! Stops and keeps the file, the message is passed to recordingInterrupted()
    Q_INVOKABLE void interruptRecording( const QString &message );

    /**
     * Call before opening the camera, gallery or file picker. On Android they suspend the app and that
     * would stop the recording, so while recording this returns true and emits recordingBusy().
     */
    Q_INVOKABLE bool recordingBlocksExternalActivity();

    //! Copies a file picked from the device to the temporary folder and assigns it to the field, emits importFailed() if it cannot
    Q_INVOKABLE void importAudio( const QString &fieldItemId, const QUrl &source );

    /**
     * Registers a temporary audio file for the field and sets the field value to its final path.
     * \param preferredName file name in the target folder, timestamp based if empty
     */
    bool addPendingAudio( const QString &formItemId, const QString &tempFilePath, const QString &preferredName = QString() );

    QString pendingAudioPath( const QString &formItemId ) const;

    Q_INVOKABLE void discardPendingAudio( const QString &formItemId );

    //! Removes the file once the feature is saved
    Q_INVOKABLE void scheduleFileRemoval( const QString &absolutePath );

    /**
     * Moves the pending files to their field folders, call right before saving the feature.
     * Returns false if a file could not be moved, the feature should not be saved then.
     */
    Q_INVOKABLE bool movePendingAudio();

    //! Call when the changes are discarded
    Q_INVOKABLE void discardAllPendingAudio();

    //! Returns "tab" and "row" of the recording field, empty if the field is not in the form (e.g. hidden)
    Q_INVOKABLE QVariantMap activeFieldLocation() const;

    //! Returns where the field's value points to in the project, resolved the same way as when saving
    Q_INVOKABLE QString absoluteAudioPath( const QString &fieldItemId, const QString &value ) const;

    //! Temporary file of an unsaved recording, otherwise absolutePath
    Q_INVOKABLE QString playbackPath( const QString &fieldItemId, const QString &absolutePath ) const;

    static bool hasMicrophone();

    static bool isSupportedAudioFile( const QString &path );

    // for the file picker
    Q_INVOKABLE static QStringList audioNameFilters();

    //! Recordings and imported files stay here until the feature is saved
    static QString temporaryAudioDir();

    //! Removes files left over from the last run, called on start
    static void removeTemporaryFiles();

  signals:
    void attributeControllerChanged();
    void projectChanged();
    void hasActiveRecordingChanged();
    void isPausedChanged();
    void durationChanged();
    void activeFieldItemIdChanged();

    //! Another field is already recording
    void recordingBusy( const QString &fieldItemId );

    // a recording ends with either recordingFinished() or recordingFailed(),
    // emitted once hasActiveRecording is false, so the form can save or close from them
    void recordingFinished( const QString &fieldItemId );
    void recordingFailed( const QString &fieldItemId, const QString &message );
    //! Stopped by the app (background, interruption), the file is kept
    void recordingInterrupted( const QString &fieldItemId, const QString &message );
    void importFailed( const QString &fieldItemId, const QString &message );
    //! At 10 min, then every 30 min
    void stillRecordingReminder( qint64 duration );
    void microphonePermissionDenied();

  private slots:
    void onRecorderStateChanged( QMediaRecorder::RecorderState state );
    void onRecorderError( QMediaRecorder::Error error, const QString &errorString );
    void onRecorderDurationChanged( qint64 duration );
    void onApplicationStateChanged( Qt::ApplicationState state );
    void onWatchdogTimeout();
    void onChangesCommitted();

  private:
    // no progress for this long means a call or another app took the microphone
    static constexpr int STALLED_TIMEOUT_MS = 8000;
    // the recorder should report it stopped long before this
    static constexpr int STOP_TIMEOUT_MS = 10000;

    //! recording that waits before it can start
    struct RecordingRequest
    {
      QString fieldItemId;
      QString fieldTitle;
      QString fileToReplace;
    };

    enum class State
    {
      Idle,
      Recording,
      Paused,
      Stopping
    };

    void setupRecorder();
    void record( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace );
    void finishRecording();
    void setState( State state );
    void setActiveField( const QString &fieldItemId, const QString &fieldTitle );
    void setDuration( qint64 duration );
    //! Folder of the field's files and the prefix its values are relative to
    void resolvePaths( const QVariantMap &config, QString &targetDir, QString &prefix ) const;

    QPointer<AttributeController> mAttributeController; // not owned
    QPointer<QgsProject> mProject; // not owned

    // created on first use, so forms without audio fields do not touch the audio device
    std::unique_ptr<QAudioInput> mAudioInput;
    std::unique_ptr<QMediaRecorder> mRecorder;
    std::unique_ptr<QMediaCaptureSession> mCaptureSession;

    State mState = State::Idle;
    QString mActiveFieldItemId;
    QString mActiveFieldTitle;
    QString mOutputPath;
    qint64 mDuration = 0;
    bool mDiscardRequested = false;
    qint64 mNextReminderMs = FIRST_REMINDER_MS;
    QString mInterruptionMessage;
    QString mFileToReplace;

    // permission granted, waiting for the app to be back in the foreground
    std::optional<RecordingRequest> mRecordingAfterPermission;
    bool mPermissionRequestPending = false;

    // starts once the paused recording is finished
    std::optional<RecordingRequest> mRecordingAfterPause;

    // not committed yet, per form item: field value and absolute path
    // (in the temporary folder, or already in the project if the save failed after moving it)
    QHash<QUuid, QPair<QString, QString>> mPendingAudio;
    // removed by the user, deleted once the feature is saved
    QSet<QString> mFilesToRemove;

    // stops a stuck recording
    QTimer mWatchdog;

    friend class TestAudioRecorder;
};

#endif // AUDIORECORDERCONTROLLER_H
