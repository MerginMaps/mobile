/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick

import "../../../components" as MMComponents

/*
 * Microphone disc and blinking dot of a running recording, used in the audio field and in the form header.
 */

Row {
  id: root

  property bool isPaused: false

  Rectangle {
    anchors.verticalCenter: parent.verticalCenter

    width: __style.icon24
    height: width
    radius: width / 2

    color: root.isPaused ? __style.mediumGreenColor : __style.grapeColor

    MMComponents.MMIcon {
      anchors.centerIn: parent

      size: __style.icon16
      source: __style.microphoneSmallIcon
      color: __style.polarColor
    }
  }

  Rectangle {
    anchors.verticalCenter: parent.verticalCenter

    width: __style.icon24 / 2
    height: width
    radius: width / 2

    visible: !root.isPaused
    color: __style.grapeColor

    SequentialAnimation on opacity {
      running: root.visible && !root.isPaused
      loops: Animation.Infinite

      NumberAnimation { to: 0.3; duration: 600 }
      NumberAnimation { to: 1; duration: 600 }
    }
  }
}
