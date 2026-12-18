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

import mm 1.0 as MM
import MMInput

import "../../components" as MMComponents

/*
 * Photo drawing editor for feature photos. Opens a new page for drawing on photos.
 * Uses similar approach as MMFeaturesListPageDrawer, we use Dialog instead of Page as we would need to use stackManager,
 * for adding this page.
 */

Dialog {
  id: root

  property string photoUrl: ""
  property PhotoSketchingController controller

  parent: Overlay.overlay
  width: parent.width
  height: parent.height
  anchors.centerIn: parent

  // prevents interaction with underlying content
  modal: true
  dim: false

  background: Rectangle {
    color: __style.lightGreenColor
  }

  header: RowLayout {

    MMComponents.MMRoundButton {
      id: backButton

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
      id: doneButton

      Layout.alignment: Qt.AlignVCenter
      Layout.topMargin: __style.pageMargins + __style.safeAreaTop
      Layout.rightMargin: __style.pageMargins + __style.safeAreaRight

      iconSource: __style.checkmarkIcon
      iconColor: __style.forestColor
      bgndColor: __style.grassColor

      onClicked: {
        root.accept()
        root.controller.backupSketches()
      }
    }
  }

  contentItem: ColumnLayout {

    Item {
      id: container
      Layout.fillWidth: true
      Layout.fillHeight: true
      Layout.leftMargin: __style.pageMargins + __style.safeAreaLeft
      Layout.rightMargin: __style.pageMargins + __style.safeAreaRight

      MMSketchingCanvas {
        anchors.fill: parent

        photoUrl: root.photoUrl
        controller: root.controller
      }
    }

    MMComponents.MMListSpacer { implicitHeight: __style.margin20 }

    MMComponents.MMColorPicker {
      colors: [__style.photoSketchingWhiteColor, __style.photoSketchingBlackColor, __style.photoSketchingBlueColor, __style.photoSketchingGreenColor, __style.photoSketchingYellowColor, __style.photoSketchingOrangeColor, __style.photoSketchingPinkColor]
      activeColor: root.controller.activeColor

      Layout.alignment: Qt.AlignHCenter
      Layout.maximumWidth: parent.width - ( 2 * __style.pageMargins + __style.safeAreaLeft + __style.safeAreaRight )
      Layout.bottomMargin: __style.pageMargins + __style.safeAreaBottom
      Layout.leftMargin: __style.pageMargins + __style.safeAreaLeft
      Layout.rightMargin: __style.pageMargins + __style.safeAreaRight

      onActiveColorChangeRequested: newColor => root.controller.activeColor = newColor
    }
  }

  // also covers closing with Android back or Escape
  onRejected: root.controller.clear()
}
