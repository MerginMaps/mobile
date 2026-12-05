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
import "./audio" as MMAudioComponents

/*
 * Recording indicator for the feature form header.
 * Tapping it goes to the field, the button pauses or resumes the recording.
 */

Rectangle {
  id: root

  property real duration: 0 // milliseconds
  property bool isPaused: false

  signal clicked()
  signal pauseResumeClicked()

  // e.g. when another field asks to record
  function nudge() {
    nudgeAnimation.restart()
  }

  // the round button on the right needs less room to look even with the disc on the left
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

    MMAudioComponents.MMRecordingMarks {
      anchors.verticalCenter: parent.verticalCenter

      spacing: parent.spacing
      isPaused: root.isPaused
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
