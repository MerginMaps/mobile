/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick

import "../../components" as MMComponents

/*
 * Recording indicator for the feature form header.
 * Shows that an audio field records while the user is on another tab or scrolled away.
 * Tapping it goes to the field, the button pauses or resumes the recording.
 * The recording is stopped in the field itself or by tapping the still-recording reminder.
 */

Rectangle {
  id: root

  property real duration: 0 // milliseconds
  property bool isPaused: false

  signal clicked()
  signal pauseResumeClicked()

  // draws attention to the indicator, e.g. when another field asks to record
  function nudge() {
    nudgeAnimation.restart()
  }

  // the round disc and button sit close to the rounded ends
  implicitWidth: contentRow.implicitWidth + __style.margin8 + __style.margin6
  implicitHeight: __style.row40

  radius: height / 2
  color: root.isPaused ? __style.lightGreenColor : __style.negativeColor

  MouseArea {
    anchors.fill: parent
    onClicked: root.clicked()
  }

  Row {
    id: contentRow

    anchors {
      left: parent.left
      leftMargin: __style.margin8
      verticalCenter: parent.verticalCenter
    }

    spacing: __style.margin8

    // same disc and dot as the recording field, see MMFormAudioViewer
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

      width: __style.margin12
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

    MMComponents.MMText {
      anchors.verticalCenter: parent.verticalCenter

      font: __style.t4
      color: internal.contentColor
      text: {
        const time = __inputUtils.formatDuration( root.duration, true )
        return root.isPaused ? qsTr( "Paused %1" ).arg( time ) : time
      }
    }

    MMComponents.MMRoundButton {
      anchors.verticalCenter: parent.verticalCenter

      implicitWidth: __style.icon32
      implicitHeight: __style.icon32

      bgndColor: root.isPaused ? __style.grassColor : __style.grapeColor
      bgndHoverColor: root.isPaused ? __style.forestColor : __style.earthColor
      iconColor: root.isPaused ? __style.forestColor : __style.polarColor
      iconSource: root.isPaused ? __style.playIcon : __style.pauseIcon

      onClicked: root.pauseResumeClicked()
    }
  }

  QtObject {
    id: internal

    property color contentColor: root.isPaused ? __style.earthColor : __style.grapeColor
  }

  SequentialAnimation {
    id: nudgeAnimation

    loops: 2

    NumberAnimation { target: root; property: "scale"; to: 1.1; duration: 150; easing.type: Easing.OutQuad }
    NumberAnimation { target: root; property: "scale"; to: 1; duration: 150; easing.type: Easing.InQuad }
  }
}
