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
 * Empty audio field, same as MMPhotoAttachment.
 */

Rectangle {
  id: root

  property bool hasRecordCapability: true

  signal recordClicked()
  signal chooseFromDeviceClicked()

  color: __style.polarColor
  radius: __style.radius20

  Row {
    anchors.centerIn: parent

    width: parent.width - 2 * __style.margin20
    height: parent.height - 2 * __style.margin20

    spacing: __style.spacing20

    AttachmentTile {
      width: ( parent.width - parent.spacing ) / 2
      visible: root.hasRecordCapability

      iconSource: __style.microphoneIcon
      text: qsTr( "Record audio" )

      onClicked: root.recordClicked()
    }

    AttachmentTile {
      width: root.hasRecordCapability ? ( parent.width - parent.spacing ) / 2 : parent.width

      iconSource: __style.audioFileIcon
      text: qsTr( "From device" )

      onClicked: root.chooseFromDeviceClicked()
    }
  }

  component AttachmentTile: Rectangle {
    id: tile

    property url iconSource
    property string text

    signal clicked()

    height: parent.height

    color: __style.lightGreenColor
    radius: root.radius

    Column {
      width: parent.width
      anchors.centerIn: parent
      spacing: __style.spacing10

      MMComponents.MMIcon {
        anchors.horizontalCenter: parent.horizontalCenter
        source: tile.iconSource
        color: root.enabled ? __style.forestColor : __style.mediumGreyColor
      }

      MMComponents.MMText {
        width: parent.width

        font: __style.p6
        text: tile.text

        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideMiddle

        visible: root.enabled
      }
    }

    MMComponents.MMSingleClickMouseArea {
      anchors.fill: parent
      onSingleClicked: tile.clicked()
    }
  }
}
