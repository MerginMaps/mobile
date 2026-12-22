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

  drawerHeader.title: qsTr( "More options" )

  onClosed: {
    closeTimer.stop()
    copyDelegate.state = ""
    parent.focus = true
  }

  drawerContent: MMComponents.MMListDelegate {
    id: copyDelegate

    width: parent.width

    text: qsTr( "Copy value" )
    hasLine: false

    leftContent: MMComponents.MMIcon {
      id: copyIcon

      source: __style.cloneIcon
    }

    states: State {
      name: "copied"

      PropertyChanges {
        copyDelegate.text: qsTr( "Value copied" )
        copyDelegate.enabled: false
        copyIcon.source: __style.doneCircleIcon
      }
    }

    onClicked: {
      __inputUtils.copyToClipboard( root.value )
      state = "copied"
      closeTimer.start()
    }
  }

  Timer {
    id: closeTimer

    interval: 500
    onTriggered: root.close()
  }
}
