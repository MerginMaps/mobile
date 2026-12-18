/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick
import QtQuick.Controls

Popup {
  id: root

  modal: true
  dim: false

  onOpened: console.log( "Popup opened:", root )
  onClosed: console.log( "Popup closed:", root )

  background: Rectangle {
    color: __style.polarColor
    radius: __style.radius20

    layer.enabled: true
    layer.effect: MMShadow {
      blurMax: 64
    }
  }
}
