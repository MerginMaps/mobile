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
import QtQuick.Layouts
import QtQuick.Shapes

import mm 1.0 as MM
import MMInput

import "../components"
import "./components"
import "../dialogs"

Item {
  id: root

  // mapExtentOffset represents a height (or a portion) of canvas which is occupied by some other component
  // like preview panel or stakeout panel. Map extent thus must be calculated regarding to this
  // offset in order to not highlight features in the occupied area, but rather move canvas
  property real mapExtentOffset

  readonly property alias gpsIndicatorColor: gpsStateGroup.indicatorColor

  readonly property alias mapSettings: mapCanvas.mapSettings
  readonly property alias compass: deviceCompass

  property bool isTrackingPosition: trackingManager?.isTrackingPosition ?? false
  property bool isStreaming: recordingToolsLoader.active ? recordingToolsLoader.item.recordingMapTool.recordingType === MM.RecordingMapTool.StreamMode : false
  property bool centeredToGPS: false

  // when true (and centered to GPS), the map is rotated so that the direction of the device points up
  property bool headingUp: false

  // the map settings snap the rotation noise around north to exactly 0
  readonly property bool isMapRotated: headingUp || mapCanvas.mapSettings.rotation !== 0

  property var mapToolComponent: {
    measurementToolsLoader.active ? measurementToolsLoader.item.mapTool : null
  }

  property MM.PositionTrackingManager trackingManager: tracking.item?.manager ?? null

  property MM.MultiEditManager multiEditManager:  multiEditLoader.item?.manager ?? null

  property MM.MapSketchingController sketchingController: sketchesLoader.item?.controller ?? null

  // Holds the map coordinates of the point the user identified. null if identify was triggered from list of features
  property var identifyLocation: null

  signal featureIdentified( var pair, var point )
  signal featuresIdentified( var pairs )
  signal nothingIdentified()

  signal recordingStarted()
  signal recordingFinished( var pair )
  signal recordingCanceled()

  signal editingGeometryStarted()
  signal editingGeometryFinished( var pair )
  signal editingGeometryCanceled()

  signal recordInLayerFeatureStarted()
  signal recordInLayerFeatureFinished( var pair )
  signal recordInLayerFeatureCanceled()

  signal splittingStarted()
  signal splittingFinished()
  signal splittingCanceled()

  signal stakeoutStarted( var pair )
  signal accuracyButtonClicked()

  signal measureStarted()

  signal multiSelectStarted()

  signal drawStarted()

  signal localChangesPanelRequested()

  signal openTrackingPanel()
  signal openStreamingPanel()
  signal openFiltersPanel()

  states: [
    State {
      name: "view"
    },
    State {
      name: "record"
    },
    State {
      // recording feature in specific layer without option to change the recording layer,
      // used to create linked features in relations and value relations
      name: "recordInLayer"
    },
    State {
      name: "edit" // of existing feature
    },
    State {
      name: "split" // of existing feature
    },
    State {
      name: "stakeout"
    },
    State {
      name: "measure"
    },
    State {
      name: "multiSelect"
    },
    State {
      name: "sketch"
    },
    State {
      name: "inactive" // ignores touch input
    }
  ]

  onCenteredToGPSChanged: {
    if ( !centeredToGPS ) {
      headingUp = false
    }
  }

  onStateChanged: {
    // We call this first because when previous state is 'view' and `centeredToGPS` is true
    // the map may still not be centered. It's only centered after a certain threshold is exceeded.
    updatePosition()

    switch ( state ) {
      case "record": {
        root.showInfoTextMessage( qsTr( "Mark the geometry on the map and click record" ) )

        if ( AppSettings.autolockPosition ) { // center to GPS
          if ( gpsStateGroup.state === "unavailable" ) {
            __notificationModel.addError( qsTr( "GPS currently unavailable." ) )
          }
          else {
            root.centeredToGPS = true
            updatePosition()
          }
        }

        root.recordingStarted()
        break
      }

      case "recordInLayer": {
        root.recordInLayerFeatureStarted()
        root.hideHighlight()
        break
      }

      case "edit": {
        root.editingGeometryStarted()
        root.hideHighlight()
        break
      }

      case "split": {
        root.showInfoTextMessage( qsTr( "Create line to split the selected feature" ) )
        root.splittingStarted()
        break
      }

      case "view": {
        root.hideHighlight()
        break
      }

      case "stakeout": {
        root.hideHighlight()
        root.stakeoutStarted( internal.stakeoutTarget )
        break
      }

      case "measure": {
        root.showInfoTextMessage( qsTr( "Add points to measure distance, close the shape to measure area" ) )
        root.hideHighlight()
        root.measureStarted()
        break
      }

      case "multiSelect": {
        root.showInfoTextMessage( qsTr( "Tap on features to add or remove from the selection" ) )
        root.multiSelectStarted()
        break
      }

      case "sketch": {
        root.showInfoTextMessage( qsTr( "Select a colour and start sketching on the map. Use two fingers to move or zoom the map." ) )
        root.drawStarted()
        break
      }

      case "inactive": {
        break
      }
    }
  }

  state: "view"

  // GPS states, different from above parent.state!
  StateGroup {
    id: gpsStateGroup

    property color indicatorColor: __style.negativeColor

    states: [
      State {
        name: "good" // GPS provides position AND horizontal accuracy is below set tolerance (threshold)
        when: PositionKit.hasPosition && PositionKit.horizontalAccuracy > 0 && PositionKit.horizontalAccuracy <= AppSettings.gpsAccuracyTolerance
        PropertyChanges {
          target: gpsStateGroup
          indicatorColor: __style.positiveColor
        }
      },
      State {
        name: "low" // below accuracy tolerance OR GPS does not provide horizontal accuracy
        when: PositionKit.hasPosition &&  (PositionKit.horizontalAccuracy < 0 || PositionKit.horizontalAccuracy > AppSettings.gpsAccuracyTolerance )
        PropertyChanges {
          target: gpsStateGroup
          indicatorColor: __style.warningColor
        }
      },
      State {
        name: "unavailable" // GPS does not provide position
        when: !PositionKit.hasPosition
        PropertyChanges {
          target: gpsStateGroup
          indicatorColor: __style.negativeColor
        }
      }
    ]
  }

  // map background
  Rectangle {
    anchors.fill: parent
    color: __style.polarColor
  }

  MMMapCanvas {
    id: mapCanvas

    anchors.fill: parent

    mapSettings.project: __activeProject.qgsProject

    // rotating with the fingers ends the follow direction mode, see onRotationStarted
    rotationEnabled: AppSettings.mapRotationEnabled
    // in stakeout the zoom follows the distance to the target, so zooming by hand stops following (and the follow direction mode)
    pinchKeepsFollowing: root.headingUp && root.state !== "stakeout"

    // Rendered bigger while rotated or about to rotate, so the picture covers the screen between renderings
    // (kept while rotated, it is slow to render)
    overscan: AppSettings.mapRotationEnabled && ( root.isMapRotated || mapRotator.active || mapCanvas.rotationPreparing )
    // following the direction of the device, the map is rendered only when the device is held steady for a moment
    renderAfterBreak: root.headingUp

    MM.IdentifyKit {
      id: identifyKit

      mapSettings: mapCanvas.mapSettings
      identifyMode: MM.IdentifyKit.TopDownAll
    }

    onClicked: function( point ) {
      if ( root.state === "view" || root.state === "multiSelect" )
      {
        let screenPoint = Qt.point( point.x, point.y )
        let pair = identifyKit.identifyOne( screenPoint )

        if ( root.state === "multiSelect" )
        {
          multiEditManager.toggleSelect( pair )
        }
        else if ( pair.valid )  // root.state === "view"
        {
          const mapPoint = mapCanvas.mapSettings.screenToCoordinate( screenPoint )
          root.featureIdentified( pair, mapPoint )
        }
        else
        {
          root.nothingIdentified()
        }
      }
    }

    onUserInteractedWithMap: {
      root.centeredToGPS = false
      mapRotator.active = false
    }

    onRotationStarted: {
      // the fingers take over the rotation, the map keeps following the position
      root.headingUp = false
      mapRotator.active = false
    }

    onLongPressed: function( point ) {
      // Alter position of simulated provider
      if ( PositionKit.positionProvider && PositionKit.positionProvider.id() === "simulated" )
      {
        PositionKit.positionProvider.setPosition( __inputUtils.mapPointToGps( Qt.point( point.x, point.y ), mapCanvas.mapSettings ) )
      }

      if ( root.state === "view" )
      {
        let screenPoint = Qt.point( point.x, point.y )
        let pairs = identifyKit.identify( screenPoint )

        if ( !pairs.isEmpty )
        {
          root.featuresIdentified( pairs )
        }
        else
        {
          root.hideHighlight()
          root.nothingIdentified()
        }
      }
    }

    onDoubleClicked: function( point )
    {
      zoom( point, 0.4 )
    }

    onWheelTurned: function( point, angle )
    {
      if ( angle > 0 ) {
        zoom( Qt.point( point.x, point.y ), 0.67 )
      }
      else {
        zoom( Qt.point( point.x, point.y ), 1.5 )
      }
    }

    onDragged: function( oldPoint, newPoint )
    {
      if ( root.state === "sketch" )
      {
        sketchesLoader.item.controller.updateHighlight( oldPoint, newPoint )
      }
      else
      {
        pan( oldPoint, newPoint )
      }
    }

    onDragReleased: function( point )
    {
      if ( root.state === "sketch" )
      {
        sketchesLoader.item.controller.finishDigitizing()
      }
    }

    onIsRenderingChanged: {
      if ( root.state === "inactive" ) {
        fadeInAnimation.stop()
        fadeOutAnimation.start()
      }

      if ( isRendering ) {
        fadeOutAnimation.stop()
        fadeInAnimationTimer.start()
      }
      else {
        fadeInAnimation.stop()
        fadeOutAnimation.start()
      }
    }
  }

  MMHighlight {
    id: identifyHighlight

    visible: root.state === "view"
    anchors.fill: mapCanvas

    mapSettings: mapCanvas.mapSettings
  }

  Loader {
    id: stakeoutLoader

    anchors.fill: mapCanvas

    asynchronous: true
    active: root.state === "stakeout"

    sourceComponent: stakeoutToolsComponent
  }

  Loader {
    id: tracking

    anchors.fill: mapCanvas
    asynchronous: true
    active: false

    sourceComponent: Component {
      Item {
        property alias manager: trackingManager

        MM.PositionTrackingManager {
          id: trackingManager

          variablesManager: __variablesManager
          qgsProject: __activeProject.qgsProject

          onAbort: () => root.setTracking( false )
          onTrackingErrorOccured: ( message ) => __notificationModel.addError( message )
        }

        MM.PositionTrackingHighlight {
          id: trackingHighlight

          mapPosition: mapPositionSource.mapPosition
          trackedGeometry: __inputUtils.transformGeometryToMapWithCRS( trackingManager.trackedGeometry, trackingManager.crs(), mapCanvas.mapSettings )
        }

        MMHighlight {
          height: mapCanvas.height
          width: mapCanvas.width

          markerColor: __style.sunsetColor
          lineColor: __style.sunsetColor
          lineWidth: MMHighlight.LineWidths.Narrow

          mapSettings: mapCanvas.mapSettings
          geometry: trackingHighlight.highlightGeometry
        }

        Component.onCompleted: {
          trackingManager.trackingBackend = trackingManager.constructTrackingBackend( __activeProject.qgsProject, PositionKit )
        }

        Connections {
          target: __activeProject

          function onProjectWillBeReloaded() {
            // simply stop tracking
            root.setTracking( false )
          }
        }
      }
    }
  }

  MMPositionMarker {
    id: positionMarker

    xPos: mapPositionSource.screenPosition.x
    yPos: mapPositionSource.screenPosition.y
    hasDirection: positionDirectionSource.hasDirection

    // direction is relative to the north, but the marker is drawn on the (possibly rotated) screen.
    // Following the direction, the map turns with it (smoothly), so the cone points up and turns with the map
    direction: root.headingUp ? -mapCanvas.mapSettings.rotation : positionDirectionSource.direction
    mapRotation: mapCanvas.mapSettings.rotation
    animateDirection: !root.headingUp
    hasPosition: PositionKit.hasPosition

    horizontalAccuracy: PositionKit.horizontalAccuracy
    accuracyRingSize: mapPositionSource.screenAccuracy

    trackingMode: root.state !== "inactive" && tracking.active
  }

  Loader {
    id: recordingToolsLoader

    anchors.fill: mapCanvas

    asynchronous: true
    active: internal.isInRecordState

    sourceComponent: recordingToolsComponent
  }

  Loader {
    id: splittingLoader

    anchors.fill: mapCanvas

    asynchronous: true
    active: root.state === "split"

    sourceComponent: splittingToolsComponent
  }

  Loader {
    id: measurementToolsLoader

    anchors.fill: mapCanvas

    asynchronous: true
    active: root.state === "measure"

    sourceComponent: measurementToolsComponent
  }

  // map available content within safe area
  Item {
    anchors {
      fill: parent
      leftMargin: __style.safeAreaLeft + __style.mapButtonsMargin
      topMargin: __style.safeAreaTop + __style.margin10
      rightMargin: __style.safeAreaRight + __style.mapButtonsMargin
      bottomMargin: __style.mapButtonsMargin
    }

    Item {
      // top buttons group
      width: parent.width
      height: topContentLayout.implicitHeight

      Column {
        id: topContentLayout

        width: parent.width

        spacing: __style.margin20

        RowLayout {
          width: parent.width

          spacing: __style.margin20

          visible: internal.isInRecordState || root.state === "split"

          MMMapButton {
            id: backButton

            visible: internal.isInRecordState || root.state === "split"
            iconSource: __style.backIcon

            onClicked: {
              if ( internal.isInRecordState ) {
                if ( recordingToolsLoader.item.hasChanges() ) {
                  cancelEditDialog.open()
                }
                else {
                  recordingToolsLoader.item.discardChanges()
                }
              }
              else if ( root.state === "split" ) {
                root.hideInfoTextMessage()
                root.splittingCanceled()
                root.state = "view"
              }
            }
          }

          MMMapPicker {

            Layout.preferredHeight: __style.mapItemHeight
            Layout.preferredWidth: parent.width - parent.spacing - backButton.width
            Layout.maximumWidth: 500 * __dp

            visible: root.state === "record"

            text: __activeLayer.layerName
            leftIconSource: __inputUtils.loadIconFromLayer( __activeLayer.layer )

            onClicked: {
              activeLayerPanelLoader.active = true
              activeLayerPanelLoader.item.open()
            }
          }

          Item {
            id: mapBlurInfoBoxHorizontalGroup

            property bool useHorizontalInfoBox: width > 400 * __dp && root.state === "record"

            Layout.preferredHeight: __style.row40
            Layout.alignment: Qt.AlignVCenter
            Layout.fillWidth: true

            MMMapHidingLabel {
              id: mapBlurInfoBoxHorizontal

              width: Math.min( parent.width, 500 * __dp)
              anchors.right: parent.right
            }
          }
        }

        Item {
          id: mapBlurInfoBoxVerticalGroup

          width: parent.width
          height: mapBlurInfoBoxVertical.visible ? mapBlurInfoBoxVertical.height : 0

          visible: !mapBlurInfoBoxHorizontalGroup.useHorizontalInfoBox

          MMMapHidingLabel {
            id: mapBlurInfoBoxVertical

            width: parent.width
          }
        }

        MMMapScaleBar {
          id: scaleBar

          x: parent.width / 2 - width / 2

          mapSettings: mapCanvas.mapSettings
          preferredWidth: 100 * __dp
        }
      }
    }

    Item {
      // bottom buttons group
      width: parent.width

      anchors.bottom: parent.bottom

      anchors.bottomMargin: root.state === "stakeout" || root.state === "measure" || root.state === "multiSelect" ? root.mapExtentOffset : 0

      visible: {
        if ( root.state === "stakeout" || root.state === "measure" || root.state === "multiSelect" )
          return true
        else
          return root.mapExtentOffset > 0 ? false : true
      }

      Column {

        spacing: __style.margin20
        width: parent.width - __style.margin20 - bottomRightButtonsGroup.width

        anchors {
          left: parent.left
          bottom: parent.bottom
        }

        MMMapButton {
          id: sketchesButton

          visible: root.state === "view" && __activeProject.mapSketchesEnabled
          iconSource: __style.redrawGeometryIcon

          onClicked: {
            root.state = "sketch"
          }
        }

        MMMapLabel {
          visible: root.state !== "inactive" && root.isStreaming
          iconSource: __style.streamingIcon

          text: qsTr( "streaming" )
          textBgColorInverted: true

          onClicked: root.openStreamingPanel()
        }

        MMMapLabel {
          visible: root.state !== "inactive" && tracking.active
          iconSource: __style.positionTrackingIcon

          text: {
            if (visible) {
              return root.trackingManager?.elapsedTimeText ?? ""
            }
            else
              return ""
          }
          textBgColorInverted: true

          onClicked: root.openTrackingPanel()
        }

        MMMapLabel {
          maxWidth: implicitWidth > parent.width ? parent.width : implicitWidth

          onClicked: root.accuracyButtonClicked()

          iconSource: __style.satelliteIcon

          bgColor: {
            if ( gpsStateGroup.state === "good" ) {
              return __style.positiveColor
            }
            else if ( gpsStateGroup.state === "low" ) {
              return __style.warningColor
            }
            return __style.negativeColor
          }

          textColor: {
            if ( gpsStateGroup.state === "good" ) {
              return __style.forestColor
            }
            else if ( gpsStateGroup.state === "low" ) {
              return __style.earthColor
            }
            return __style.grapeColor
          }

          visible: {
            if ( root.mapExtentOffset > 0 && root.state !== "stakeout" ) return false

            if ( PositionKit.positionProvider && PositionKit.positionProvider.type().includes("external") ) {
              // for external receivers we want to show gps panel and accuracy button
              // even when the GPS receiver is not sending position data
              return true
            }
            else {
              if ( gpsStateGroup.state !== "unavailable" ) {
                return true
              }
              else {
                return false
              }
            }
          }

          text: {
            if ( !PositionKit.positionProvider )
            {
              return ""
            }
            else if ( PositionKit.positionProvider.type().includes("external") )
            {
              if ( PositionKit.positionProvider.state === PositionProvider.Connecting )
              {
                return qsTr( "Connecting to %1" ).arg( PositionKit.positionProvider.name() )
              }
              else if ( PositionKit.positionProvider.state === PositionProvider.WaitingToReconnect )
              {
                return PositionKit.positionProvider.stateMessage
              }
              else if ( PositionKit.positionProvider.state === PositionProvider.NoConnection )
              {
                return PositionKit.positionProvider.stateMessage
              }
            }

            if ( !PositionKit.hasPosition )
            {
              return qsTr( "Connected, no position" )
            }
            
            const gpsText = __inputUtils.formatNumber( PositionKit.antennaHeight, 3 ) + " m"
            if ( Number.isNaN( PositionKit.horizontalAccuracy ) || PositionKit.horizontalAccuracy < 0 )
            {
              if ( PositionKit.antennaHeight > 0 )
              {
                return gpsText + " / " + qsTr( "N/A" )
              }

              return qsTr( "Unknown accuracy" )
            }

            const accuracyText = __inputUtils.formatNumber( PositionKit.horizontalAccuracy, PositionKit.horizontalAccuracy > 1 ? 1 : 2 ) + " m"
            if ( PositionKit.antennaHeight > 0 )
            {
              return gpsText + " / " + accuracyText
            }
            else
            {
              return accuracyText
            }
          }
        }
      }

      Column {
        id: bottomRightButtonsGroup

        width: __style.mapItemHeight

        anchors {
          right: parent.right
          bottom: parent.bottom
        }

        spacing: __style.margin20

        MMBusyIndicator {
          id: loadingIndicator

          anchors.horizontalCenter: parent.horizontalCenter

          icon.source: __style.waitingIcon

          size: 30 * __dp
          speed: 1600

          Timer {
            id: fadeInAnimationTimer

            interval: 500
            onTriggered: {
              if ( mapCanvas.isRendering ) {
                fadeInAnimation.start()
              }
            }
          }

          SequentialAnimation {
            id: fadeInAnimation

            ScriptAction { script: loadingIndicator.running = true }
            NumberAnimation {
              target: loadingIndicator
              property: "opacity"

              from: 0
              to: 1

              duration: 200
            }
          }

          SequentialAnimation {
            id: fadeOutAnimation

            NumberAnimation {
              target: loadingIndicator
              property: "opacity"

              from: 1
              to: 0

              duration: 200
            }
            ScriptAction { script: loadingIndicator.running = false }
          }
        }

        MMMapButton {
          id: compassButton

          // shown while the map is rotated, a tap rotates it back to north
          visible: opacity > 0
          opacity: root.isMapRotated ? 1 : 0
          iconSource: "" // required by the button, the compass is drawn instead of an icon

          Behavior on opacity {
            NumberAnimation { duration: 200 }
          }

          onClicked: {
            root.headingUp = false
            mapRotator.rotateToNorth()
          }

          MMCompass {
            anchors.centerIn: parent
            size: compassButton.height

            // N always points to the north
            mapRotation: mapCanvas.mapSettings.rotation
          }
        }

        MMMapButton {
          id: moreToolsButton

          // Do not show more menu for SinglePart point layers
          visible: internal.isInRecordState && (!internal.isPointLayer || internal.isMultiPartLayer)

          property string actionState: {
            if (!moreToolsButton.visible)
              return "invisible"

            if (internal.splitGeometryButtonVisible) {
              if (!internal.redrawGeometryButtonVisible && !internal.streamingModeButtonVisible && !internal.addPartButtonVisible)
                return "split"
            }

            if (internal.addPartButtonVisible) {
              if (!internal.splitGeometryButtonVisible && !internal.streamingModeButtonVisible && !internal.redrawGeometryButtonVisible)
                return "addPart"
            }

            if (internal.redrawGeometryButtonVisible) {
              if (!internal.splitGeometryButtonVisible && !internal.streamingModeButtonVisible && !internal.addPartButtonVisible)
                return "redraw"
            }

            if (internal.streamingModeButtonVisible) {
              if (!internal.redrawGeometryButtonVisible && !internal.splitGeometryButtonVisible && !internal.addPartButtonVisible)
                return "stream"
            }
            return "menu"
          }

          iconSource: {
            if (actionState === "split")
              return __style.splitGeometryIcon

            if (actionState === "addPart")
              return __style.plusIcon

            if (actionState === "redraw")
              return __style.redrawGeometryIcon

            if (actionState === "stream")
              return __style.streamingIcon

            return __style.moreIcon
          }

          onClicked: {
            if (actionState === "split")
              return root.toggleSplitting()

            if (actionState === "addPart")
              return root.toggleAddPart()

            if (actionState === "redraw")
              return root.toggleRedraw()

            if (actionState === "stream")
              return root.openStreamingPanel()

            moreToolsMenuLoader.item.open()
          }
        }

        MMMapButton {
          id: filterButton

          visible: root.state === "view" && __activeProject.filterController?.filteringActivated
          iconSource: __style.filterIcon
          bgndColor: __style.positiveColor

          onClicked: {
            root.openFiltersPanel()
          }
        }

        MMMapButton {
          id: gpsButton

          // time of the last tap that took us back to the position, see onClicked
          property double lastCenteredTapTime: 0
          // a second tap within this time (in milliseconds) is a double tap and is ignored
          readonly property int doubleTapTime: 600

          iconSource: root.centeredToGPS ? __style.followGPSNoColorOverlayIcon : __style.gpsIcon
          bgndColor: root.headingUp ? __style.positiveColor : __style.polarColor

          onClicked: {
            if ( root.headingUp ) {
              // stop following the direction of the device, keep following the position
              root.headingUp = false
              mapRotator.rotateToNorth()
              return
            }

            if ( gpsStateGroup.state === "unavailable" ) {
              __notificationModel.addError( qsTr( "GPS currently unavailable" ) )
              return
            }

            if ( AppSettings.mapRotationEnabled && root.centeredToGPS ) {
              // ignore a quick second tap (double tap), so the map does not start to rotate unexpectedly
              if ( Date.now() - gpsButton.lastCenteredTapTime < gpsButton.doubleTapTime ) return

              // already following GPS, next step is to follow also the direction of the device
              if ( !positionDirectionSource.hasDirection ) {
                __notificationModel.addWarning( qsTr( "Device direction currently unavailable" ) )
                return
              }
              root.headingUp = true
              mapRotator.rotateTo( -positionDirectionSource.direction, mapRotator.headingUpTau, mapRotator.headingUpStartMaxSpeed )
              return
            }

            root.centeredToGPS = true
            gpsButton.lastCenteredTapTime = Date.now()
            let screenPt = mapCanvas.mapSettings.coordinateToScreen( mapPositionSource.mapPosition )
            mapCanvas.jumpTo( screenPt )
          }
        }
      }
    }
  }

  Loader {
    id: activeLayerPanelLoader
    active: false
    sourceComponent: activeLayerPanelComponent
  }

  Component {
    id: activeLayerPanelComponent

    MMListDrawer {
      id: activeLayerPanel

      drawerHeader.title: qsTr( "Choose Active Layer" )

      onClosed: activeLayerPanelLoader.active = false

      list.model: MM.RecordingLayersProxyModel {
        id: recordingLayersModel

        exceptedLayerIds: [ __activeProject.positionTrackingLayerId(), __activeProject.mapSketchesLayerId() ]
        model: MM.LayersModel {}
      }

      list.delegate: MMListDelegate {
        text: model.layerName

        leftContent: MMIcon {
          source: model.iconSource
        }

        rightContent: MMIcon {
          source: __style.doneCircleIcon
          visible: __activeLayer.layerId === model.layerId
        }

        onClicked: {
          __activeProject.setActiveLayer( recordingLayersModel.layerFromLayerId( model.layerId ) )
          activeLayerPanel.close()
        }
      }

      emptyStateDelegate: MMMessage {
        image: __style.negativeMMSymbolImage
        description: qsTr( "Could not find any editable layers in the project." )
        linkText: qsTr( "See how to enable digitizing in your project." )
        link: __inputHelp.howToEnableDigitizingLink
      }

      Connections {
        target: __activeProject

        function onProjectReloaded( qgsProject ) {
          recordingLayersModel.qgsProject = __activeProject.qgsProject
        }
      }
    }
  }

  Loader {
    id: moreToolsMenuLoader
    active: moreToolsButton.actionState === "menu"
    sourceComponent: moreToolsMenuComponent
  }

  Component {
    id: moreToolsMenuComponent

    MMListDrawer {
      id: moreToolsMenu

      drawerHeader.title: qsTr("More options")

      list.model: ObjectModel {

        MMListDelegate {
          text: qsTr( "Split geometry" )
          leftContent: MMIcon { source: __style.splitGeometryIcon }

          visible: internal.splitGeometryButtonVisible

          onClicked: {
            root.toggleSplitting()
            moreToolsMenu.close()
          }
        }

        MMListDelegate {
          text: qsTr( "Add part" )
          leftContent: MMIcon { source: __style.plusIcon }

          visible: internal.addPartButtonVisible

          onClicked: {
            root.toggleAddPart()
            moreToolsMenu.close()
          }
        }

        MMListDelegate {
          text: qsTr( "Redraw geometry" )
          leftContent: MMIcon { source: __style.redrawGeometryIcon }

          visible: internal.redrawGeometryButtonVisible

          onClicked: {
            root.toggleRedraw()
            moreToolsMenu.close()
          }
        }

        MMListDelegate {
          text: qsTr("Streaming mode")

          visible: internal.streamingModeButtonVisible

          leftContent: MMIcon { source: __style.streamingIcon }
          rightContent: MMBadge {
            text: qsTr( "Active" )
            visible: root.isStreaming
          }

          hasLine: false

          onClicked: {
            root.openStreamingPanel()
            moreToolsMenu.close()
          }
        }
      }
    }
  }


  Loader {
    id: multiEditLoader

    anchors.fill: mapCanvas

    active: root.state === "multiSelect"

    sourceComponent: multiEditComponent
  }

  Component {
    id: multiEditComponent

    Item {
      property alias manager: multiEditManager

      MM.MultiEditManager {
        id: multiEditManager

        mapSettings: mapCanvas.mapSettings
      }

      MMHighlight {
        id: multiEditHighlight

        height: mapCanvas.height
        width: mapCanvas.width
        visible: root.state === "multiSelect"

        markerType: MMHighlight.MarkerTypes.Circle
        mapSettings: mapCanvas.mapSettings
        geometry: multiEditManager.geometry
      }
    }
  }

  Loader {
    id: sketchesLoader

    anchors.fill: mapCanvas

    active: root.state === "sketch"

    sourceComponent: sketchesComponent
  }

  Component {
    id: sketchesComponent

    Item {
      property alias controller: sketchingController

      MM.MapSketchingController {
        id: sketchingController

        mapSettings: mapCanvas.mapSettings

        onSketched: UsageReportController.trackFeature( "map_sketching" )
      }

      MMHighlight {
        id: sketchesHighlight

        height: mapCanvas.height
        width: mapCanvas.width

        lineColor: sketchingController.eraserActive ? "red" : sketchingController.activeColor
        lineWidth: sketchingController.eraserActive ? MMHighlight.LineWidths.Narrow : MMHighlight.LineWidths.Normal

        mapSettings: mapCanvas.mapSettings
        geometry: sketchingController.highlightGeometry
      }
    }
  }

  MMDiscardGeometryChangesDialog {
    id: cancelEditDialog

    state: root.state

    onDiscardChanges: {
      recordingToolsLoader.item.discardChanges()
    }
  }

  MMSplittingFailedDialog {
    id: splittingFailedDialog
  }

  MM.Compass {
    id: deviceCompass

    // Android: the smoother fused rotation sensor (more power) only when the map rotation is used
    rotationSensorEnabled: AppSettings.mapRotationEnabled
  }

  // Rotates the map towards the target angle with easing (the remaining distance shrinks exponentially),
  // so changes of the target (e.g. device direction updates) result in a smooth movement.
  QtObject {
    id: mapRotator

    property bool active: false
    property real target: 0 // wanted rotation of the map in degrees
    property real tau: defaultTau // time constant of the easing in seconds, the higher the slower
    property real maxSpeed: defaultMaxSpeed // the map never rotates faster than this (degrees per second)

    readonly property real defaultTau: 0.15
    readonly property real defaultMaxSpeed: 720
    // follow-direction mode: slower easing, so the direction steps (3 degrees at least) blend into a smooth turn
    readonly property real headingUpTau: 0.35
    // slower start of the follow-direction mode, so the user sees where the map turns
    readonly property real headingUpStartMaxSpeed: 240
    readonly property int overscanWaitTime: 250 // milliseconds
    readonly property real doneAngle: 0.1 // the rotation is finished closer than this to the target (in degrees)
    readonly property real minStepAngle: 0.001 // smaller steps are not worth rotating the map (in degrees)

    // The rotation waits for the bigger picture only for a short time. When the rendering is slow (e.g. the map tiles
    // have to be downloaded), the map starts to rotate anyway, with the corners of the canvas empty for a while.
    property bool overscanWaitExpired: false

    property Timer overscanWait: Timer {
      interval: mapRotator.overscanWaitTime
      running: mapRotator.active && !mapCanvas.overscanReady

      onTriggered: mapRotator.overscanWaitExpired = true
    }

    property FrameAnimation frames: FrameAnimation {
      // the map is rotated when it is rendered big enough, otherwise the corners of the canvas would be empty
      running: mapRotator.active && ( mapCanvas.overscanReady || mapRotator.overscanWaitExpired )

      onTriggered: {
        let delta = ( mapRotator.target - mapCanvas.mapSettings.rotation ) % 360
        if ( delta > 180 ) delta -= 360
        else if ( delta <= -180 ) delta += 360

        let isDone = Math.abs( delta ) < mapRotator.doneAngle
        let step = delta
        if ( !isDone ) {
          step = delta * ( 1 - Math.exp( -frameTime / mapRotator.tau ) )

          let maxStep = mapRotator.maxSpeed * frameTime
          if ( Math.abs( step ) > maxStep ) step = step > 0 ? maxStep : -maxStep
        }

        // rotate around the position of the device if we are following its heading, otherwise around the center of the map.
        // Without a valid position (e.g. the GPS receiver was just lost) the screen position is NaN, the center is used.
        // screenPosition is QgsPointXY, rotate() needs a point
        let pivot = Qt.point( mapCanvas.width / 2, mapCanvas.height / 2 )
        let screenPos = mapPositionSource.screenPosition
        if ( root.headingUp && PositionKit.hasPosition && Number.isFinite( screenPos.x ) && Number.isFinite( screenPos.y ) ) {
          pivot = Qt.point( screenPos.x, screenPos.y )
        }
        // the last step is always applied, so the map ends exactly at the target (e.g. exactly at north)
        if ( isDone || Math.abs( step ) > mapRotator.minStepAngle ) mapCanvas.rotate( pivot, step )

        // Stopped when done, so nothing runs every frame; a new direction starts it again, see onDirectionChanged.
        // The slower start of the follow direction mode is over too, the next directions are followed at the
        // default maximal speed (otherwise the map would lag far behind the direction when the device turns quickly)
        if ( isDone ) {
          mapRotator.active = false
          mapRotator.maxSpeed = mapRotator.defaultMaxSpeed
        }
      }
    }

    onActiveChanged: {
      if ( !active ) overscanWaitExpired = false
    }

    function rotateTo( newTarget, newTau = mapRotator.defaultTau, newMaxSpeed = mapRotator.defaultMaxSpeed ) {
      target = newTarget
      tau = newTau
      maxSpeed = newMaxSpeed
      active = true
    }

    // nothing is started when the map already points to the north, so the map is not rendered again for no reason
    function rotateToNorth() {
      if ( mapCanvas.mapSettings.rotation !== 0 ) {
        rotateTo( 0 )
      }
      else {
        active = false
      }
    }
  }

  Connections {
    target: AppSettings

    function onMapRotationEnabledChanged( mapRotationEnabled ) {
      if ( !mapRotationEnabled ) {
        root.headingUp = false
        mapRotator.rotateToNorth()
      }
    }
  }

  Connections {
    target: __activeProject

    // the rotation is reset when a project is loaded, so the follow direction mode ends too
    function onProjectReloaded( qgsProject ) {
      root.headingUp = false
      mapRotator.rotateToNorth()
    }
  }

  Connections {
    target: PositionKit

    // without a position there is nothing to rotate around, the map stays where it is
    function onHasPositionChanged( hasPosition ) {
      if ( !hasPosition && root.headingUp ) {
        root.stopFollowingDirection()
        __notificationModel.addError( qsTr( "GPS currently unavailable" ) )
      }
    }
  }

  Connections {
    target: positionDirectionSource

    function onDirectionChanged() {
      if ( root.headingUp && positionDirectionSource.hasDirection ) {
        // the direction source already ignores small changes (compass is noisy), the easing of the rotator does the rest
        mapRotator.target = -positionDirectionSource.direction
        mapRotator.tau = mapRotator.headingUpTau
        mapRotator.active = true
      }
    }
  }

  MM.MapPosition {
    id: mapPositionSource

    mapSettings: mapCanvas.mapSettings
    positionKit: PositionKit
    onScreenPositionChanged: root.updatePosition()
  }

  MM.PositionDirection {
    id: positionDirectionSource

    positionKit: PositionKit
    compass: deviceCompass
  }

  Component {
    id: recordingToolsComponent

    MMRecordingTools {
      anchors.fill: parent

      map: mapCanvas
      positionMarkerComponent: positionMarker
      recordingMapTool.centeredToGPS: root.centeredToGPS
      recordingMapTool.draftStage: root.state === "edit" ? DraftStage.GeometryEdit : DraftStage.GeometryCapture

      activeFeature: root.state === "edit" ? internal.featurePairToEdit.feature : __inputUtils.emptyFeature()

      onCanceled: {
        internal.featurePairToEdit = null
        root.hideInfoTextMessage()

        if ( root.state === "record" )
        {
          root.recordingCanceled()
        }
        else if ( root.state === "edit" )
        {
          root.editingGeometryCanceled()
        }
        else if ( root.state === "recordInLayer" )
        {
          root.recordInLayerFeatureCanceled()
        }

        root.state = "view"
      }

      onDone: function( featureLayerPair ) {
        internal.featurePairToEdit = null
        root.hideInfoTextMessage()

        if ( root.state === "record" )
        {
          root.recordingFinished( featureLayerPair )
        }
        else if ( root.state === "edit" )
        {
          root.editingGeometryFinished( featureLayerPair )
        }
        else if ( root.state === "recordInLayer" )
        {
          root.recordInLayerFeatureFinished( featureLayerPair )
        }

        root.state = "view"
      }
    }
  }

  Component {
    id: stakeoutToolsComponent

    MMStakeoutTools {
      anchors.fill: parent

      map: mapCanvas
      mapExtentOffset: root.mapExtentOffset

      target: internal.stakeoutTarget
    }
  }

  Component {
    id: measurementToolsComponent

    MMMeasurementTools {
      anchors.fill: parent

      map: mapCanvas
      positionMarkerComponent: positionMarker
      onFinishMeasurement: root.finishMeasure()
    }
  }

  Component {
    id: splittingToolsComponent

    MMSplittingTools {
      anchors.fill: parent

      map: mapCanvas
      featureToSplit: internal.featurePairToEdit

      onDone: function (success) {
        internal.featurePairToEdit = null
        // close all feature forms, show banner if it went fine or not
        root.hideInfoTextMessage()

        if ( success )
        {
          __notificationModel.addSuccess( qsTr( "Splitting done successfully" ) )
        }
        else
        {
          splittingFailedDialog.open()
        }


        root.splittingFinished()

        root.state = "view"
      }

      onCanceled: {
        internal.featurePairToEdit = null
        // go back to feature form
        root.hideInfoTextMessage()

        root.splittingCanceled()

        root.state = "view"
      }
    }
  }

  Connections {
    target: mapCanvas.mapSettings
    function onExtentChanged() {
      scaleBar.show()
    }
  }


  Connections {
    target: mapCanvas.mapSettings
    function onScaleChanged() {
      if ( recordingToolsLoader.active ) {
        recordingToolsLoader.item.recordingMapTool.collectVertices()
      }
    }
  }

  Connections {
    target: __activeProject

    function onStartPositionTracking() {

      if ( !tracking.active )
      {
        root.setTracking( true )
      }
    }
  }

  QtObject {
    id: internal
    // private properties - not accessible by other components

    property var featurePairToEdit // we are editing geometry of this feature layer pair
    property bool isSpatialLayer: __inputUtils.isSpatialLayer( __activeLayer.vectorLayer )
    property bool isPointLayer: __inputUtils.isPointLayer( __activeLayer.vectorLayer )
    property bool isMultiPartLayer: __inputUtils.isMultiPartLayer( __activeLayer.vectorLayer )

    // visibility of buttons in "more" menu
    property bool splitGeometryButtonVisible: !internal.isPointLayer && !root.isStreaming && root.state === "edit"
    property bool addPartButtonVisible: internal.isMultiPartLayer && !root.isStreaming && isInRecordState
    property bool redrawGeometryButtonVisible: root.state === "edit"
    property bool streamingModeButtonVisible: !internal.isPointLayer || internal.isMultiPartLayer

    property var extentBeforeStakeout // extent that we return to once stakeout finishes
    property bool centeredToGPSBeforeStakeout
    property var stakeoutTarget

    property bool isInRecordState: root.state === "record" || root.state === "recordInLayer" || root.state === "edit"

    // bottomMapButtonsMargin represents distance between toolbar and the bottom of the map buttons (gps and accuracy)
    // in case the toolbar has the overlaying "record" button, we need to move these two buttons a little higher
    property real bottomMapButtonsMargin: {
      let mapDrawersOffset = root.mapExtentOffset
      let mapMinMargin = __style.mapButtonsMargin
      let toolbarRequiredOffset = 0

      if ( root.state !== "view" && __inputUtils.isLineLayer( __activeLayer.vectorLayer ) ) {
        toolbarRequiredOffset = 16 * __dp
      }

      return mapDrawersOffset + mapMinMargin + toolbarRequiredOffset
    }
  }

  function record() {
    state = "record"
  }

  function recordInLayer( layer, parentpair ) {
    __activeProject.setActiveLayer( layer )
    root.centerToPair( parentpair )
    state = "recordInLayer"
  }

  //! Resumes digitizing a new feature that was interrupted mid-capture
  function resumeRecording( layer, geometry ) {
    __activeProject.setActiveLayer( layer )
    state = "record"

    if ( !geometry.isNull ) {
      // record state turns on GPS follow (autolock), which would move the map away from the resumed geometry
      root.centeredToGPS = false

      let mapGeometry = __inputUtils.transformGeometryToMapWithLayer( geometry, layer, mapCanvas.mapSettings )
      __inputUtils.setExtentToGeom( mapGeometry, mapCanvas.mapSettings )
    }

    // recordingToolsLoader only becomes active once state == "record" takes effect
    Qt.callLater( function() {
      if ( recordingToolsLoader.item ) {
        recordingToolsLoader.item.recordingMapTool.resumeCapture( geometry )
      }
    } )
  }

  function edit( featurepair ) {
    __activeProject.setActiveLayer( featurepair.layer )
    root.centerToPair( featurepair )
    root.showInfoTextMessage( qsTr( "Select some point to start editing the geometry" ) )

    internal.featurePairToEdit = featurepair
    state = "edit"

    // force a redraw - canvas may not have repainted while covered by the form
    mapCanvas.refresh()
  }

  function toggleRedraw() {
    redraw(internal.featurePairToEdit)
  }

  function redraw( featurepair ) {
    __activeProject.setActiveLayer( featurepair.layer )
    root.centerToPair( featurepair )
    root.showInfoTextMessage( qsTr( "Record new geometry for the feature" ) )

    // clear feature geometry
    internal.featurePairToEdit = __inputUtils.changeFeaturePairGeometry( featurepair, __inputUtils.emptyGeometry() )

    // You should be already in state == "edit"
    if ( recordingToolsLoader.active ) {
      recordingToolsLoader.item.recordingMapTool.state = MM.RecordingMapTool.Record
    }
  }

  function toggleAddPart() {
    addPart( internal.featurePairToEdit )
  }

  function addPart( featurepair) {
    if ( featurepair )
    {
      __activeProject.setActiveLayer( featurepair.layer )
      internal.featurePairToEdit = featurepair
    }
    root.showInfoTextMessage( qsTr( "Add new part to the geometry" ) )


    // You should be already in state == "edit"
    if ( recordingToolsLoader.active ) {
      recordingToolsLoader.item.recordingMapTool.startDigitizingNewPart()
    }
  }

  function toggleSplitting() {
    split(internal.featurePairToEdit)
  }

  function split( featurepair ) {
    root.centerToPair( featurepair )

    internal.featurePairToEdit = featurepair
    state = "split"
  }

  function stakeout( featurepair ) {
    internal.extentBeforeStakeout = mapCanvas.mapSettings.extent
    internal.centeredToGPSBeforeStakeout = root.centeredToGPS
    root.centeredToGPS = true
    internal.stakeoutTarget = featurepair
    state = "stakeout"
    UsageReportController.trackFeature( "stakeout" )
  }

  function measure() {
    state = "measure"
  }

  function startMultiSelect( featurepair ) {
    state = "multiSelect"
    multiEditManager.initialize( featurepair )
  }

  function finishMultiSelect() {
    state = "view"
  }

  function toggleStreaming() {
    // start/stop the streaming mode
    if ( recordingToolsLoader.active ) {
      recordingToolsLoader.item.toggleStreaming()
    }
  }

  function stopStakeout() {
    state = "view"

    // go back to state before starting stakeout
    root.highlightPair( internal.stakeoutTarget )
    mapCanvas.mapSettings.extent = internal.extentBeforeStakeout
    root.centeredToGPS = internal.centeredToGPSBeforeStakeout
  }

  function finishMeasure() {
    state = "view"
  }

  function centerToPair( pair ) {
    __inputUtils.setExtentToFeature( pair, mapCanvas.mapSettings )
  }

  function jumpToHighlighted() {
    if ( __inputUtils.isEmptyGeometry( identifyHighlight.geometry ) )
      return

    if ( root.identifyLocation !== null )
    {
      // when identifying with a point on the map, we preserve scale and may only pan
      const screenPt = __inputUtils.whereToPanWhenIdentifying( identifyHighlight.geometry, mapCanvas.mapSettings, root.mapExtentOffset, __style.safeAreaTop, root.identifyLocation )
      if ( Number.isNaN( screenPt.x ) || Number.isNaN( screenPt.y ) )
        return

      // the map moves to the feature, the follow direction mode ends (see stopFollowingDirection),
      // following the position goes on, so the map goes back to it when the feature is closed
      root.stopFollowingDirection()
      mapCanvas.jumpTo( screenPt )
    }
    else
    {
      // When identifying by picking from feature list, we zoom to the geometry. In the follow direction mode,
      // following of the position ends too, otherwise the map would jump back to the position when the feature
      // is closed. The rotation is kept.
      if ( root.headingUp ) {
        root.stopFollowingDirection()
        root.centeredToGPS = false
      }

      const extent = __inputUtils.drawerCompensatedExtent( identifyHighlight.geometry, mapCanvas.mapSettings, root.mapExtentOffset )
      mapCanvas.jumpToExtent( extent )
    }
  }

  // Ends the follow direction mode, the rotation of the map is kept. Used when the map moves away from the position,
  // the map would keep rotating around the position, which can be far outside of the screen.
  function stopFollowingDirection() {
    if ( root.headingUp ) {
      root.headingUp = false
      mapRotator.active = false
    }
  }

  function highlightPair( pair ) {
    let geometry = __inputUtils.extractGeometry( pair )
    identifyHighlight.geometry = __inputUtils.transformGeometryToMapWithLayer( geometry, pair.layer, mapCanvas.mapSettings )
  }

  function hideHighlight() {
    identifyHighlight.geometry = __inputUtils.emptyGeometry()
    updatePosition()
  }

  function centerToPosition( animate = false ) {
    if ( PositionKit.hasPosition ) {
      if ( animate )
      {
        let screenPt = mapCanvas.mapSettings.coordinateToScreen( mapPositionSource.mapPosition )
        mapCanvas.jumpTo( screenPt )
      }
      else
      {
        mapCanvas.mapSettings.setCenter( mapPositionSource.mapPosition )
      }
    }
    else {
      __notificationModel.addWarning( qsTr( "GPS currently unavailable." ) )
    }
  }

  function isPositionOutOfExtent() {
    // allow cursor movement within the central 20% of the map canvas
    return ( ( mapPositionSource.screenPosition.x < mapCanvas.width * 0.4 ) ||
            ( mapPositionSource.screenPosition.y < mapCanvas.height * 0.4 ) ||
            ( mapPositionSource.screenPosition.x > mapCanvas.width * 0.6 ) ||
            ( mapPositionSource.screenPosition.y > mapCanvas.height * 0.6 )
            )
  }

  function updatePosition() {
    if ( ! root.centeredToGPS )
      return

    switch ( root.state ) {
      case "record":
      case "recordInLayer":
      case "edit":
      case "split": {
        root.centerToPosition( false )
        break
      }

      case "multiSelect":
      case "view": {
        // While a feature is highlighted we want to keep it visible in the map extent
        // so in that case we skip centering to position
        if ( !__inputUtils.isEmptyGeometry( identifyHighlight.geometry ) )
        {
          break
        }

        if ( root.isPositionOutOfExtent() )
        {
          root.centerToPosition( true )
        }
        break
      }

      case "stakeout": {
        mapCanvas.mapSettings.extent = __inputUtils.stakeoutPathExtent( mapPositionSource,
                                                                        internal.stakeoutTarget,
                                                                        mapCanvas.mapSettings,
                                                                        mapExtentOffset )
        break
      }

      case "inactive": {
        break
      }
    }
  }

  function refreshMap() {
    // Request map repaint
    mapCanvas.refresh()
  }

  function clear() {
    // clear all previous references to old project (if we don't clear references to the previous project,
    // highlights may end up with dangling pointers to map layers and cause crashes)

    identifyHighlight.geometry = __inputUtils.emptyGeometry()
  }

  function setTracking( shouldTrack ) {
    if ( shouldTrack ) {
      if ( root.trackingManager ) {
        root.trackingManager.tryAgain()
      }
      else {
        tracking.active = true
      }
    }
    else {
      trackingManager?.commitTrackedPath()
      tracking.active = false
    }
  }

  function showInfoTextMessage( message ) {
    hideInfoTextMessage()

    mapBlurInfoBoxHorizontal.text = message
    mapBlurInfoBoxVertical.text = message

    if ( mapBlurInfoBoxHorizontalGroup.useHorizontalInfoBox ) {
      mapBlurInfoBoxHorizontal.show()
    }
    else {
      mapBlurInfoBoxVertical.show()
    }
  }

  function hideInfoTextMessage() {
    mapBlurInfoBoxVertical.hide()
    mapBlurInfoBoxHorizontal.hide()
  }
}
