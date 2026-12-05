/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick
import QtQuick.Dialogs

import mm 1.0 as MM
import MMInput

import "../../dialogs"

/*
 * Audio form editor (external resource with the Audio document viewer) for QGIS Attribute Form.
 * Requires various global properties set to function, see featureform Loader section.
 * These properties are injected here via 'fieldXYZ' properties and captured with underscore `_`.
 *
 * Should be used only within feature form. See MMFormAudioViewer.
 *
 * Recording and temporary files are handled by AudioRecorderController in the form page,
 * as this editor gets destroyed when scrolled out of view.
 *
 * Paths are stored the same way as for photos, see MMFormPhotoEditor.
 */

MMFormAudioViewer {
  id: root

  property var _fieldValue: parent.fieldValue
  property string _fieldItemId: parent.fieldItemId
  property bool _fieldValueIsNull: parent.fieldValueIsNull

  property MM.AttributeController _fieldController: parent.fieldController
  property AudioRecorderController _fieldAudioRecorder: parent.fieldAudioRecorder

  property bool _fieldShouldShowTitle: parent.fieldShouldShowTitle
  property bool _fieldFormIsReadOnly: parent.fieldFormIsReadOnly
  property bool _fieldIsEditable: parent.fieldIsEditable

  property string _fieldTitle: parent.fieldTitle
  property string _fieldErrorMessage: parent.fieldErrorMessage
  property string _fieldWarningMessage: parent.fieldWarningMessage

  property bool _fieldRememberValueSupported: parent.fieldRememberValueSupported
  property bool _fieldRememberValueState: parent.fieldRememberValueState

  signal editorValueChanged( var newValue, bool isNull )
  signal rememberValueBoxClicked( bool state )

  title: _fieldShouldShowTitle ? _fieldTitle : ""

  warningMsg: audioState === "notAvailable" ? qsTr( "Audio file is missing." ) : _fieldWarningMessage
  errorMsg: _fieldErrorMessage

  readOnly: _fieldFormIsReadOnly || !_fieldIsEditable
  shouldShowValidation: !_fieldFormIsReadOnly

  // copied for the next feature, same as photos
  hasCheckbox: _fieldRememberValueSupported
  checkboxChecked: _fieldRememberValueState

  // a missing microphone is reported when recording starts
  hasRecordCapability: !!root._fieldAudioRecorder

  hasActiveRecording: ( root._fieldAudioRecorder?.hasActiveRecording ?? false ) && root._fieldAudioRecorder.activeFieldItemId === root._fieldItemId
  isPaused: hasActiveRecording && root._fieldAudioRecorder.isPaused
  recordingDuration: hasActiveRecording ? root._fieldAudioRecorder.duration : 0

  // players must leave the audio session to the recorder
  playbackEnabled: !( root._fieldAudioRecorder?.hasActiveRecording ?? false )

  on_FieldValueChanged: internal.setAudioSource()
  on_FieldValueIsNullChanged: internal.setAudioSource()

  onRecordClicked: internal.startRecording()
  onChooseFromDeviceClicked: internal.chooseFromDevice()
  onPauseRecordingClicked: root._fieldAudioRecorder.pauseRecording()
  onResumeRecordingClicked: root._fieldAudioRecorder.resumeRecording()
  onStopRecordingClicked: root._fieldAudioRecorder.stopRecording()
  onRerecordClicked: {
    // a paused recording does not block, it is finished when the new one starts
    const anotherFieldRecords = ( root._fieldAudioRecorder?.hasActiveRecording ?? false ) && !root._fieldAudioRecorder.isPaused
    if ( anotherFieldRecords ) {
      internal.startRecording()
    }
    else {
      replaceDialog.open()
    }
  }
  onTrashClicked: internal.removeAudio()

  onCheckboxCheckedChanged: {
    root.rememberValueBoxClicked( checkboxChecked )
  }

  Component.onCompleted: internal.setAudioSource()

  FileDialog {
    id: audioPicker

    title: qsTr( "Choose audio" )

    nameFilters: [ qsTr( "Audio files (%1)" ).arg( root._fieldAudioRecorder ? root._fieldAudioRecorder.audioNameFilters().join( " " ) : "" ) ]

    onAccepted: internal.audioChosen( selectedFile )
  }

  MMRemoveAudioDialog {
    id: removeDialog

    offerUnlinkOption: !root._fieldController.isNewFeature && !internal.isPending

    onDeleteAudio: {
      const wasPending = internal.isPending
      const path = removeDialog.audioPath

      // reset first, so the player releases the file
      resetValueAndClose()

      if ( wasPending ) {
        root._fieldAudioRecorder.discardPendingAudio( root._fieldItemId )
      }
      else {
        root._fieldAudioRecorder.scheduleFileRemoval( path )
      }
    }

    onUnlinkAudio: resetValueAndClose()

    function resetValueAndClose() {
      root.editorValueChanged( "", true )
      audioPath = ""
      close()
    }
  }

  MMReplaceAudioDialog {
    id: replaceDialog

    // the recorder removes the old file, this editor may not exist by then
    onReplaceAudio: internal.startRecording( internal.isPending ? "" : internal.absolutePath )
  }

  // re-recording keeps the same value, so refresh the source when a recording finishes
  Connections {
    target: root._fieldAudioRecorder

    function onRecordingFinished( fieldItemId ) {
      if ( fieldItemId === root._fieldItemId ) {
        internal.setAudioSource()
      }
    }
  }

  QtObject {
    id: internal

    property string absolutePath // in the project, once saved
    property bool isPending: false // still in the temporary folder

    function setAudioSource() {
      if ( !root._fieldValue || root._fieldValueIsNull ) {
        root.audioState = "notSet"
        root.audioUrl = ""
        root.fileName = ""
        absolutePath = ""
        isPending = false
        return
      }

      absolutePath = root._fieldAudioRecorder ? root._fieldAudioRecorder.absoluteAudioPath( root._fieldItemId, root._fieldValue ) : ""
      root.fileName = __inputUtils.getFileName( root._fieldValue )

      const playbackPath = root._fieldAudioRecorder ? root._fieldAudioRecorder.playbackPath( root._fieldItemId, absolutePath ) : absolutePath
      isPending = playbackPath !== absolutePath

      if ( __inputUtils.fileExists( playbackPath ) ) {
        root.audioState = "valid"
        root.audioUrl = __inputUtils.localFileToUrl( playbackPath )
      }
      else if ( __inputUtils.isValidUrl( absolutePath ) ) {
        root.audioState = "valid"
        root.audioUrl = absolutePath
      }
      else {
        root.audioState = "notAvailable"
        root.audioUrl = ""
      }
    }

    // fileToReplace: current file when re-recording
    function startRecording( fileToReplace = "" ) {
      root.forceActiveFocus()

      if ( !root._fieldAudioRecorder ) {
        return
      }

      root._fieldAudioRecorder.startRecording( root._fieldItemId, root._fieldTitle, fileToReplace )
    }

    function chooseFromDevice() {
      root.forceActiveFocus()

      // the file picker would stop the recording on Android
      if ( root._fieldAudioRecorder?.recordingBlocksExternalActivity() ) {
        return
      }
      audioPicker.open()
    }

    function audioChosen( fileUrl ) {
      root._fieldAudioRecorder.importAudio( root._fieldItemId, fileUrl )

      // the value stays the same when the same file is picked again, but the temporary copy is new
      setAudioSource()
    }

    function removeAudio() {
      root.forceActiveFocus()

      if ( isPending || __inputUtils.fileExists( absolutePath ) ) {
        removeDialog.audioPath = absolutePath
        removeDialog.open()
      }
      else {
        root.editorValueChanged( "", true )
      }
    }
  }
}
