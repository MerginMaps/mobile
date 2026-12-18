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
import QtQuick.Shapes

import MMInput

import "../../components" as MMComponents

/*
 * Shows the image with the lines of a PhotoSketchingController on top and lets the user draw on it.
 * Used by MMFormPhotoSketchingPageDialog and MMFormSignatureSketchingPageDialog.
 */

Item {
  id: root

  required property PhotoSketchingController controller

  property string photoUrl: ""

  // the part covered by the image, lines can be drawn only there
  readonly property Item drawingArea: shape
  // items between the image and the drawn lines, e.g. the signature guide line
  property alias underlay: underlay.data

  MMComponents.MMPhoto {
    id: photo

    anchors.fill: parent

    photoUrl: root.photoUrl
    fillMode: Image.PreserveAspectFit
    // a recreated blank signature image keeps its path
    cache: false

    onPaintedWidthChanged: updateScaleRatio()
    onPaintedHeightChanged: updateScaleRatio()
    onStatusChanged: {
      if (status === Image.Ready) updateScaleRatio()
    }

    function updateScaleRatio() {
      if ( status === Image.Ready && sourceSize.width > 0 && sourceSize.height > 0 ) {
        root.controller.setPhotoScale( sourceSize.width / paintedWidth )
      }
    }
  }

  Item {
    id: underlay

    anchors.fill: shape
  }

  Shape {
    id: shape
    anchors.centerIn: parent
    width: photo.paintedWidth
    height: photo.paintedHeight
    property var shapePaths: []

    Component.onCompleted: {
      root.controller.redrawPaths()
    }

    Connections {
      target: root.controller

      function onPathUpdated( indexArray ) {
        for ( const index of indexArray ) {
          const modelData = root.controller.getPath(index)
          const stringArray = shape.data.toString().split(",")
          const firstIndex = stringArray.findIndex(element => element.toString().includes("QQuickShapePath"));
          const itemIndex =  firstIndex + index
          shape.data[itemIndex].modelData = modelData
        }
      }

      function onNewPathAdded( pathIndex ) {
        const modelData = root.controller.getPath( pathIndex );
        const newObject = shapePathComponent.createObject( shape, {
          modelData: modelData,
        });
        if ( newObject ) {
          shape.data.push( newObject )
          shape.shapePaths.push( newObject )
        }
      }

      function onLastPathRemoved() {
        const stringArray = shape.data.toString().split(",")
        stringArray.reverse()
        let itemReverseIndex = stringArray.findIndex( element => element.toString().includes("QQuickShapePath") )
        const itemIndex = shape.data.length - itemReverseIndex - 1
        removeItemByIndex( itemIndex )
      }

      function onPathsReset() {
        // we delete all the paths in Shape
        while ( shape.data.findIndex( element => element.toString().includes("QQuickShapePath") ) > -1 )
        {
          const itemIndex = shape.data.findIndex( element => element.toString().includes("QQuickShapePath") )
          removeItemByIndex( itemIndex )
        }
      }

      function removeItemByIndex( index ) {
        const removedItem = shape.data.splice( index, 1, ...shape.data.slice( index + 1 ) )
        const shapePathsIndex = shape.shapePaths.findIndex( element => element.toString() === removedItem.toString() )
        shape.shapePaths[shapePathsIndex].destroy()
        shape.shapePaths.splice( shapePathsIndex, 1 )
      }
    }

    PointHandler {
      id: pointHandler

      // a single handler, so newSketch() is always called before the first point of a line
      onActiveChanged: {
        if ( pointHandler.active ) {
          root.controller.newSketch()
        }
      }

      onPointChanged: {
        if ( !pointHandler.active ) {
          return
        }

        // the handler gets notified even when drag continues outside parent
        const position = pointHandler.point.position
        const outsideImageBounds = position.x > shape.width || position.x < 0 || position.y > shape.height || position.y < 0
        if ( outsideImageBounds ) {
          return
        }

        root.controller.addPoint( position )
      }
    }
  }

  Component {
    id: shapePathComponent

    ShapePath {
      id: shapePathElement
      required property var modelData

      strokeColor: modelData.color
      strokeWidth: root.controller.sketchWidth
      fillColor: __style.transparentColor
      startX: modelData.points[0]?.x ?? 0
      startY: modelData.points[0]?.y ?? 0

      PathPolyline {
        path: shapePathElement.modelData.points
      }
    }
  }
}
