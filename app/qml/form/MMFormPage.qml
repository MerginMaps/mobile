/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQml
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import mm 1.0 as MM
import qgs 1.0 as QGS
import MMInput

import "../components" as MMComponents
import "./components" as MMFormComponents
import "../dialogs"


Page {
  id: root

  // Qt 6.9+ Page automatically adds safe area margins as padding.
  // MMPageHeader and MMToolbar already handle safe areas manually, so
  // we set them to zero to avoid double-applying the insets.
  topPadding: 0
  bottomPadding: 0
  leftPadding: 0
  rightPadding: 0

  /**
   * When feature in the form is saved.
   */
  signal saved

  /**
   * When the form is about to be closed by closeButton or deleting a feature.
   */
  signal canceled

  /**
   * Signal emitted when relation editor requests to open child feature form
   */
  signal openLinkedFeature( var linkedFeature )

  /**
   * Signal emitted when relation editor requests to create child feature and open its form
   */
  signal createLinkedFeature( var parentController, var relation )

  signal editGeometryRequested( var layerPair )

  /**
   * Active project.
   */
  property QGS.Project project

  /**
   * Controller
   */
  property MM.AttributeController controller

  implicitWidth: ApplicationWindow.window?.width ?? 0
  implicitHeight: ApplicationWindow.window?.height ?? 0

  states: [
    State {
      name: "readOnly"
    },
    State {
      name: "edit"
    },
    State {
      name: "multiEdit"
    },
    State {
      name: "add"
    }
  ]

  Keys.onReleased: function( event ) {
    if ( event.key === Qt.Key_Back || event.key === Qt.Key_Escape ) {
      root.requestClose()
      event.accepted = true;
    }
  }

  property bool layerIsReadOnly: true
  property bool layerIsSpatial: true

  background: Rectangle {
    color: __style.lightGreenColor
  }

  header: MMComponents.MMPageHeader {

    onBackClicked: root.requestClose()


    title: {
      // the recording indicator takes its place
      if ( audioRecorder.hasActiveRecording ) return ""
      if ( root.state === "add" ) return qsTr( "New feature" )
      else if ( root.state === "edit" ) return qsTr( "Edit feature" )
      else if ( root.state === "multiEdit" ) return qsTr( "Edit selected features" )
      return __inputUtils.featureTitle( root.controller.featureLayerPair, __activeProject.qgsProject )
    }

    rightItemContent: Row {

      anchors.verticalCenter: parent.verticalCenter

      spacing: __style.margin8

      MMFormComponents.MMFormRecordingIndicator {
        id: recordingIndicator

        anchors.verticalCenter: parent.verticalCenter

        visible: audioRecorder.hasActiveRecording
        duration: audioRecorder.duration
        isPaused: audioRecorder.isPaused

        onClicked: internal.showRecordingField()
        onPauseResumeClicked: {
          if ( audioRecorder.isPaused ) {
            audioRecorder.resumeRecording()
          }
          else {
            audioRecorder.pauseRecording()
          }
        }
      }

      MMComponents.MMRoundButton {

        anchors.verticalCenter: parent.verticalCenter

        visible: root.state === "add" || root.state === "edit" || root.state === "multiEdit"

        iconSource: __style.checkmarkIcon
        iconColor: controller.hasValidationErrors ? __style.grapeColor : __style.forestColor
        bgndColor: controller.hasValidationErrors ? __style.negativeColor : __style.grassColor

        onClicked: root.save()
      }
    }
  }

  ColumnLayout {
    anchors.fill: parent

    MMFormComponents.MMFormTabBar {
      id: tabBar

      Layout.topMargin: __style.margin10
      Layout.bottomMargin: __style.margin10
      Layout.alignment: Qt.AlignHCenter
      Layout.fillWidth: true
      Layout.maximumWidth: Math.min(__style.maxPageWidth, root.width)

      model: root.controller.attributeTabProxyModel

      visible: root.controller.hasTabs

      onCurrentIndexChanged: formSwipe.setCurrentIndex( tabBar.currentIndex )
    }

    SwipeView {
      id: formSwipe

      Layout.fillWidth: true
      Layout.fillHeight: true
      Layout.alignment: Qt.AlignHCenter
      Layout.maximumWidth: __style.maxPageWidth

      clip: true

      onCurrentIndexChanged: tabBar.currentIndex = formSwipe.currentIndex

      Repeater {
        id: swipeViewRepeater

        model: root.controller.attributeTabProxyModel

        Item {
          id: pageDelegate

          property int tabIndex: model.TabIndex // from the repeater
          property alias listView: formListView

          MMComponents.MMListView {
            id: formListView

            anchors {
              fill: parent
              leftMargin: __style.pageMargins
              rightMargin: __style.pageMargins
            }

            model: swipeViewRepeater.model.attributeFormProxyModel( pageDelegate.tabIndex )

            clip: true
            spacing: internal.formSpacing

            header: Rectangle {
              opacity: 1 // invisible
              height: 20 * __dp
            }

            section {
              property: "Group"
              delegate: sectionDelegate
              labelPositioning: ViewSection.InlineLabels
            }

            delegate: editorDelegate

            footer: Rectangle {
              opacity: 1 // invisible
              height: 20 * __dp
            }
          }
        }
      }
    }
  }

  footer: MMComponents.MMToolbar {

    visible: !root.layerIsReadOnly && __activeProject.projectRole !== "reader" && root.state !== "multiEdit"

    ObjectModel {
      id: readStateButtons

      MMComponents.MMToolbarButton {
        text: qsTr( "Edit feature" );

        iconSource: __style.editCircleIcon
        iconColor: __style.forestColor

        onClicked: root.state = "edit"
      }
    }

    ObjectModel {
      id: addStateButtons // edit buttons are the same

      MMComponents.MMToolbarButton {
        text: qsTr( "Delete" )
        iconSource: __style.deleteIcon
        iconColor: root.layerIsSpatial ? __style.polarColor : __style.grapeColor
        bgColor: root.layerIsSpatial ? __style.grassColor : __style.negativeColor
        onClicked: deleteDialog.open()
      }

      MMComponents.MMToolbarButton {
        id: editGeometry
        text: qsTr( "Edit geometry" )
        iconSource: __style.editIcon
        visible: root.layerIsSpatial && __activeProject.projectRole !== "reader"
        onClicked: internal.editGeometry()
      }
    }


    model: root.state === "readOnly" ? readStateButtons : addStateButtons
  }

  Component {
    id: sectionDelegate

    Rectangle {

      height: section ? childrenRect.height : 0
      width: ListView.view.width

      color: __style.lightGreenColor

      MMComponents.MMText {
        text: section
        font: __style.h3
        color: __style.forestColor

        width: parent.width
        wrapMode: Text.Wrap
        elide: Text.ElideRight

        topPadding: internal.formSpacing
        bottomPadding: internal.formSpacing

        maximumLineCount: 3
      }
    }
  }

  Component {
    id: editorDelegate

    Item {

      width: ListView.view.width
      implicitHeight: childrenRect.height

      // In future, better to filter such fields in the field proxy model instead
      visible: Type !== MM.FormItem.Invalid && Type !== MM.FormItem.Container

      Loader {
        id: formEditorsLoader

        //
        // Maybe one day we could use DelegateChooser instead of this hack-ish approach, see:
        // https://doc.qt.io/qt-6/qml-qt-labs-qmlmodels-delegatechooser.html
        //

        width: parent.width

        property var fieldValue: model.RawValue
        property bool fieldValueIsNull: model.RawValueIsNull ?? true
        property bool fieldHasMixedValues: model.HasMixedValues ?? false
        property bool fieldFormIsMultiEdit: root.state === "multiEdit"

        property var field: model.Field
        property var fieldIndex: model.FieldIndex
        property string fieldItemId: model.FormItemId
        property var fieldWidget: model.EditorWidget
        property var fieldConfig: model.EditorWidgetConfig

        property bool fieldFormIsReadOnly: root.state === "readOnly"
        property bool fieldIsEditable: AttributeEditable

        property bool fieldShouldShowTitle: model.ShowName

        property string fieldTitle: model.Name
        property string fieldErrorMessage: model.ValidationStatus === MM.FieldValidator.Error ? model.ValidationMessage : ""
        property string fieldWarningMessage: model.ValidationStatus === MM.FieldValidator.Warning ? model.ValidationMessage : ""

        property var fieldActiveProject: root.project
        property var fieldAssociatedRelation: model.Relation
        property MM.AttributeController fieldController: root.controller
        property string fieldHomePath: root.project ? root.project.homePath : "" // for photo editor
        property AudioRecorderController fieldAudioRecorder: audioRecorder // for audio editor

        property bool fieldRememberValueSupported: root.controller.rememberAttributesController.rememberValuesAllowed && root.state === "add" && model.EditorWidget !== "Hidden" && Type === MM.FormItem.Field
        property bool fieldRememberValueState: model.RememberValue ? true : false

        active: fieldWidget !== 'Hidden'

        source: {
          if ( model.EditorWidget !== undefined ) {
            return __inputUtils.getFormEditorType( model.EditorWidget, model.EditorWidgetConfig, model.Field, model.Relation, model.Name, fieldFormIsMultiEdit )
          }

          return ''
        }
      }

      Connections {
        target: formEditorsLoader.item
        ignoreUnknownSignals: true

        function onEditorValueChanged( newVal, isNull ) {
          model.AttributeValue = isNull ? undefined : newVal
        }

        function onRememberValueBoxClicked( state ) {
          model.RememberValue = state
        }

        function onCreateLinkedFeature( parentFeature, relation ) {
          let parentHasValidId = __inputUtils.isFeatureIdValid( parentFeature.feature.id )

          if ( parentHasValidId ) {
            // parent feature in this case already have valid id, so we can open new form
            internal.stopRecordingBeforeLeaving()
            root.createLinkedFeature( root.controller, relation )
          }
          else {
            // parent feature does not have a valid ID yet, we need to save it and acquire ID
            internal.saveParentAndCreateLinkedFeature( relation )
          }
        }

        function onOpenLinkedFeature( linkedFeature ) {
          internal.stopRecordingBeforeLeaving()
          root.openLinkedFeature( linkedFeature )
        }
      }

      Connections {
        target: root.controller

        // Important for value relation form editors
        function onFormRecalculated() {
          if ( formEditorsLoader.item && formEditorsLoader.item.hotReload )
          {
            formEditorsLoader.item.hotReload()
          }
        }
      }

      Connections {
        target: root
        ignoreUnknownSignals: true

        function onSaved() {
          if ( formEditorsLoader.item && typeof formEditorsLoader.item.callbackOnFormSaved === "function" ) {
            formEditorsLoader.item.callbackOnFormSaved()
          }
        }

        function onCanceled() {
          if ( formEditorsLoader.item && typeof formEditorsLoader.item.callbackOnFormCanceled === "function" ) {
            formEditorsLoader.item.callbackOnFormCanceled()
          }
        }
      }
    }
  }

  MMFormSaveChangesDialog {
    id: saveChangesDialog

    onSaveChanges: root.save()
    onDiscardChanges: root.rollbackAndClose()
  }

  MMFormDeleteFeatureDialog {
    id: deleteDialog

    onDeleteFeature: {
      internal.discardRecordings()
      root.controller.deleteFeature()
      root.canceled()
    }
  }

  MMFormEditFailedDialog {
    id: editingFailedDialog
  }

  MMMicrophonePermissionDialog {
    id: microphonePermissionDialog
  }

  // here and not in the audio editor, which gets destroyed when scrolled out of view
  AudioRecorderController {
    id: audioRecorder

    attributeController: root.controller
    project: root.project

    // continue a pending save from here and not from hasActiveRecordingChanged, a failed recording must not save
    onRecordingFinished: function( fieldItemId ) {
      internal.continueAfterRecording()
    }

    onRecordingFailed: function( fieldItemId, message ) {
      internal.clearPendingActions()
      __notificationModel.addError( message )
    }

    onImportFailed: function( fieldItemId, message ) {
      __notificationModel.addError( message )
    }

    onRecordingInterrupted: function( fieldItemId, message ) {
      __notificationModel.addWarning( message )
    }

    onRecordingBusy: function( fieldItemId ) {
      if ( audioRecorder.activeFieldTitle ) {
        __notificationModel.addWarning( qsTr( "Stop recording “%1” first" ).arg( audioRecorder.activeFieldTitle ) )
      }
      else {
        __notificationModel.addWarning( qsTr( "Stop the current recording first" ) )
      }
      recordingIndicator.nudge()
    }

    onStillRecordingReminder: function( duration ) {
      __notificationModel.addWarning(
            qsTr( "Still recording “%1” (%2 min). Tap to stop." ).arg( audioRecorder.activeFieldTitle ).arg( Math.round( duration / 60000 ) ),
            MM.NotificationType.StopAudioRecordingAction,
            internal.reminderVisibleSecs )
      recordingIndicator.nudge()
    }

    onMicrophonePermissionDenied: microphonePermissionDialog.open()
  }

  // "still recording" reminder tapped
  Connections {
    target: __notificationModel

    function onStopAudioRecordingActionClicked() {
      audioRecorder.stopRecording()
    }
  }

  Connections {
    target: Qt.inputMethod

    function onVisibleChanged() {
      Qt.inputMethod.commit()
    }
  }

  Connections {
    target: root.controller

    function onChangesCommited() {
      root.saved()
    }

    function onCommitFailed() {
      editingFailedDialog.open()
    }
  }

  function reset() {
    master.reset()
  }

  function save() {
    // save once the recording is finalised
    if ( audioRecorder.hasActiveRecording ) {
      internal.saveWhenRecordingStops = true
      audioRecorder.stopRecording()
      return
    }

    if ( controller.hasValidationErrors )
    {
      __notificationModel.addError( qsTr( 'Feature could not be saved, please check all required fields' ) )

      // In future we could navigate user to a field that contains validation error
      return
    }

    parent.focus = true

    // move recordings to the project, do not save without them
    if ( !audioRecorder.movePendingAudio() ) {
      editingFailedDialog.open()
      return
    }

    controller.save()
  }

  function requestClose() {
    // a running recording counts as an unsaved change
    if ( audioRecorder.hasActiveRecording || root.controller.hasAnyChanges ) {
      saveChangesDialog.open()
    }
    else {
      root.rollbackAndClose()
    }
  }

  function rollbackAndClose() {
    // a running recording is discarded with the other changes
    internal.discardRecordings()

    // remove feature if we are in "add" mode and it already has valid ID
    // it was saved to prefill relation reference field in child layer
    let featureId = root.controller.featureLayerPair.feature.id
    let shouldRemoveFeature = root.state === "add" && __inputUtils.isFeatureIdValid( featureId )

    if ( shouldRemoveFeature ) {
      root.controller.deleteFeature()
    }

    parent.focus = true

    // rollback all changes if the layer is still editable
    root.controller.rollback()
    root.canceled()
  }

  /**
   * This is a relay to forward private signals to internal components.
   */
  QtObject {
    id: master

    /**
     * This signal is emitted whenever the state of Flickables and TabBars should
     * be restored.
     */
    signal reset
  }

  QtObject {
    id: internal

    property real formSpacing: 20 * __dp

    // easy to miss while filling the form
    readonly property int reminderVisibleSecs: 15

    property bool saveWhenRecordingStops: false
    property bool editGeometryWhenRecordingStops: false
    property var linkedFeatureRelationWhenRecordingStops: null

    // continues the action that waited for the recording
    function continueAfterRecording() {
      if ( saveWhenRecordingStops ) {
        clearPendingActions()
        root.save()
      }
      else if ( editGeometryWhenRecordingStops ) {
        clearPendingActions()
        root.editGeometryRequested( root.controller.featureLayerPair )
      }
      else if ( linkedFeatureRelationWhenRecordingStops ) {
        const relation = linkedFeatureRelationWhenRecordingStops
        clearPendingActions()
        saveParentAndCreateLinkedFeature( relation )
      }
    }

    function clearPendingActions() {
      saveWhenRecordingStops = false
      editGeometryWhenRecordingStops = false
      linkedFeatureRelationWhenRecordingStops = null
    }

    function discardRecordings() {
      clearPendingActions()
      audioRecorder.discardRecording()
      audioRecorder.discardAllPendingAudio()
    }

    // the recording has to be finished first, so it is saved with the parent
    function saveParentAndCreateLinkedFeature( relation ) {
      if ( audioRecorder.hasActiveRecording ) {
        linkedFeatureRelationWhenRecordingStops = relation
        stopRecordingBeforeLeaving()
        return
      }

      if ( !audioRecorder.movePendingAudio() ) {
        editingFailedDialog.open()
        return
      }

      root.controller.acquireId()
      root.createLinkedFeature( root.controller, relation )
    }

    // stop the recording first, so its file is in the feature we get back after editing
    function editGeometry() {
      if ( audioRecorder.hasActiveRecording ) {
        editGeometryWhenRecordingStops = true
        stopRecordingBeforeLeaving()
        return
      }

      root.editGeometryRequested( root.controller.featureLayerPair )
    }

    function showRecordingField() {
      const location = audioRecorder.activeFieldLocation()

      for ( let i = 0; i < swipeViewRepeater.count; i++ ) {
        const page = swipeViewRepeater.itemAt( i )

        if ( page.tabIndex === location.tab ) {
          tabBar.currentIndex = i
          page.listView.positionViewAtIndex( location.row, ListView.Center )
          return
        }
      }

      // field is not in the form, e.g. hidden by its visibility expression
      if ( audioRecorder.hasActiveRecording ) {
        __notificationModel.addWarning( qsTr( "The field being recorded is hidden at the moment" ) )
      }
    }

    // the header indicator is the only sign of a recording, so do not keep recording behind another form
    function stopRecordingBeforeLeaving() {
      audioRecorder.interruptRecording( qsTr( "Recording stopped because you left the form" ) )
    }
  }
}
