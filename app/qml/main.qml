/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick
import QtCore
import QtQuick.Controls
import QtMultimedia
import QtQml.Models
import QtPositioning
import QtQuick.Dialogs
import QtQuick.Layouts

import mm 1.0 as MM
import MMInput

import "./map"
import "./dialogs"
import "./layers"
import "./components"
import "./project"
import "./settings"
import "./gps"
import "./form"
import "./filters"

ApplicationWindow {
  id: window

  visible: true
  x:  __appwindowx
  y:  __appwindowy
  width:  __appwindowwidth
  height: __appwindowheight
  visibility: __appwindowvisibility
  flags: {
    if ( Qt.platform.os === "ios" ) {
      return Qt.Window | Qt.MaximizeUsingFullscreenGeometryHint
    }
    else if ( Qt.platform.os !== "ios" && Qt.platform.os !== "android" ) {
      return Qt.Window | Qt.WindowTitleHint | Qt.WindowSystemMenuHint |
          Qt.WindowMinMaxButtonsHint | Qt.WindowCloseButtonHint
    }

    return Qt.Window
  }

  title: "Mergin Maps" // Do not translate

  // Qt 6.9+ ApplicationWindow automatically adds safe area margins as padding to its
  // contentItem. Since this app manages safe areas manually via __style,
  // we override the automatic padding to avoid double-applying the insets.
  topPadding: 0
  bottomPadding: 0
  leftPadding: 0
  rightPadding: 0

  // start window where it was closed last time
  onXChanged: storeWindowPosition()
  onYChanged: storeWindowPosition()
  onWidthChanged: storeWindowPosition()
  onHeightChanged: storeWindowPosition()

  Item {
    id: stateManager
    state: "map"

    states: [
      State {
        name: "map" // Working with map in an opened project - view, record, stakeout, form, ...
      },
      State {
        name: "projects" // Listing projects
      },
      State {
        name: "misc" // Settings, GPS panel, ..
      }
    ]

    onStateChanged: {
      if ( stateManager.state === "map" ) {
        map.state = "view"

        // Stop/Start sync animation when user goes to map
        syncButton.iconRotateAnimationRunning = ( __syncManager.hasPendingSync( __activeProject.projectFullName() ) )
      }
      else if ( stateManager.state === "projects" ) {
        projectController.openPanel()
      }

      if ( stateManager.state !== "map" ) {
        map.state = "inactive";
      }
    }
  }

  function showProjError(message) {
    projDialog.detailedDescription = message
    projDialog.open()
  }

  function identifyFeature( pair, point = null ) {
    map.identifyLocation = point

    const skipPreview = __inputUtils.isEmptyGeometry( pair.feature.geometry )
    if ( skipPreview ) {
      formsStackManager.openForm( pair, "readOnly", "form" )
    }
    else if ( pair.valid ) {
      map.highlightPair( pair )
      formsStackManager.openForm( pair, "readOnly", "preview" )
    }
  }

  Component.onCompleted: {

    // load default project
    if ( AppSettings.startupBehavior === AppSettings.StartupProjectHome || !AppSettings.defaultProject ) {
      stateManager.state = "projects"
    }
    else {
      let path = AppSettings.defaultProject

      if ( __localProjectsManager.projectIsValid( path ) && __activeProject.load( path ) ) {
        AppSettings.activeProject = path
      }
      else {
        // if default project load failed, delete default setting
        AppSettings.defaultProject = ""
        stateManager.state = "projects"
      }
    }

    // Catch back button click (if no other component catched it so far)
    // to prevent QT from quitting the APP immediately
    contentItem.Keys.released.connect( function( event ) {
      if ( event.key === Qt.Key_Back ) {
        event.accepted = true
        window.backButtonPressed()
      }
    } )

    console.log("Application initialized!")
  }

  MMMapController {
    id: map

    height: window.height - mapToolbar.height
    width: window.width

    mapExtentOffset: {
      // offset depends on what panels are visible.
      // we need to subtract mapToolbar's height from any visible panel
      // because panels start at the bottom of the screen, but map canvas's height is lowered
      // by mapToolbar's height.
      if ( stakeoutPanelLoader.active )
      {
        // if stakeout panel is opened
        return stakeoutPanelLoader.item.panelHeight - mapToolbar.height
      }
      else if ( measurePanelLoader.active )
      {
        return measurePanelLoader.item.panelHeight - mapToolbar.height
      }
      else if ( multiSelectPanelLoader.active )
      {
        return multiSelectPanelLoader.item.panelHeight - mapToolbar.height
      }
      else if ( formsStackManager.takenVerticalSpace > 0 )
      {
        // if feature preview panel is opened
        return formsStackManager.takenVerticalSpace - mapToolbar.height
      }

      return 0
    }

    onFeatureIdentified: function( pair, point ) {
      window.identifyFeature( pair, point )
    }

    onFeaturesIdentified: function( pairs ) {
      formsStackManager.closeDrawer()
      featurePairSelection.showPairs( pairs );
    }

    onNothingIdentified: {
      map.hideHighlight()
      formsStackManager.closeDrawer()
    }

    onRecordingFinished: function( pair ) {
      formsStackManager.openForm( pair, "add", "form" )
      map.highlightPair( pair )
    }

    onEditingGeometryStarted: 
    {
      mapPanelsStackView.hideMapStackIfNeeded()
      formsStackManager.geometryEditingStarted()
    }
    onEditingGeometryFinished: function( pair ) {
      mapPanelsStackView.showMapStack()
      formsStackManager.geometryEditingFinished( pair )
    }
    onEditingGeometryCanceled: {
      mapPanelsStackView.showMapStack()
      formsStackManager.geometryEditingFinished( null, false )
    }

    onRecordInLayerFeatureStarted: 
    {
      mapPanelsStackView.hideMapStackIfNeeded()
      formsStackManager.geometryEditingStarted()
    }
    onRecordInLayerFeatureFinished: function( pair ) {
      mapPanelsStackView.showMapStack()
      formsStackManager.recordInLayerFinished( pair )
    }
    onRecordInLayerFeatureCanceled: {
      mapPanelsStackView.showMapStack()
      formsStackManager.recordInLayerFinished( null, false )
    }

    onSplittingStarted: formsStackManager.hideAll()
    onSplittingFinished: {
      formsStackManager.closeAll()
    }
    onSplittingCanceled: {
      formsStackManager.reopenAll()
    }
    onAccuracyButtonClicked: {
      gpsDataDrawerLoader.active = true
      gpsDataDrawerLoader.focus = true
    }

    onStakeoutStarted: function( pair ) {
      stakeoutPanelLoader.active = true
      stakeoutPanelLoader.focus = true
      stakeoutPanelLoader.item.targetPair = pair
    }

    onMeasureStarted: function( pair ) {
      measurePanelLoader.active = true
      measurePanelLoader.focus = true
    }

    onMultiSelectStarted: {
      multiSelectPanelLoader.active = true
      multiSelectPanelLoader.focus = true
    }

    onDrawStarted: {
      sketchesPanelLoader.active = true
      sketchesPanelLoader.focus = true
    }

    onLocalChangesPanelRequested: {
      stateManager.state = "projects"
      projectController.openChangesPanel( __activeProject.projectFullName(), true )
    }

    onOpenTrackingPanel: {
      trackingPanelLoader.active = true
    }

    onOpenStreamingPanel: {
      streamingModeDialog.open()
    }

    onOpenFiltersPanel: {
      stateManager.state = "misc"
      filtersDrawerLoader.active = true
    }

    Component.onCompleted: {
      __activeProject.mapSettings = map.mapSettings
      __iosUtils.positionKit = PositionKit
      __iosUtils.compass = map.compass
      __variablesManager.compass = map.compass
      __variablesManager.positionKit = PositionKit
    }
  }

  LocationPermission {
    id: locationPermission
    accuracy: LocationPermission.Precise
  }

  MMToolbar {
    id: mapToolbar

    anchors.bottom: parent.bottom
    visible: map.state === "view"

    model: ObjectModel {

      MMToolbarButton {
        id: syncButton

        text: qsTr("Sync")
        iconSource: __style.syncIcon
        onClicked: {
          __activeProject.requestSync()
        }
      }

      MMToolbarButton {
        id: addButton

        text: qsTr("Add")
        iconSource: __style.addIcon
        visible: __activeProject.projectRole !== "reader"
        onClicked: () => {
          if ( __activeProject.projectHasRecordingLayers() ) {
            stateManager.state = "map"

            if ( __activeProject.featureDraftController.hasDraft ) {
              pendingDraftAction.action = "record"
              resumeDraftDialog.open()
            }
            else {
              map.record()
            }
          }
          else {
            __notificationModel.addInfo( qsTr( "No editable layers found." ) )
          }
        }
      }

      MMToolbarButton {
        text: qsTr("Layers")
        iconSource: __style.layersIcon
        onClicked: {
          stateManager.state = "misc"
          let layerspanel = mapPanelsStackView.push( layersPanelComponent, {}, StackView.PushTransition )
        }
      }

      MMToolbarButton {
        text: qsTr("Projects")
        iconSource: __style.homeIcon
        onClicked: {
          stateManager.state = "projects"
        }
      }

      MMToolbarButton {
        text: qsTr("Zoom to project")
        iconSource: __style.zoomToProjectIcon
        onClicked: {
          map.centeredToGPS = false
          __inputUtils.zoomToProject( __activeProject.qgsProject, map.mapSettings )
        }
      }

      MMToolbarButton {
        text: qsTr("Map themes")
        iconSource: __style.mapThemesIcon
        onClicked: {
          mapThemesPanel.visible = true
          stateManager.state = "misc"
        }
      }

      MMToolbarButton {
        text: qsTr("Filters")
        iconSource: __style.filterIcon
        visible: __activeProject.filterController?.filteringAvailable ?? false
        onClicked: {
          stateManager.state = "misc"
          filtersDrawerLoader.active = true
        }
      }

      MMToolbarButton {
        id: positionTrackingButton

        text: qsTr("Position tracking")
        iconSource: __style.positionTrackingIcon
        active: map.isTrackingPosition
        visible: __activeProject.positionTrackingSupported

        onClicked: {
          trackingPanelLoader.active = true
        }
      }

      MMToolbarButton {
        text: qsTr("Measure")
        iconSource: __style.measurementToolIcon
        onClicked: map.measure()
      }

      MMToolbarButton {
        text: qsTr("Local changes")
        iconSource: __style.localChangesIcon
        onClicked: {
          stateManager.state = "projects"
          projectController.openChangesPanel( __activeProject.projectFullName(), true )
        }
      }

      MMToolbarButton {
        text: qsTr("Settings")
        iconSource: __style.settingsIcon
        onClicked: {
          settingsController.open()
        }
      }
    }
  }

  MMSettingsController {
    id: settingsController

    onOpened: {
      stateManager.state = "misc"
    }

    onClosed: {
      stateManager.state = "map"
    }
  }

  MMProjectController {
    id: projectController

    height: window.height
    width: window.width

    activeProjectId: __activeProject.localProject.id() ?? ""

    onVisibleChanged: {
      if ( projectController.visible ) {
        projectController.forceActiveFocus()
      }
    }

    onOpenProjectRequested: function( projectPath ) {
      __activeProject.load( projectPath )
    }

    onClosed: stateManager.state = "map"
  }

  MMStackView {
    id: mapPanelsStackView

    //
    // View that can show panels on top of the map,
    // like layers panel, settings and similar
    //

    anchors.fill: parent

    pushEnter: Transition {
      YAnimator {
        to: 0
        from: mapPanelsStackView.height
        duration: 400
        easing.type: Easing.OutCubic
      }
    }

    pushExit: Transition {}

    popEnter: Transition {}

    popExit: Transition {
      YAnimator {
        to: mapPanelsStackView.height
        from: 0
        duration: 400
        easing.type: Easing.OutCubic
      }
    }

    function hideMapStackIfNeeded() {
      // if present in the stack, hide the other layers when editing the geometry
      if(mapPanelsStackView.depth > 0){
        mapPanelsStackView.visible = false
      }
    }

    function showMapStack(){
        mapPanelsStackView.visible = true
    }
  }

  Component {
    id: layersPanelComponent

    MMLayersController {

      onClose: function() {
        mapPanelsStackView.clear( StackView.PopTransition )
        stateManager.state = "map"
      }

      onSelectFeature: function( featurePair ) {
        // close layers panel if the feature has geometry
        if ( __inputUtils.isSpatialLayer( featurePair.layer ) )
        {
          close()
        }

        window.identifyFeature( featurePair )
      }

      onAddFeature: function( targetLayer ) {
        if ( __activeProject.featureDraftController.hasDraft ) {
          pendingDraftAction.action = "addFeature"
          pendingDraftAction.layer = targetLayer
          resumeDraftDialog.open()
        }
        else {
          addFeatureToLayer( targetLayer )
        }

        // If we start supporting addition of spatial features from the layer's list,
        // make sure to change the root state here to "map"
      }

      onResumeDraft: () => {
        mapPanelsStackView.clear( StackView.PopTransition )
        stateManager.state = "map"
        resumeFeatureDraft()
      }
    }
  }

  Loader {
    id: filtersDrawerLoader

    active: false
    sourceComponent: MMFiltersDrawer {
      onClosed: {
        filtersDrawerLoader.active = false
        stateManager.state = "map"
      }
    }
  }

  Component {
    id: gpsDataDrawerComponent

    MMGpsDataDrawer {
      id: gpsDataDrawer

      mapSettings: map.mapSettings

      // disable the receivers button when staking out
      showReceiversButton: !stakeoutPanelLoader.active

      onManageReceiversClicked: {
        gpsDataDrawer.close()
        settingsController.open( MMSettingsController.Pages.GPSConnection )
      }

      onClosed: {
        gpsDataDrawerLoader.active = false
      }
    }
  }

  Loader {
    id: gpsDataDrawerLoader

    asynchronous: true
    active: false
    focus: true

    sourceComponent: gpsDataDrawerComponent

    onActiveChanged: {
      if ( active )
      {
        gpsDataDrawerLoader.item?.open()
      }
    }
  }

  MMMapThemeDrawer {
    id: mapThemesPanel

    width: window.width
    edge: Qt.BottomEdge

    onClosed: stateManager.state = "map"
  }

  MMStreamingModeDialog {
    id: streamingModeDialog

    streamingActive: map.isStreaming

    onStreamingBtnClicked: {
      map.toggleStreaming()
    }
  }

  Loader {
    id: trackingPanelLoader

    focus: true
    active: false
    asynchronous: true

    sourceComponent: Component {

      MMPositionTrackingDialog {

        width: window.width

        trackingActive: map.isTrackingPosition

        distanceTraveled: trackingPrivate.getDistance()
        trackingStartedAt: trackingPrivate.getStartingTime()

        onTrackingBtnClicked: map.setTracking( !trackingActive )

        onClosed: {
          trackingPanelLoader.active = false
        }

        QtObject {
          id: trackingPrivate

          function getDistance() {
            if ( map.isTrackingPosition ) {
              return __inputUtils.geometryLengthAsString( map.trackingManager?.trackedGeometry )
            }
            return qsTr( "not tracking" )
          }

          function getStartingTime() {
            if ( map.isTrackingPosition )
            {
              return map.trackingManager?.elapsedTimeText
            }
            return qsTr( "not tracking" )
          }
        }
      }
    }

    onActiveChanged: {
      if ( active )
      {
        trackingPanelLoader.item?.open()
      }
    }
  }

  MMProjectIssuesPage {
    id: projectIssuesPage

    height: window.height
    width: window.width
    visible: false

    onVisibleChanged: {
      if (projectIssuesPage.visible)
        projectIssuesPage.focus = true; // get focus
    }
  }

  Loader {
    id: stakeoutPanelLoader

    focus: true
    active: false
    asynchronous: true

    sourceComponent: stakeoutPanelComponent
  }

  Component {
    id: stakeoutPanelComponent

    MMStakeoutDrawer {
      id: stakeoutPanel

      width: window.width

      mapCanvas: map

      onStakeoutFinished: {
        map.stopStakeout()
        formsStackManager.openForm( targetPair, "readOnly", "preview" )
        stakeoutPanelLoader.active = false
      }

      onPanelHeightUpdated: map.updatePosition()
    }
  }

  Loader {
    id: multiSelectPanelLoader

    focus: true
    active: false
    asynchronous: true

    sourceComponent: multiSelectPanelComponent
  }

  Component {
    id: multiSelectPanelComponent

    MMSelectionDrawer {
      id: multiSelectPanel

      model: map.multiEditManager?.model
      layer: map.multiEditManager?.layer
      width: window.width

      onEditSelected: {
        let pair = map.multiEditManager.editableFeature()
        formsStackManager.openForm( pair, selectedCount === 1 ? "edit" : "multiEdit", "form" );
        multiSelectPanel.formOpened = true
      }

      onDeleteSelected: {
        deleteDialog.countToDelete = selectedCount
        deleteDialog.open()
      }

      onSelectionFinished: {
        multiSelectPanelLoader.active = false
        map.finishMultiSelect()
      }
    }
  }

  MMFormDeleteFeatureDialog {
    id: deleteDialog

    property int countToDelete: 0

    title: qsTr( "Delete %n feature(s)", "", countToDelete )
    description: qsTr( "Delete %n selected feature(s)?", "", countToDelete )

    primaryButton.text: qsTr( "Yes, I want to delete" )
    secondaryButton.text: qsTr( "No, thanks" )

    onDeleteFeature: {
      map.multiEditManager.deleteSelectedFeatures()
      if (multiSelectPanelLoader.item)
      {
        multiSelectPanelLoader.item.close()
      }
    }
  }

  Loader {
    id: sketchesPanelLoader

    focus: true
    active: false
    asynchronous: true

    sourceComponent: sketchesPanelComponent
  }

  Component {
    id: sketchesPanelComponent

    MMMapSketchesDrawer {
      id: sketchesPanel

      sketchingController: map.sketchingController

      width: window.width

      onClosed: {
        sketchesPanelLoader.active = false
        map.state = "view"
      }
    }
  }

  Loader {
    id: measurePanelLoader

    focus: true
    active: false
    asynchronous: true

    sourceComponent: measurePanelComponent
  }

  Component {
    id: measurePanelComponent

    MMMeasureDrawer {
      id: measurePanel

      width: window.width
      mapTool: map.mapToolComponent

      onMeasureFinished: {
        measurePanelLoader.active = false
        map.finishMeasure()
      }
    }
  }

  MMFormStackController {
    id: formsStackManager

    height: window.height
    width: window.width

    project: __activeProject.qgsProject

    onCreateLinkedFeatureRequested: function( targetLayer, parentPair )  {
      if ( __inputUtils.isNoGeometryLayer( targetLayer) ) {
        let newPair = __inputUtils.createFeatureLayerPair( targetLayer, __inputUtils.emptyGeometry(), __variablesManager )
        recordInLayerFinished( newPair, true )
      }
      else { // we will record geometry
        stateManager.state = "map"
        map.recordInLayer( targetLayer, parentPair )
      }
    }

    onEditGeometryRequested: function( pair ) {
      stateManager.state = "map"
      map.edit( pair )
    }

    onResumeDraftRequested: () => {
      stateManager.state = "map"
      resumeFeatureDraft()
    }

    onClosed: {
      if ( mapPanelsStackView.depth ) {
        // this must be layers panel as it is the only thing on the stackview currently
        const item = mapPanelsStackView.get( 0 )
        item.forceActiveFocus()
        stateManager.state = "misc"
      }
      else if ( gpsDataDrawerLoader.active )
      {
        stateManager.state = "misc"
        // do nothing, gps page already has focus
      }
      else {
        stateManager.state = "map"
      }

      map.hideHighlight()

      if ( multiSelectPanelLoader.active && multiSelectPanelLoader.item.formOpened )
      {
        multiSelectPanelLoader.active = false
        map.finishMultiSelect()
      }
    }

    onMultiSelectFeature: function( feature ) {
      closeDrawer()
      map.startMultiSelect( feature )
    }

    onStakeoutFeature: function( feature ) {
      if ( !__inputUtils.isPointLayerFeature( feature ) )
        return;
      if ( !PositionKit.hasPosition )
      {
        __notificationModel.addWarning( qsTr( "Stake out is disabled because location is unavailable!" ) );
        return;
      }

      map.stakeout( feature )
      closeDrawer()
    }

    onPreviewPanelChanged: {
      map.jumpToHighlighted()
    }
  }

  MMProjectLoadingPage {
    id: projectLoadingPage

    anchors.fill: parent
    visible: false
  }

  MMStorageLimitDialog {
    id: storageLimitDialog

    dataUsing: "%1 / %2".arg(__inputUtils.bytesToHumanSize(__merginApi.workspaceInfo.diskUsage)).arg(__inputUtils.bytesToHumanSize(__merginApi.workspaceInfo.storageLimit))
    usedData: __merginApi.workspaceInfo.storageLimit > 0 ? __merginApi.workspaceInfo.diskUsage / __merginApi.workspaceInfo.storageLimit : 0
    apiSupportsSubscription: __merginApi.apiSupportsSubscriptions

    onManageAccountClicked: Qt.openUrlExternally(__inputHelp.merginSubscriptionLink)
  }

  MMProjectLimitDialog {
    id: projectLimitDialog

    apiSupportsSubscription: __merginApi.apiSupportsSubscriptions
    onManageAccountClicked: Qt.openUrlExternally(__inputHelp.merginSubscriptionLink)
  }

  MMProjErrorDialog {
    id: projDialog
  }

  MMDiscardDraftDialog {
    id: discardDraftDialog

    layerName: __activeProject.featureDraftController.draftLayer?.name ?? ""

    onDiscardDraft: () => {
      __activeProject.featureDraftController.discardDraft()

      if ( pendingDraftAction.action === "record" ) {
        map.record()
      }
      else if ( pendingDraftAction.action === "addFeature" ) {
        addFeatureToLayer( pendingDraftAction.layer )
      }

      clearPendingAction()
    }
  }

  MMResumeDraftDialog {
    id: resumeDraftDialog

    featureTitle: __activeProject.featureDraftController.draftFeatureTitle
    layerName: __activeProject.featureDraftController.draftLayer?.name ?? ""

    onResumeClicked: () => {
      clearPendingAction()
      resumeFeatureDraft()
    }
    onDiscardClicked: () => discardDraftDialog.open()
  }

  MMOutOfDateCustomServerDialog{
    id: migrationDialog

    property string version

    onIgnoreClicked: {
      AppSettings.ignoreMigrateVersion = version
    }
  }

  MMProjectLoadErrorDialog {
    id: projectErrorDialog

    onClosed: {
      projectLoadingPage.visible = false
      projectController.openPanel()
    }
  }

  MMMigrateToMerginDialog {
    id: migrateToMerginDialog

    onMigrationRequested: __syncManager.migrateProjectToMergin( __activeProject.projectFullName() )
  }

  MMNoPermissionsDialog {
    id: noPermissionsDialog
  }

  MMSyncFailedDialog {
    id: syncFailedDialog
  }

  MMMissingAuthDialog {
    id: missingAuthDialog

    onSingInRequested: {
      stateManager.state = "projects"
      projectController.showLogin()
    }
  }

  MMSsoExpiredTokenDialog {
    id: ssoExpiredTokenDialog

    onSingInRequested: {
      stateManager.state = "projects"
      projectController.showLogin()
    }
  }

  MMNotificationView {}

  MMListDrawer {
    id: featurePairSelection

    drawerHeader.title: qsTr( "Select feature" )
    list.model: MM.StaticFeaturesModel {}

    list.delegate: MMListDelegate {
      text: model.FeatureTitle
      secondaryText: model.LayerName
      leftContent: MMIcon { source: model.LayerIcon }
      onClicked: {
        featurePairSelection.close()
        window.identifyFeature( model.FeaturePair );
      }
    }

    function showPairs( pairs ) {
      if ( pairs.length > 0 )
      {
        list.model.populate( pairs )
        open()
      }
    }
  }

  MMWelcomeToNewDesignDialog {
    id: welcomeToNewDesignDialog

    Component.onCompleted: {
      if ( __showWelcomeToNewDesignDialog )
        open()
    }
  }

  MMUsageReportDialog {
    id: usageReportDialog

    // Shown on every start until the user taps one of the buttons, closing the app without an answer asks again
    Component.onCompleted: {
      if ( !AppSettings.usageReportConsentAsked )
        open()
    }
  }

  Connections {
    target: __syncManager
    enabled: stateManager.state === "map"

    function onSyncStarted( projectFullName )
    {
      if ( projectFullName === __activeProject.projectFullName() )
      {
        syncButton.iconRotateAnimationRunning = true
      }
    }

    function onSyncFinished( projectFullName, success )
    {
      if ( projectFullName === __activeProject.projectFullName() )
      {
        syncButton.iconRotateAnimationRunning = false

        if ( success )
        {
          __notificationModel.addSuccess( qsTr( "Successfully synchronised" ) )

          // refresh canvas
          map.refreshMap()
        }
      }
    }

    function onSyncCancelled( projectFullName )
    {
      if ( projectFullName === __activeProject.projectFullName() )
      {
        syncButton.iconRotateAnimationRunning = false
      }
    }

    function onSyncError( projectFullName, errorType, willRetry, errorMessage )
    {
      if ( projectFullName === __activeProject.projectFullName() )
      {
        if ( errorType === MM.SyncError.NotAMerginProject )
        {
          migrateToMerginDialog.open()
        }
        else if ( errorType === MM.SyncError.NoPermissions )
        {
          noPermissionsDialog.open()
        }
        else if ( errorType === MM.SyncError.AnotherProcessIsRunning && willRetry )
        {
          // just banner that we will try again
          __notificationModel.addInfo( qsTr( "Somebody else is syncing, we will try again later" ) )
        }
        else
        {
          syncFailedDialog.detailedText = errorMessage
          if ( willRetry )
          {
            __notificationModel.addError( qsTr( "There was an issue during synchronisation, we will try again. Click to learn more" ),
            MM.NotificationType.ShowSyncFailedDialog )
          }
          else
          {
            syncFailedDialog.open()
          }
        }
      }
    }

    function onProjectAlreadyOnLatestVersion( projectFullName )
    {
      if ( projectFullName === __activeProject.projectFullName() )
      {
        __notificationModel.addSuccess( qsTr( "Up to date" ) )
      }
    }
  }

  Connections {
    target: __merginApi
    function onNetworkErrorOccurred( message, topic, httpCode, projectFullName ) {
      if ( stateManager.state === "projects" )
      {
        var msg = message ? message : qsTr( "Failed to communicate with server. Try improving your network connection." )
        __notificationModel.addError( msg )
      }
    }

    function onStorageLimitReached( uploadSize ) {
      __merginApi.getUserInfo()
      if (__merginApi.apiSupportsSubscriptions) {
        __merginApi.getWorkspaceInfo()
      }
      storageLimitDialog.dataToSync = __inputUtils.bytesToHumanSize(uploadSize)
      storageLimitDialog.open()
    }

    function onProjectLimitReached( maxProjects, errorMsg ) {
      __merginApi.getUserInfo()
      if (__merginApi.apiSupportsSubscriptions) {
        __merginApi.getWorkspaceInfo()
      }
      projectLimitDialog.maxProjectNumber = maxProjects
      projectLimitDialog.open()

      syncButton.iconRotateAnimationRunning = false
    }

    function onProjectDataChanged( projectFullName ) {
      //! if current project has been updated, refresh canvas
      if ( projectFullName === projectController.activeProjectId ) {
        map.mapSettings.extentChanged()
      }
    }

    function onMigrationRequested( version ) {
      if( AppSettings.ignoreMigrateVersion !== version ) {
        migrationDialog.version = version
        migrationDialog.open()
      }
    }

    function onMissingAuthorizationError( projectFullName )
    {
      if ( projectFullName === __activeProject.projectFullName() && !__merginApi.userAuth.isUsingSso() )
      {
        missingAuthDialog.open()
      }
    }

    function onProjectCreationFailed()
    {
      syncButton.iconRotateAnimationRunning = false
    }

    function onSsoLoginExpired()
    {
      ssoExpiredTokenDialog.open()
    }
  }

  //! Resumes whatever feature draft is currently pending, landing back exactly
  //! where the user left off - interactive geometry capture, or the form.
  function resumeFeatureDraft() {
    const controller = __activeProject.featureDraftController
    const isExistingFeature = controller.draftIsExistingFeature
    const stage = controller.draftStage
    const layer = controller.draftLayer

    const pair = controller.applyDraft()

    // the draft is no longer valid and was discarded
    if ( !pair.valid ) {
      return
    }

    // the open form may belong to another feature
    formsStackManager.closeAll()

    if ( stage === DraftStage.GeometryCapture && !isExistingFeature ) {
      map.resumeRecording( layer, __inputUtils.extractGeometry( pair ) )
    }
    else if ( stage === DraftStage.AttributeForm ) {
      formsStackManager.openForm( pair, isExistingFeature ? "edit" : "add", "form", true )
    }
    else {
      // open the form first, so finishing the geometry edit returns to it
      formsStackManager.openForm( pair, isExistingFeature ? "edit" : "add", "form", true )
      map.edit( pair )
    }

    __notificationModel.addInfo( qsTr( "Changes restored. Go back to discard." ) )
  }

  function addFeatureToLayer( targetLayer ) {
    let newPair = __inputUtils.createFeatureLayerPair( targetLayer, __inputUtils.emptyGeometry(), __variablesManager )
    formsStackManager.openForm( newPair, "add", "form" )
  }

  function clearPendingAction() {
    pendingDraftAction.action = ""
    pendingDraftAction.layer = null
  }

  Connections {
    target: __inputProjUtils
    function onProjError( message ) {
      showProjError(message)
    }
  }

  Connections {
    target: __notificationModel
    function onShowProjectIssuesActionClicked() {
      projectIssuesPage.projectLoadingLog = __activeProject.projectLoadingLog();
      projectIssuesPage.visible = true;
    }
    function onShowSwitchWorkspaceActionClicked() {
      stateManager.state = "projects"
      projectController.showSelectWorkspacePage()
    }
    function onShowSyncFailedDialogClicked() {
      syncFailedDialog.open()
    }
    function onShowDraftActionClicked() {
      resumeFeatureDraft()
    }
  }

  Connections {
    target: __activeProject.featureDraftController

    function onHasDraftChanged() {
      if ( __activeProject.featureDraftController.hasDraft && map.state === "view" ) {
        __notificationModel.addDraftNotice( qsTr( "You have unsaved changes. Tap here to open them." ), MM.NotificationType.ShowDraftAction )
      }
    }
  }

  Connections {
    target: __activeProject

    function onLoadingStarted() {
      projectLoadingPage.visible = true;
      projectIssuesPage.clear();
    }

    function onLoadingFinished() {
      projectLoadingPage.visible = false

      if ( __activeProject.isProjectLoaded() )
      {
        projectController.hidePanel()
      }

      // check location permission
      if ( locationPermission.status === Qt.Undetermined ) {
        // This is the place where we actually request permissions.
        // When the system's request permissions dialog get closed,
        // we get a notification that our application is active again,
        // and PositionKit::appStateChanged() will try to start updates.
        locationPermission.request();
      }
      else if ( locationPermission.status === Qt.Denied ) {
        __inputUtils.log("Permissions", "Location permission is denied")
      }
    }

    function onLoadingErrorFound() {
      __notificationModel.addWarning(
        __inputUtils.htmlLink(qsTr( "There were issues loading the project. %1View details%2" ), __style.forestColor),
        MM.NotificationType.ShowProjectIssuesAction
      )
    }

    function onReportIssue( title, message ) {
      projectIssuesPage.reportIssue( title, message )
    }

    function onProjectReloaded( project ) {
      map.clear()

      AppSettings.defaultProject = __activeProject.localProject.qgisProjectFilePath ?? ""
      AppSettings.activeProject = __activeProject.localProject.qgisProjectFilePath ?? ""
    }

    function onProjectWillBeReloaded() {
      formsStackManager.reload()
    }

    function onProjectReadingFailed( message ) {
      projectErrorDialog.informativeText = qsTr( "Could not read the project file:" ) + "\n" + message
      projectErrorDialog.open()
    }

    function onPositionTrackingSupportedChanged() {
      positionTrackingButton.visible = __activeProject.positionTrackingSupported
      mapToolbar.recalculate()
    }
  }

  Timer {
    id: closeAppTimer

    interval: 3000
    running: false
    repeat: false
  }

  Timer {
    id: storeWindowPositionTimer

    interval: 1000

    onTriggered: AppSettings.windowPosition = [window.x, window.y, window.width, window.height]
  }

  // action to run after the draft is discarded, and the layer it applies to
  QtObject {
    id: pendingDraftAction

    property string action: "" // "record" or "addFeature"
    property var layer: null // layer for "addFeature"
  }

  function backButtonPressed() {

    if ( closeAppTimer.running ) {
      __inputUtils.quitApp()
    }
    else {
      closeAppTimer.start()
      __notificationModel.addInfo( qsTr( "Press back again to quit the app" ) )
    }
  }

  function storeWindowPosition() {
    if ( Qt.platform.os !== "ios" && Qt.platform.os !== "android")
    {
      storeWindowPositionTimer.restart()
    }
  }
}
