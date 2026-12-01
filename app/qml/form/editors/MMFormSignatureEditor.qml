/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick

import mm 1.0 as MM
import MMInput

import "../../dialogs"
import "../components" as MMFormComponents

/*
 * Signature form editor (external resource) for QGIS Attribute Form, see InputUtils::isSignatureField().
 * Requires various global properties set to function, see featureform Loader section.
 * These properties are injected here via 'fieldXYZ' properties and captured with underscore `_`.
 *
 * A signature is photo sketching on a blank image created in the temp folder, saveSketches() moves it to its final
 * path when the form is saved. A signature can only be deleted, not redrawn. See MMFormPhotoViewer and MMFormPhotoEditor.
 */

MMFormPhotoViewer {
  id: root

  property var _fieldValue: parent.fieldValue
  property var _fieldConfig: parent.fieldConfig
  property bool _fieldValueIsNull: parent.fieldValueIsNull

  property string _fieldHomePath: parent.fieldHomePath
  property var _fieldActiveProject: parent.fieldActiveProject
  property MM.AttributeController _fieldController: parent.fieldController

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

  warningMsg: photoState === "notAvailable" ? qsTr( "Signature is missing." ) : _fieldWarningMessage
  errorMsg: _fieldErrorMessage

  readOnly: _fieldFormIsReadOnly || !_fieldIsEditable
  shouldShowValidation: !_fieldFormIsReadOnly

  canEditPhoto: _fieldIsEditable && __activeProject.projectRole !== "reader"

  hasCheckbox: _fieldRememberValueSupported
  checkboxChecked: _fieldRememberValueState

  signatureMode: true
  signatureDialogOpen: signatureDialogLoader.active
  signatureUsername: internal.signatureUsername
  signatureDateTime: internal.signatureDateTime

  photoUrl: internal.resolvedImageSource

  on_FieldValueChanged: internal.setImageSource()
  on_FieldValueIsNullChanged: internal.setImageSource()

  onSignNowClicked: internal.signNow()
  onTrashClicked: internal.removeSignature( __inputUtils.getAbsolutePath( root._fieldValue, internal.prefixToRelativePath ) )

  onCheckboxCheckedChanged: {
    root.rememberValueBoxClicked( checkboxChecked )
  }

  MMRemovePhotoDialog {
    id: signatureDeleteDialog

    property string signaturePath

    offerUnlinkOption: false
    signatureMode: true

    onDeleteImage: {
      // schedule the signature for deletion, an unsaved one is only in the temp folder and is removed below
      if ( __inputUtils.fileExists( signatureDeleteDialog.signaturePath ) ) {
        internal.signatureSourceToDelete = signatureDeleteDialog.signaturePath
      }
      signatureSketchingController.removeBackupSketches()
      signatureSketchingController.clear()
      root.editorValueChanged( "", true )

      errorMsg = ""
      signaturePath = ""
      close()
    }
  }

  PhotoSketchingController {
    id: signatureSketchingController

    // the blank image while signing
    photoSource: internal.signatureTempUrl ? internal.signatureTempUrl : root.photoUrl
    projectName: root._fieldActiveProject.homePath
  }

  Connections {
    target: signatureSketchingController

    function onTempPhotoSourceChanged( newPath ) {
      if ( internal.isSigning ) {
        internal.confirmSignature( newPath )
      }
    }

    function onSketchesSavingError() {
      __notificationModel.addError( qsTr( "Signature could not be saved, please contact support." ) )
    }
  }

  Loader {
    id: signatureDialogLoader

    active: false
    sourceComponent: signatureDialogComponent
  }

  Component {
    id: signatureDialogComponent

    MMFormComponents.MMFormSignatureSketchingPageDialog {
      photoUrl: internal.canvasCreated ? internal.signatureTempUrl : ""
      controller: signatureSketchingController

      onClosed: signatureDialogLoader.active = false
      onRejected: internal.discardPendingSignature()
      onBlankCanvasRequested: function( width, height ) {
        internal.createCanvas( width, height )
      }

      Component.onCompleted: open()
    }
  }

  QtObject {
    id: internal

    /**
     * 0 - Relative path disabled
     * 1 - Relative path to project
     * 2 - Relative path to defaultRoot defined in the config - Default path field in the widget configuration form
     */
    property int relativeStorageMode: root._fieldConfig["RelativeStorage"]

    property string targetDir: __inputUtils.resolveTargetDir(
                                 root._fieldHomePath,
                                 root._fieldConfig,
                                 root._fieldController.featureLayerPair,
                                 root._fieldController.parentController?.featureLayerPair ?? __inputUtils.createFeatureLayerPair(),
                                 root._fieldActiveProject
                                 )

    property string prefixToRelativePath: __inputUtils.resolvePrefixForRelativePath(
                                            relativeStorageMode,
                                            root._fieldHomePath,
                                            targetDir
                                            )

    property string resolvedImageSource

    property string signatureSourceToDelete // used to postpone signature deletion to when the form is saved

    readonly property string fileNamePrefix: "signature-"
    readonly property string fileNameTimestampFormat: "yyyyMMdd_HHmmsszzz"

    // parsed from the file name, see signNow()
    property string signatureUsername
    property date signatureDateTime

    property bool isSigning // signature is being drawn
    property bool canvasCreated // the blank image exists
    property string signatureFinalPath // where the signature is moved on form save
    property string signatureTempPath // the blank image the signature is drawn on
    property string signatureTempUrl

    /**
     * A new signature stays in the temp folder until the form is saved, so it is looked up there too.
     */
    function resolveExistingPath( absolutePath ) {
      if ( __inputUtils.fileExists( absolutePath ) ) {
        return absolutePath
      }

      const tempPath = signatureSketchingController.tempSketchPath( root._fieldActiveProject.homePath, __inputUtils.getFileName( absolutePath ) )
      return __inputUtils.fileExists( tempPath ) ? tempPath : ""
    }

    function setImageSource() {
      setSignatureInfo()

      if ( !root._fieldValue || root._fieldValueIsNull ) {
        root.photoState = "notSet"
        resolvedImageSource = ""
        return
      }

      const absolutePath = __inputUtils.getAbsolutePath( root._fieldValue, internal.prefixToRelativePath )
      const existingPath = resolveExistingPath( absolutePath )

      if ( existingPath ) {
        root.photoState = "valid"
        resolvedImageSource = __inputUtils.localFileToUrl( existingPath )
      }
      else {
        __inputUtils.log( "Sign feature", "Signature file not found: " + absolutePath )
        root.photoState = "notAvailable"
        resolvedImageSource = ""
      }
    }

    /**
     * Reads who signed and when from the file name "signature-<username>-<timestamp>.png", the username can contain "-".
     * Nothing is shown for a file named differently.
     */
    function setSignatureInfo() {
      signatureUsername = ""

      const fileName = root._fieldValue && !root._fieldValueIsNull ? __inputUtils.getFileName( root._fieldValue ) : ""
      if ( !fileName.startsWith( fileNamePrefix ) )
        return

      // username and the yyyyMMdd_HHmmsszzz timestamp
      const match = /^(.+)-(\d{4})(\d{2})(\d{2})_(\d{2})(\d{2})(\d{2})\d{3}\.png$/.exec( fileName.slice( fileNamePrefix.length ) )
      if ( !match ) {
        __inputUtils.log( "Sign feature", "Signature file name not recognized: " + fileName )
        return
      }

      signatureDateTime = new Date( match[2], match[3] - 1, match[4], match[5], match[6], match[7] )
      signatureUsername = match[1]
    }

    /**
     * Called when "Sign now" is clicked. Opens the sketching dialog for a new signature.
     */
    function signNow() {
      forceActiveFocus()
      discardPendingSignature()
      updateTargetDir()
      if ( !__inputUtils.createDirectory( targetDir ) )
      {
        __inputUtils.log( "Sign feature", "Could not create directory " + targetDir );
        __notificationModel.addError( qsTr( "Could not create directory %1." ).arg( targetDir ) )
        return
      }

      const username = __merginApi.userInfo?.username || "unknown"
      const timestamp = Qt.formatDateTime( new Date(), fileNameTimestampFormat )
      const filename = fileNamePrefix + username + "-" + timestamp + ".png"

      signatureFinalPath = __inputUtils.getAbsolutePath( filename, targetDir )
      signatureTempPath = signatureSketchingController.tempSketchPath( root._fieldActiveProject.homePath, filename )
      signatureTempUrl = __inputUtils.localFileToUrl( signatureTempPath )
      isSigning = true

      signatureSketchingController.clear()
      signatureSketchingController.activeColor = __style.photoSketchingBlackColor
      // before the blank image exists, it would be reported as a saved signature otherwise
      signatureSketchingController.prepareController()

      signatureDialogLoader.active = true
    }

    /**
     * Called when the sketching dialog knows the canvas size. Creates the blank image the signature is drawn on,
     * or recreates it in the new size after rotating while nothing is drawn.
     */
    function createCanvas( width, height ) {
      // the dialog is closing
      if ( !isSigning )
        return

      const hadCanvas = canvasCreated
      // changes the url, so the image is reloaded
      canvasCreated = false

      if ( ImageUtils.createBlankImage( signatureTempPath, width, height ) ) {
        canvasCreated = true
        return
      }

      // the previous canvas is kept
      if ( hadCanvas ) {
        canvasCreated = true
        return
      }

      __notificationModel.addError( qsTr( "Signature could not be saved, please contact support." ) )
      signatureDialogLoader.item?.reject()
    }

    /**
     * Called when the drawn signature is saved. Crops it, stamps the metadata and sets the field value.
     */
    function confirmSignature( signaturePath ) {
      // on failure the signature is kept as it is, cropping saves a new image so the metadata is written after it
      ImageUtils.cropToContent( signaturePath )
      if ( PositionKit.hasPosition ) {
        ImageUtils.writeGpsAndTimestamp( signaturePath, new Date(), PositionKit.latitude, PositionKit.longitude, PositionKit.altitude )
      }
      else {
        ImageUtils.writeGpsAndTimestamp( signaturePath, new Date() )
      }

      const newValue = __inputUtils.getRelativePath( signatureFinalPath, prefixToRelativePath )
      resetSigning()
      root.editorValueChanged( newValue, newValue === "" || newValue === null )
    }

    /**
     * Resets the state of a canceled sign session, nothing is saved until the signature is confirmed.
     */
    function discardPendingSignature() {
      if ( canvasCreated ) {
        __inputUtils.removeFile( signatureTempPath )
      }

      resetSigning()
    }

    /**
     * Ends the sign session, after the signature is confirmed or canceled.
     */
    function resetSigning() {
      isSigning = false
      canvasCreated = false
      signatureFinalPath = ""
      signatureTempPath = ""
      signatureTempUrl = ""
    }

    /**
     * Called to remove a signature. A confirmation dialog is shown first if the signature exists.
     */
    function removeSignature( path ) {
      forceActiveFocus()
      if ( resolveExistingPath( path ) ) {
        signatureDeleteDialog.signaturePath = path
        signatureDeleteDialog.open()
      }
      else {
        root.editorValueChanged( "", true )
      }
    }

    /**
     * Function updates the targetDir property with a new value. Necessary when the signature field uses QGIS expression,
     * which references another field in the same form, to save signatures in certain directory.
     */
    function updateTargetDir() {
      targetDir = __inputUtils.resolveTargetDir( root._fieldHomePath, root._fieldConfig, root._fieldController.featureLayerPair, root._fieldController.parentController?.featureLayerPair ?? __inputUtils.createFeatureLayerPair(), root._fieldActiveProject )
    }
  }

  function callbackOnFormSaved() {
    if ( internal.signatureSourceToDelete ) {
      if ( !__inputUtils.removeFile( internal.signatureSourceToDelete ) ) {
        __inputUtils.log( "Sign feature", "Could not remove deleted signature " + internal.signatureSourceToDelete )
      }
      internal.signatureSourceToDelete = ""
    }
  }

  function callbackOnFormCanceled() {
    internal.signatureSourceToDelete = ""
  }
}
