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

import mm 1.0 as MM

//
// MapCanvas QML object is a utility class for rendering map layers and handling user interaction
//

Item {
  id: mapRoot

  // Clicked signal is sent 350ms after click (to avoid mixing it with double click)
  signal clicked( point p )

  signal longPressed( point p )

  signal doubleClicked( point p )

  signal wheelTurned( point p, double angle )

  signal dragged( point oldPoint, point newPoint )

  signal dragReleased( point p )

  // userInteractedWithMap signal is sent each time user pans/zooms the map
  signal userInteractedWithMap()

  // the fingers started to rotate the map
  signal rotationStarted()

  // when false, the map can not be rotated by the user
  property bool rotationEnabled: true

  // pinch gesture (zoom) does not end following of the position when this is set
  property bool pinchKeepsFollowing: false

  // the fingers started to rotate the map, but not enough to rotate it yet. It is time to prepare the rendering.
  property bool rotationPreparing: false

  property alias mapSettings: mapRenderer.mapSettings
  property alias isRendering: mapRenderer.isRendering
  property alias overscan: mapRenderer.overscan
  readonly property alias overscanReady: mapRenderer.overscanReady
  property alias rotationRenderThreshold: mapRenderer.rotationRenderThreshold
  property alias renderAfterBreak: mapRenderer.renderAfterBreak

  // Requests map redraw
  function refresh() {
    mapRenderer.clearCache()
    mapRenderer.refresh()
  }

  // Animates movement of map canvas from the current center to newPos.
  function jumpTo( newPos )
  {
    console.log( "Map jumps to", newPos )
    rendererPrivate.freeze('jumpTo')

    let newPosMapCRS = mapRenderer.mapSettings.screenToCoordinate( newPos )
    let oldPosMapCRS = mapRenderer.mapSettings.center

    // Disable animation until initial position is set
    jumpAnimator.enabled = false
    jumpAnimator.startX = oldPosMapCRS.x
    jumpAnimator.startY = oldPosMapCRS.y
    jumpAnimator.endX = newPosMapCRS.x
    jumpAnimator.endY = newPosMapCRS.y

    jumpAnimator.percentage = 0
    jumpAnimator.enabled = true
    jumpAnimator.percentage = 100
    rendererPrivate.unfreeze('jumpTo')
  }

  function jumpToExtent( newExtent )
  {
    rendererPrivate.freeze('jumpTo')

    // extent (not visibleExtent) is used as it is not affected by the map rotation
    const oldExtent = mapRenderer.mapSettings.extent

    // Disable animation until initial position is set
    jumpExtentAnimator.enabled = false
    jumpExtentAnimator.startMinX = oldExtent.xMinimum
    jumpExtentAnimator.startMinY = oldExtent.yMinimum
    jumpExtentAnimator.startMaxX = oldExtent.xMaximum
    jumpExtentAnimator.startMaxY = oldExtent.yMaximum
    jumpExtentAnimator.endMinX = newExtent.xMinimum
    jumpExtentAnimator.endMinY = newExtent.yMinimum
    jumpExtentAnimator.endMaxX = newExtent.xMaximum
    jumpExtentAnimator.endMaxY = newExtent.yMaximum

    jumpExtentAnimator.percentage = 0
    jumpExtentAnimator.enabled = true
    jumpExtentAnimator.percentage = 100
    rendererPrivate.unfreeze('jumpTo')
  }

  function zoom( center, scale )
  {
    mapRenderer.zoom( center, scale )
  }

  function pan( oldPos, newPos )
  {
    mapRenderer.pan( oldPos, newPos )
  }

  // Rotates the map by angle (in degrees, clockwise) around the center (screen point)
  function rotate( center, angle )
  {
    mapRenderer.rotate( center, angle )
  }

  Item {
    id: jumpAnimator

    property double startX
    property double startY
    property double endX
    property double endY
    property double percentage: 0

    readonly property double azimuth: Math.atan2( startX - endX, startY - endY )
    readonly property double distance: Math.sqrt( ( startX - endX ) * ( startX - endX ) + ( startY - endY ) * ( startY - endY ) )

    Behavior on percentage {
      NumberAnimation {
        easing.type: Easing.OutQuart
        duration: 500
      }
      enabled: jumpAnimator.enabled
    }

    onPercentageChanged: {
      if ( enabled ) {
        let tmpX = startX - percentage * 0.01 * distance * Math.sin( azimuth )
        let tmpY = startY - percentage * 0.01 * distance * Math.cos( azimuth )
        mapRenderer.mapSettings.center = mapRenderer.mapSettings.toQgsPoint( Qt.point( tmpX, tmpY ) )
      }
    }
  }

  Item {
    id: jumpExtentAnimator

    property double startMinX
    property double startMinY
    property double startMaxX
    property double startMaxY
    property double endMinX
    property double endMinY
    property double endMaxX
    property double endMaxY
    property double percentage: 0

    Behavior on percentage {
      NumberAnimation {
        easing.type: Easing.OutQuart
        duration: 500
      }
      enabled: jumpExtentAnimator.enabled
    }

    onPercentageChanged: {
      if ( jumpExtentAnimator.enabled ) {
        const tmpMinX = startMinX - percentage * 0.01 * ( startMinX - endMinX )
        const tmpMinY = startMinY - percentage * 0.01 * ( startMinY - endMinY )
        const tmpMaxX = startMaxX - percentage * 0.01 * ( startMaxX - endMaxX )
        const tmpMaxY = startMaxY - percentage * 0.01 * ( startMaxY - endMaxY )

        mapRenderer.mapSettings.extent = __inputUtils.extentFromMinMax( tmpMinX, tmpMinY, tmpMaxX, tmpMaxY )
      }
    }
  }

  MM.MapCanvasMap {
    id: mapRenderer

    width: mapRoot.width
    height: mapRoot.height

    freeze: false

    QtObject {
      id: rendererPrivate

      property var _freezeMap: ({})

      function freeze( id ) {
        _freezeMap[ id ] = true
        mapRenderer.freeze = true
      }

      function unfreeze( id ) {
        delete _freezeMap[ id ]
        mapRenderer.freeze = Object.keys( _freezeMap ).length !== 0
      }

      // normalizes angle (in degrees) to (-180, 180]
      function normalizeAngle( angle ) {
        let a = angle % 360
        if ( a > 180 ) return a - 360
        if ( a <= -180 ) return a + 360
        return a
      }

      // the snap to north only vibrates (no sound), when the user allowed the vibration
      function vibrationEnabled() {
        return AppSettings.hapticsType === AppSettings.HapticsVibration || AppSettings.hapticsType === AppSettings.HapticsVibrationSound
      }

      // gets the haptic hardware ready, so the tap at north is not delayed
      function prepareVibration() {
        if ( !vibrationEnabled() ) return

        if ( __iosUtils.isIos ) {
          __iosUtils.prepareImpactFeedback()
        }
      }

      function vibrate() {
        if ( !vibrationEnabled() ) return

        if ( __androidUtils.isAndroid ) {
          __androidUtils.vibrate()
        }
        else if ( __iosUtils.isIos ) {
          __iosUtils.impactFeedback()
        }
      }

      function vectorDistance( a, b ) {
        return Math.sqrt( Math.pow( b.x - a.x, 2 ) + Math.pow( b.y - a.y, 2 ) )
      }
    }
  }

  PinchArea {
    id: pinchArea

    property string freezeId: 'pinch'

    // rotation (in degrees) the fingers have to travel before the map starts to rotate,
    // so that a regular zoom does not rotate the map by accident
    readonly property real rotationThreshold: 10

    // when the fingers rotate the map this close to north (in degrees), it snaps to it and sticks there...
    readonly property real northSnapAngle: 4
    // ... until the fingers rotate further than this from north (hysteresis, no repeated snaps around north)
    readonly property real northReleaseAngle: 10
    // after leaving north, the map makes up for the lag behind the fingers by this fraction of the fingers' movement
    // (0.5: the map turns 1.5x faster than the fingers until it is aligned with them)
    readonly property real northCatchUpRate: 0.5

    // when the fingers rotate this much (in degrees), the map is rendered bigger for the rotation (it takes some time)
    readonly property real rotationPrepareAngle: 3

    // rotation as requested by the fingers, i.e. not affected by the snapping to north
    property real fingersRotation: 0
    property real previousPinchRotation: 0
    property bool isRotating: false
    // the map is held at north by the snap
    property bool snappedToNorth: false
    // the snap is possible only after the fingers were clearly away from north, so a gesture
    // starting at north does not snap (and vibrate) right away
    property bool northSnapArmed: false
    // after leaving north, the map lags behind the fingers by this angle (in degrees), see northCatchUpRate
    property real northCatchUp: 0

    anchors.fill: parent

    onPinchStarted: {
      console.log( "Map pinch started" )
      if ( !mapRoot.pinchKeepsFollowing ) mapRoot.userInteractedWithMap()
      rendererPrivate.freeze( freezeId )
      if ( mapRoot.rotationEnabled ) rendererPrivate.prepareVibration()

      isRotating = false
      mapRoot.rotationPreparing = false
    }

    onPinchFinished: {
      console.log( "Map pinch finished" )
      rendererPrivate.unfreeze( freezeId )
      mapRoot.rotationPreparing = false
    }

    onPinchUpdated: function ( pinch ) {
      mapRenderer.pan( pinch.center, pinch.previousCenter )
      mapRenderer.zoom( pinch.center, pinch.previousScale / pinch.scale )

      if ( !mapRoot.rotationEnabled ) return

      if ( !mapRoot.rotationPreparing && Math.abs( pinch.rotation ) > rotationPrepareAngle ) mapRoot.rotationPreparing = true

      if ( !isRotating && Math.abs( pinch.rotation ) > rotationThreshold ) {
        isRotating = true
        fingersRotation = mapRenderer.mapSettings.rotation
        snappedToNorth = false
        northCatchUp = 0
        northSnapArmed = Math.abs( fingersRotation ) > northReleaseAngle
        previousPinchRotation = pinch.rotation
        mapRoot.rotationStarted()
      }

      if ( isRotating ) {
        rotateMap( pinch.center, pinch.rotation - previousPinchRotation )
        previousPinchRotation = pinch.rotation
      }
    }

    MouseArea {
      id: mouseArea

      property var initialPosition
      property var previousPosition

      property bool isDragging: false

      property string freezeId: 'drag'

      anchors.fill: parent
      enabled: !pinchArea.pinch.active

      // ignore touchpad scroll, listen only to the mouse wheel
      scrollGestureEnabled: false

      onPressed: function ( mouse ) {
        initialPosition = Qt.point( mouse.x, mouse.y )
        rendererPrivate.freeze( mouseArea.freezeId )

        dragDifferentiatorTimer.start()
      }

      onReleased: function ( mouse ) {
        let clickPosition = Qt.point( mouse.x, mouse.y )

        if ( clickDifferentiatorTimer.running ) {
          //
          // n-th click in a row (second, third,..)
          // this can be double click if it is in a reasonable
          // distance from the previous click
          //

          let isDoubleClick = false
          let previousTapPosition = clickDifferentiatorTimer.clickedPoint

          if ( previousTapPosition ) {
            let tapDistance = rendererPrivate.vectorDistance( clickPosition, previousTapPosition )
            isDoubleClick = tapDistance < mouseArea.drag.threshold
          }

          if ( isDoubleClick ) {
            // do not emit clicked signal when zooming
            clickDifferentiatorTimer.ignoreNextTrigger = true

            mapRoot.doubleClicked( Qt.point( mouse.x, mouse.y ) )
          }

          clickDifferentiatorTimer.restart()
        }
        else if ( !isDragging && !clickDifferentiatorTimer.ignoreNextTrigger )
        {
          // this is a simple click

          clickDifferentiatorTimer.clickedPoint = clickPosition
          clickDifferentiatorTimer.ignoreNextTrigger = false // just in case
          clickDifferentiatorTimer.start()
        }
        else
        {
          // this was a pressAndHold or a drag release

          clickDifferentiatorTimer.ignoreNextTrigger = false

          mapRoot.dragReleased( clickPosition )
        }

        previousPosition = null
        initialPosition = null
        isDragging = false

        rendererPrivate.unfreeze( mouseArea.freezeId )

        dragDifferentiatorTimer.stop()
      }

      onPressAndHold: function ( mouse ) {
        if ( !isDragging ) {
          mapRoot.longPressed( Qt.point( mouse.x, mouse.y ) )
        }

        clickDifferentiatorTimer.ignoreNextTrigger = true
      }

      onWheel: function ( wheel ) {
        mapRoot.wheelTurned( Qt.point( wheel.x, wheel.y), wheel.angleDelta.y )
      }

      // drag map canvas
      onPositionChanged: function ( mouse ) {
        let target = Qt.point( mouse.x, mouse.y )

        if ( !previousPosition ) {
          previousPosition = target
          initialPosition = target
          return
        }

        // we need to simulate natural scroll ~> revert movement on x and y
        let reverted_x = previousPosition.x - ( mouse.x - previousPosition.x )
        let reverted_y = previousPosition.y - ( mouse.y - previousPosition.y )

        mapRoot.dragged( previousPosition, Qt.point( reverted_x, reverted_y ) )

        previousPosition = target

        if ( !isDragging ) {
          // do not compute if we are already dragging

          let dragDistance = rendererPrivate.vectorDistance( initialPosition, target )

          if ( dragDistance > Application.styleHints.startDragDistance ) {
            // Drag distance threshold is hit, this is dragging!
            isDragging = true
          }

          if ( !dragDifferentiatorTimer.running ) {
            // User is panning the map for too long (timer already elapsed), this is dragging now!
            isDragging = true
          }

          if ( isDragging ) {
            // do not emit click after drag

            clickDifferentiatorTimer.stop()
            clickDifferentiatorTimer.ignoreNextTrigger = false
          }
        }
      }

      onIsDraggingChanged: {
        console.log( "Map dragging:", isDragging )
        if ( isDragging ) {
          mapRoot.userInteractedWithMap()
        }
      }

      onCanceled: {
        // pinch took over
        previousPosition = null
        initialPosition = null
        isDragging = false

        rendererPrivate.unfreeze( mouseArea.freezeId )
        dragDifferentiatorTimer.stop()
      }

      Timer {
        id: clickDifferentiatorTimer

        property var clickedPoint
        property bool ignoreNextTrigger

        interval: Application.styleHints.mouseDoubleClickInterval

        onTriggered: {
          if ( !ignoreNextTrigger ) {
            mapRoot.clicked( clickedPoint )
          }
          ignoreNextTrigger = false
          clickedPoint = null
        }
      }

      Timer {
        id: dragDifferentiatorTimer

        interval: Application.styleHints.startDragTime
      }
    }

    function rotateMap( center, delta ) {
      fingersRotation = rendererPrivate.normalizeAngle( fingersRotation + delta )
      let northDistance = Math.abs( fingersRotation )

      if ( snappedToNorth ) {
        // held at north until the fingers pull clearly away
        if ( northDistance <= northReleaseAngle ) return
        snappedToNorth = false
        // the map leaves north from where it is (no jump) and catches up with the fingers, see below
        northCatchUp = fingersRotation
      }
      else if ( northSnapArmed && northDistance < northSnapAngle ) {
        snappedToNorth = true
        northSnapArmed = false
        northCatchUp = 0
        rendererPrivate.vibrate()
      }
      else if ( northCatchUp !== 0 ) {
        // the map turns a bit faster than the fingers until it is aligned with them again
        let catchUpStep = Math.min( Math.abs( northCatchUp ), Math.abs( delta ) * northCatchUpRate )
        northCatchUp -= Math.sign( northCatchUp ) * catchUpStep
      }

      if ( northDistance > northReleaseAngle ) northSnapArmed = true

      let target = snappedToNorth ? 0 : fingersRotation - northCatchUp
      // while catching up, the map never crosses north to the other side of the fingers
      if ( Math.sign( target ) !== Math.sign( fingersRotation ) ) target = 0
      mapRenderer.rotate( center, rendererPrivate.normalizeAngle( target - mapRenderer.mapSettings.rotation ) )
    }
  }
}
