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
 * Who signed the signature and when, a long username is elided and the date is always shown whole.
 */

Row {
  id: root

  property string username
  property date dateTime

  MMComponents.MMText {
    width: Math.max( 0, Math.min( implicitWidth, root.width - dateText.implicitWidth ) )

    text: root.username
    font: __style.p6
    color: __style.mediumGreyColor
  }

  MMComponents.MMText {
    id: dateText

    text: " - " + root.dateTime.toLocaleString( Qt.locale(), "d MMM yyyy, HH:mm" )
    font: __style.p6
    color: __style.mediumGreyColor
  }
}
