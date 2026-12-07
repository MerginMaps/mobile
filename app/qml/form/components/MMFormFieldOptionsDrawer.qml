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
 * Options of a form field, opened by long press on a field the user can't edit
 */
MMComponents.MMDrawer {
  id: root

  property string value

  property bool valueCopied: false

  drawerHeader.title: qsTr( "More options" )

  drawerContent: MMComponents.MMListDelegate {
    width: parent.width

    text: root.valueCopied ? qsTr( "The value was copied to clipboard" ) : qsTr( "Copy value" )
    hasLine: false
    enabled: !root.valueCopied

    leftContent: MMComponents.MMIcon {
      source: root.valueCopied ? __style.doneCircleIcon : __style.cloneIcon
    }

    onClicked: {
      __inputUtils.copyToClipboard( root.value )
      root.valueCopied = true
      closeTimer.start()
    }
  }

  Timer {
    id: closeTimer

    interval: 1500
    onTriggered: root.close()
  }
}
