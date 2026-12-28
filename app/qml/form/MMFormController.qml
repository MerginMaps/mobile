/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick
import QtQuick.Controls

import "../components" as MMComponents
import "../dialogs"

import mm 1.0 as MM
import MMInput

// Wraps preview panel and feature form
Item {
  id: root

  property var project
  property var featureLayerPair
  property alias restoringDraft: attributeController.restoringDraft

  // child features in relations need to have these set in order to prefill their foreign keys
  property var linkedRelation
  property var parentController

  // intermediate store for properties that will be assigned to linked feature when it is created.
  // these properties are set only while future linked feature is being digitized
  property var relationToApply
  property var controllerToApply

  property alias formState: featureForm.state // add, edit, readOnly or multiEdit
  property alias panelState: statesManager.state

  property bool layerIsReadOnly: featureLayerPair?.layer?.readOnly ?? false
  property bool layerIsSpatial: featureLayerPair ? __inputUtils.isSpatialLayer( featureLayerPair.layer ) : false

  property real previewPanelHeight: previewPanel.implicitHeight

  signal closed()
  signal saveRequested()
  signal editGeometry( var pair )
  signal resumeDraft()
  signal openLinkedFeature( var linkedFeature )
  signal createLinkedFeature( var targetLayer, var parentPair )
  signal multiSelectFeature( var feature )
  signal stakeoutFeature( var feature )
  signal previewPanelChanged()

  function openDrawer() {
    root.panelState = "form"
  }

  function closeDrawer() {
    drawer.close()
  }

  Drawer {
    id: drawer

    // Qt 6.9+ Popup/Drawer automatically applies safe area margins as padding.
    // MMFormPage and MMPreviewDrawer already handle safe areas manually.
    topPadding: 0
    bottomPadding: 0
    leftPadding: 0
    rightPadding: 0

    StateGroup {
      id: statesManager

      state: root.panelState
      states: [
        State {
          name: "preview"
          PropertyChanges { target: drawer; height: previewPanel.implicitHeight }
          PropertyChanges { target: drawer; interactive: true }
          PropertyChanges { target: featureForm; visible: false }
          PropertyChanges { target: previewPanel; visible: true }
        },
        State {
          name: "form"
          PropertyChanges { target: drawer; height: root.height }
          PropertyChanges { target: drawer; interactive: false }
          PropertyChanges { target: featureForm; visible: true }
          PropertyChanges { target: previewPanel; visible: false }
          StateChangeScript {
            script: {
              featureForm.forceActiveFocus()
              __activeProject.autosyncController?.setIsSyncPaused(true)
            }
          }
        },
        State {
          name: "closed"
        },
        State {
          // state used to hide form when using map (editing geometry / adding linked features).
          // form is still instantiated and will be visible when map editing is finished
          name: "hidden"
        }
      ]

      onStateChanged: {
        switch( state ) {
          case "form":
          case "preview":
            drawer.open();
            break;
          case "closed":
            root.closed();
            break;
        }
      }
    }

    // this animation handles the transition from preview to form and different preview sizes
    Behavior on height {
      PropertyAnimation { properties: "height"; easing.type: Easing.InOutQuad }
    }

    background: Rectangle { // rounded drawer
      color: __style.polarColor
      radius: 20 * __dp

      layer.enabled: true
      layer.effect: MMComponents.MMShadow {}

      Rectangle {
        color: __style.polarColor
        width: parent.width
        height: parent.height
        y: parent.height / 2
      }
    }

    width: parent.width

    modal: false
    dragMargin: 0 // prevents opening the drawer by dragging.

    edge: Qt.BottomEdge
    closePolicy: Popup.CloseOnEscape // prevents the drawer closing while moving canvas

    onClosed: {
      if ( statesManager.state !== "hidden" )
        statesManager.state = "closed"
    }

    MMPreviewDrawer {
      id: previewPanel

      layerIsReadOnly: root.layerIsReadOnly
      controller: MM.AttributePreviewController { project: root.project; featureLayerPair: root.featureLayerPair }

      width: root.width

      onSelectMoreClicked: function( feature ) {
        root.multiSelectFeature( feature )
      }

      onStakeoutClicked: function( feature ) {
        root.stakeoutFeature( feature )
      }

      onContentClicked: root.panelState = "form"

      onOpenFormClicked: root.panelState = "form"

      // an arrow function handler is never called for this signal, keep the block
      onEditClicked: {
        internal.requestEdit()
      }

      onCloseClicked: drawer.close()

      onDoneLoading: {
        if ( root.panelState === "preview" )
          root.previewPanelChanged()
      }
    }

    MMFormPage {
      id: featureForm

      anchors.fill: parent

      project: root.project

      controller: MM.AttributeController {
        id: attributeController

        variablesManager: __variablesManager
        draftController: __activeProject.featureDraftController

        rememberAttributesController: MM.RememberAttributesController {
          rememberValuesAllowed: AppSettings.reuseLastEnteredValues
          activeProjectId: __activeProject.localProject.id()
        }
        // NOTE: order matters, we want to init variables manager and restoringDraft
        // before assigning FeatureLayerPair, as VariablesManager is required
        // for correct expression evaluation
        featureLayerPair: root.featureLayerPair
      }

      layerIsReadOnly: root.layerIsReadOnly
      layerIsSpatial: root.layerIsSpatial

      onSaved: {
        if ( featureForm.controller.rememberedValuesApplied() )
          UsageReportController.trackFeature( "reuse_last_value" )
        if ( featureForm.state === "multiEdit" )
          UsageReportController.trackFeature( "bulk_editing" )
        root.saveRequested()
        drawer.close()
      }
      onCanceled: drawer.close()

      // an arrow function handler is never called for this signal, keep the block
      onEditRequested: {
        internal.requestEdit()
      }

      onEditGeometryRequested: function( pair ) {
        root.panelState = "hidden"
        root.editGeometry( pair )
      }

      onOpenLinkedFeature: function( linkedFeature ) {
        root.openLinkedFeature( linkedFeature )
      }

      onCreateLinkedFeature: function( parentController, relation ) {
        root.controllerToApply = parentController
        root.relationToApply = relation
        root.createLinkedFeature( relation.referencingLayer, root.featureLayerPair )
      }

      Connections {
        target: root
        function onFormStateChanged() {
          featureForm.state = root.formState
        }
      }

      Component.onCompleted: {
        if ( root.parentController && root.linkedRelation ) {
          featureForm.controller.parentController = root.parentController
          featureForm.controller.linkedRelation = root.linkedRelation
        }
      }
    }
  }

  MMResumeDraftDialog {
    id: resumeDraftDialog

    featureTitle: __activeProject.featureDraftController.draftFeatureTitle
    layerName: __activeProject.featureDraftController.draftLayer?.name ?? ""

    // an arrow function handler is never called for this signal, keep the block
    onResumeClicked: {
      root.resumeDraft()
    }

    // an arrow function handler is never called for this signal, keep the block
    onDiscardClicked: {
      discardDraftDialog.open()
    }
  }

  MMDiscardDraftDialog {
    id: discardDraftDialog

    layerName: __activeProject.featureDraftController.draftLayer?.name ?? ""

    // an arrow function handler is never called for this signal, keep the block
    onDiscardDraft: {
      __activeProject.featureDraftController.discardDraft()
      internal.startEditing()
    }
  }

  QtObject {
    id: internal

    // editing another feature would overwrite the offered draft, so the user decides about it first
    function requestEdit() {
      if ( __activeProject.featureDraftController.hasDraft ) {
        resumeDraftDialog.open()
      }
      else {
        startEditing()
      }
    }

    function startEditing() {
      root.panelState = "form"
      featureForm.state = "edit"
    }
  }
}
