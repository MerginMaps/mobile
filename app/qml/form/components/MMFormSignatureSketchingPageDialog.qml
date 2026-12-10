/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import MMInput

import "../../components" as MMComponents

/*
 * Signature drawing editor for the signature field. Same as MMFormPhotoSketchingPageDialog, but the signature
 * is drawn with a guide line on a blank image, which MMFormSignatureEditor creates in the size of the canvas.
 */

Dialog {
  id: root

  property string photoUrl: ""
  property PhotoSketchingController controller
  readonly property bool isLandscape: width > height

  // asks for a blank image of the canvas size in pixels, again after rotating while nothing is drawn
  signal blankCanvasRequested( int width, int height )

  parent: Overlay.overlay
  width: parent.width
  height: parent.height
  anchors.centerIn: parent

  // prevents interaction with underlying content
  modal: true
  dim: false

  // the canvas spans the whole width in portrait
  leftPadding: 0
  rightPadding: 0

  background: Rectangle {
    color: __style.lightGreenColor
  }

  header: RowLayout {

    MMComponents.MMRoundButton {
      Layout.alignment: Qt.AlignVCenter
      Layout.topMargin: __style.pageMargins + __style.safeAreaTop
      Layout.leftMargin: __style.pageMargins + __style.safeAreaLeft

      onClicked: root.reject()
    }

    // keeps the undo button centered
    Item { Layout.fillWidth: true }

    MMComponents.MMRoundButton {
      iconSource: __style.undoIcon
      enabled: root.controller.canUndo

      Layout.alignment: Qt.AlignVCenter
      Layout.topMargin: __style.pageMargins + __style.safeAreaTop

      onClicked: root.controller.undo()
    }

    Item { Layout.fillWidth: true }

    MMComponents.MMRoundButton {
      iconSource: __style.checkmarkIcon
      iconColor: __style.forestColor
      bgndColor: __style.grassColor

      Layout.alignment: Qt.AlignVCenter
      Layout.topMargin: __style.pageMargins + __style.safeAreaTop
      Layout.rightMargin: __style.pageMargins + __style.safeAreaRight

      onClicked: {
        // nothing drawn, nothing to save
        if ( !root.controller.canUndo ) {
          root.reject()
          return
        }

        root.accept()
        root.controller.backupSketches( true )
      }
    }
  }

  contentItem: ColumnLayout {

    // centers the canvas vertically, together with the spacer below the hint text
    Item {
      Layout.fillHeight: true
    }

    Item {
      id: container

      // smaller margin in landscape leaves more height to the canvas
      readonly property real canvasTopMargin: root.isLandscape ? __style.margin8 : __style.margin20
      // width to height, square in portrait, wider in landscape
      readonly property real canvasRatio: root.isLandscape ? 2.5 : 1
      readonly property real fullWidthHeight: canvasTopMargin + width / canvasRatio

      Layout.fillWidth: true
      Layout.fillHeight: true
      Layout.preferredHeight: fullWidthHeight
      Layout.maximumHeight: fullWidthHeight

      Item {
        id: canvasArea

        property size requestedSize

        // full width, or as wide as the ratio allows when the height is limited, e.g. in landscape
        anchors.horizontalCenter: parent.horizontalCenter
        y: container.canvasTopMargin
        height: Math.min( container.height - container.canvasTopMargin, container.width / container.canvasRatio )
        width: height * container.canvasRatio

        onWidthChanged: Qt.callLater( requestBlankCanvas )
        onHeightChanged: Qt.callLater( requestBlankCanvas )

        Rectangle {
          // square corners under the image, which is shown with rounded ones
          x: canvas.drawingArea.x
          y: canvas.drawingArea.y
          width: canvas.drawingArea.width
          height: canvas.drawingArea.height

          color: __style.polarColor
        }

        MMSketchingCanvas {
          id: canvas

          anchors.fill: parent

          photoUrl: root.photoUrl
          controller: root.controller

          Rectangle {
            // guide line, not part of the saved image
            x: canvas.drawingArea.x + canvas.drawingArea.width * 0.1
            y: root.isLandscape ? canvas.drawingArea.y + canvas.drawingArea.height * 2 / 3 : canvas.drawingArea.y + canvas.drawingArea.height * 3 / 4

            width: canvas.drawingArea.width * 0.8
            height: 2 * __dp

            color: __style.mediumGreyColor
          }
        }

        // the blank image fills the canvas area, once something is drawn it is only scaled after rotating
        function requestBlankCanvas() {
          if ( root.controller.canUndo || width <= 0 || height <= 0 )
            return

          const pixelRatio = canvasArea.Screen.devicePixelRatio
          const size = Qt.size( Math.round( width * pixelRatio ), Math.round( height * pixelRatio ) )
          if ( size.width === requestedSize.width && size.height === requestedSize.height )
            return

          requestedSize = size
          root.blankCanvasRequested( size.width, size.height )
        }
      }
    }

    MMComponents.MMText {
      // keeps its space, so the canvas does not move
      opacity: root.controller.canUndo ? 0 : 1
      text: qsTr( "Draw your signature and confirm" )

      font: __style.p5
      color: __style.mediumGreyColor
      horizontalAlignment: Text.AlignHCenter

      Layout.fillWidth: true
      Layout.topMargin: __style.margin10
      Layout.bottomMargin: __style.margin10 + __style.safeAreaBottom
      Layout.leftMargin: __style.pageMargins + __style.safeAreaLeft
      Layout.rightMargin: __style.pageMargins + __style.safeAreaRight
    }

    Item {
      Layout.fillHeight: true
    }
  }

  // also covers closing with Android back or Escape
  onRejected: root.controller.clear()

  Connections {
    target: root.controller

    // e.g. after rotating with lines, which were then all undone
    function onCanUndoChanged() {
      Qt.callLater( canvasArea.requestBlankCanvas )
    }
  }
}
