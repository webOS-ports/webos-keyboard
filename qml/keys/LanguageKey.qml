/*
 * Copyright 2013 Canonical Ltd.
 * Copyright (C) 2015 Christophe Chapuis <chris.chapuis@gmail.com>
 * Copyright (C) 2015 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; version 3.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

import QtQuick 2.0

import keys 1.0

ActionKey {
    id: actionKey

    /* The reference's language key, as LunaCE has it: always there, one unit wide
       beside a one-unit symbol key (TabletKeymap::updateLanguageKey), a tap opens
       the emoji and holding it offers this language's layouts and the other
       enabled languages. It draws a smiley in the function keys' label grey, three
       quarters of the key's smaller side, where LunaCE greys an emoji image. */
    padding: 0

    visible: true
    weight: 1

    Canvas {
        id: face

        readonly property real __keyHeight: actionKey.height - 4 * UI.artScale
        width: Math.floor(Math.min(actionKey.width, __keyHeight) * 3 / 4)
        height: width
        anchors.centerIn: parent
        anchors.horizontalCenterOffset: actionKey.artCenterOffset
        anchors.verticalCenterOffset: -2 * UI.artScale

        readonly property color ink: UI.greyColor
        onInkChanged: requestPaint()
        onWidthChanged: requestPaint()

        onPaint: {
            var ctx = getContext("2d");
            var s = width, c = s / 2, line = Math.max(1.5, s * 0.07);
            ctx.reset();
            var dark = "#3c3c3c";   // the key under it, so the features read as cut out
            // the face, filled: LunaCE's is the emoji image with its yellow turned to this grey
            ctx.fillStyle = ink;
            ctx.beginPath();
            ctx.arc(c, c, c - 0.5, 0, 2 * Math.PI);
            ctx.fill();
            // the eyes
            ctx.fillStyle = dark;
            ctx.beginPath();
            ctx.arc(c - s * 0.17, c - s * 0.12, s * 0.065, 0, 2 * Math.PI);
            ctx.arc(c + s * 0.17, c - s * 0.12, s * 0.065, 0, 2 * Math.PI);
            ctx.fill();
            // the smile
            ctx.strokeStyle = dark;
            ctx.lineWidth = line;
            ctx.lineCap = "round";
            ctx.beginPath();
            ctx.arc(c, c + s * 0.04, s * 0.27, Math.PI * 0.12, Math.PI * 0.88);
            ctx.stroke();
        }
    }

    PressArea {
        anchors.fill: parent
        property bool isPressedAndHold: false
        onlyExclusive: true

        onKeyReleased: {
            if( !isPressedAndHold ) {
                UI.showEmojiPanel();
            }
            isPressedAndHold = false;
        }
        onKeyPressedAndHold: {
            UI.showLanguageKeyMenu(actionKey);
            isPressedAndHold = true;
        }
    }
}
