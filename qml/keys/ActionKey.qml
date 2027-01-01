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
import LunaNext.Common 0.1

CharKey {
    id: actionKeyRoot
    property string iconNormal: "transparent"
    property string iconShifted: "transparent"
    property string iconCapsLock: "transparent"

    pressed: actionkeyMouseArea.isPressed

    noMagnifier: true
    skipAutoCaps: true
    alignTextRight: false
    property int padding: UI.actionKeyPadding

    // Width comes from the row weight, as in the reference keymaps. padding is
    // kept only because a few layouts still set it; it no longer affects width.
    width: keyUnit * weight

    imgNormal: UI.imageBlackKey
    imgPressed: UI.imageBlackKeyPressed

    property string __icon: iconNormal

    // can be overwritten by keys
    property color colorNormal: "transparent"
    property color colorShifted: "transparent"
    property color colorCapsLock: "transparent"

    // fontSize can be overwritten when using the component, e.g. SymbolShiftKey uses smaller fontSize
    property string fontSize: UI.fontSize


    // was: Icon (the source is an image from the icons directory)
    Image {

        property color color;

        id: iconImage
        source: Qt.resolvedUrl("../images/" + UI.imageDir + "/" + __icon + ".png")
        anchors.verticalCenter: parent.verticalCenter
        anchors.horizontalCenter: parent.horizontalCenter
        visible: (label == "")
        height: UI.formFactor === "tablet" ? parent.height * 0.7 : actionKeyRoot.height > actionKeyRoot.width ? parent.height * 0.5 : parent.width * 0.5
        smooth: true
        fillMode: Image.PreserveAspectFit
        // Without a width the picture is never drawn wider than its file, and
        // is too small on a screen with more pixels than the TouchPad's.
        width: parent.width
    }

    Text {
        id: keyLabel
        text: (UI.currentShiftState === "NORMAL") ? label : shifted;
        anchors.verticalCenter: (alignTextRight && !thumbKeyboard) ? undefined : parent.verticalCenter
        anchors.verticalCenterOffset: thumbKeyboard ? (action === "keyLeft" || action === "keyRight" ) ? Units.gu(-0.4) : Units.gu(-0.25) : Units.gu(0);
        anchors.bottom: (alignTextRight && !thumbKeyboard) ? parent.bottom : undefined
        anchors.bottomMargin: (alignTextRight && !thumbKeyboard) ? actionKeyRoot.height * 0.2 : undefined
        anchors.right: alignTextRight ? parent.right : undefined
        /* The reference shrinks the Return key's box to 85% of the width and 80% of
           the height and aligns the label bottom-right inside it. */
        anchors.rightMargin: alignTextRight ? (thumbKeyboard ? UI.keyWidth / 12
                                                             : actionKeyRoot.width * 0.15)
                                            : undefined
        anchors.horizontalCenter: !alignTextRight ? parent.horizontalCenter : undefined
        font.family: UI.fontFamily
        font.pixelSize: thumbKeyboard ? FontUtils.sizeToPixels(fontSize)
                                      : UI.labelFontPx;
        font.bold: UI.fontBoldAction
        style: UI.glyphStyle(UI.greyColor, UI.actionStyleColor)
        styleColor: UI.actionStyleColor
        color: UI.greyColor
        smooth: true
    }

    // The additional image and text are hiding partially the PressArea of the Charkey; so let's create a new one on top and forward the events
    PressArea {
        id: actionkeyMouseArea
        anchors.fill: actionKeyRoot
        onlyExclusive: actionKeyRoot.charkeyPressArea.onlyExclusive

        onKeyPressedAndHold: actionKeyRoot.charkeyPressArea.keyPressedAndHold();
        onKeyReleased: actionKeyRoot.charkeyPressArea.keyReleased();
        onKeyPressed: actionKeyRoot.charkeyPressArea.keyPressed();
    }

    onOskStateChanged: {
        if (UI.currentShiftState === "NORMAL") {
            __icon = iconNormal;
            iconImage.color = colorNormal;
        } else if (UI.currentShiftState === "SHIFTED") {
            __icon = iconShifted;
            iconImage.color = colorShifted;
        } else if (UI.currentShiftState === "CAPSLOCK") {
            __icon = iconCapsLock;
            iconImage.color = colorCapsLock;
        }
    }
}
