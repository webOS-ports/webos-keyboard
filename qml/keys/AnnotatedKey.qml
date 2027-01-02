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

Item {
    id: key

    property int padding: 0
    property bool thumbKeyboard: false

    /* Horizontal metric. KeyRow assigns keyUnit from its own weight sum; outside a
       KeyRow the key falls back to the global UI.keyWidth unit. */
    property real weight: 1
    property real keyUnit: UI.keyWidth
    property bool unitFromRow: false
    property alias pressArea: keyMouseArea

    width: keyUnit * weight
    height: parent.height

    /* to be set in keyboard layouts */
    property string label: ""
    property string shifted: ""
    property var extended; // list of extended keys
    property var extendedShifted; // list of extended keys in shifted state

    property string valueToSubmit: UI.currentShiftState === "NORMAL" ? keyLabel.text : annotationLabel.text

    property string action
    property bool noMagnifier: UI.formFactor==="tablet" ? true : false
    property bool skipAutoCaps: false
    property bool showAnnotation2: true

    /* design */
    property bool useHorizontalLayout: false;
    /* A key that normally stacks its two glyphs shows them side by side on a
       keyboard too short to stack them. */
    readonly property bool __sideBySide: useHorizontalLayout || (UI.dualForcedHorizontal && !thumbKeyboard)
    readonly property bool __forced: !useHorizontalLayout

    property string imgNormal: UI.imageGreyKey
    property string imgPressed: UI.imageGreyKeyPressed
    // fontSize can be overwritten when using the component, e.g. SymbolShiftKey uses smaller fontSize
    property string fontSize: thumbKeyboard ? UI.thumbFontSize : UI.fontSize

    /// annotation shows a small label in the upper right corner
    // if the annotiation property is set, it will be used. If not, the first position in extended[] list or extendedShifted[] list will
    // be used, depending on the state. If no extended/extendedShifted arrays exist, no annotation is shown
    property string annotation: ""

    /*! indicates if te key is currently pressed/down*/
    property alias pressed: keyMouseArea.isPressed

    /* internal */
    property string __annotationLabelNormal
    property string __annotationLabelShifted

    /**
     * this property specifies if the key can submit its value or not (e.g. when the popover is shown, it does not commit its value)
     */

    property bool extendedKeysShown: UI.extendedKeysShown

    /*
     * label changes when keyboard is in shifted mode
     * extended keys change as well when shifting keyboard, typically lower-uppercase: ê vs Ê
     */

    property string oskState: UI.currentShiftState
    property var activeExtendedModel: (UI.currentShiftState === "NORMAL" || !extendedShifted) ? extended : extendedShifted

    Component.onCompleted: {
        if (annotation) {
            __annotationLabelNormal = annotation
            __annotationLabelShifted = annotation
        } else {
            if (extended)
                __annotationLabelNormal = extended[1]
            if (extendedShifted)
                __annotationLabelShifted = extendedShifted[0]
            else
            {
                __annotationLabelNormal = shifted;
            }
        }
    }

    /* keyboardToKeyZone() truncates a key's left and right edge to whole pixels,
       where a weight of a row that does not divide evenly leaves ours between two.
       The artwork, and what is drawn on it, goes where the reference puts it:
       the same pixels, and not smeared across two of them. */
    readonly property bool __snapArt: UI.formFactor === "tablet" && !thumbKeyboard
    readonly property real __artWidth: __snapArt ? Math.floor(key.x + key.width) - Math.floor(key.x) : key.width
    /*! How far the middle of the artwork is from the middle of the key. */
    readonly property real artCenterOffset: __snapArt ? Math.floor(key.x) - key.x + (__artWidth - key.width) / 2 : 0

    BorderImage {
        id: buttonImage
        border {
            left:   UI.formFactor==="tablet" ? 14 : 23
            top:    UI.formFactor==="tablet" ? 13 : 23
            right:  UI.formFactor==="tablet" ? 14 : 23
            bottom: UI.formFactor==="tablet" ? 17 : 23
        }
        /* Drawn at the artwork's own scale and then enlarged with everything else,
           so the gap the artwork leaves around a key, and its corners, stay in
           proportion on a screen denser than the TouchPad's. */
        x: key.artCenterOffset + (key.width - width) / 2
        y: (key.height - height) / 2
        width: key.__artWidth / UI.artScale + 2 * __artGrow
        height: key.height / UI.artScale + 2 * __artGrow
        scale: UI.artScale
        readonly property real __artGrow: thumbKeyboard ? Units.gu(0.30) / UI.artScale : UI.keyArtTrim
        source: key.pressed ? key.imgPressed : key.imgNormal
    }

    /// label of the key
    //  the label is also the value submitted to the app

    Text {
        id: keyLabel
        text: label

        anchors.horizontalCenter: buttonImage.horizontalCenter
        anchors.horizontalCenterOffset: thumbKeyboard ? UI.keyWidth / 14
                                       : __sideBySide ? UI.dualPrimaryOffset(key.width, __forced) : 0

        anchors.verticalCenter: (__sideBySide || thumbKeyboard) ? parent.verticalCenter
                                                                       : undefined
        anchors.verticalCenterOffset: thumbKeyboard ? UI.keyHeight / -2
                                                    : UI.dualHorizontalOffset
        anchors.bottom: (__sideBySide || thumbKeyboard) ? undefined : key.bottom
        anchors.bottomMargin: UI.dualPrimaryBottom
        height: (__sideBySide || thumbKeyboard) ? undefined : UI.dualBoxHeight
        verticalAlignment: Text.AlignVCenter

        font.family: UI.fontFamily
        font.pixelSize: thumbKeyboard ? FontUtils.sizeToPixels(fontSize)
                                      : UI.dualGlyphFontPx(text, __active, __sideBySide, key.height)
        font.bold: UI.fontBold
        readonly property bool __active: UI.currentShiftState === "NORMAL"
        color: __active ? UI.fontColor : UI.annotationFontColor
        style: UI.glyphStyle(color, __active ? UI.fontStyleColor : UI.annotationStyleColor)
        styleColor: __active ? UI.fontStyleColor : UI.annotationStyleColor
        smooth: true
    }

    /// shows an annotation
    // used e.g. for indicating the existence of extended keys

    Text {
        id: annotationLabel
        text: __annotationLabelNormal

        anchors.horizontalCenter: buttonImage.horizontalCenter
        anchors.horizontalCenterOffset: thumbKeyboard ? UI.keyWidth / -14
                                       : __sideBySide ? UI.dualAltOffset(key.width, __forced) : 0

        anchors.verticalCenter: (__sideBySide || thumbKeyboard) ? parent.verticalCenter
                                                                       : undefined
        anchors.verticalCenterOffset: thumbKeyboard ? UI.keyHeight / -2
                                                    : UI.dualHorizontalOffset
        anchors.top: (__sideBySide || thumbKeyboard) ? undefined : key.top
        anchors.topMargin: UI.dualAltTop
        height: (__sideBySide || thumbKeyboard) ? undefined : UI.dualBoxHeight
        verticalAlignment: Text.AlignVCenter

        font.family: UI.fontFamily
        font.pixelSize: thumbKeyboard ? FontUtils.sizeToPixels(UI.thumbAnnotationFontSize)
                                      : UI.dualGlyphFontPx(text, __active, __sideBySide, key.height)
        font.bold: false
        readonly property bool __active: UI.currentShiftState !== "NORMAL"
        color: __active ? UI.fontColor : UI.annotationFontColor
        style: UI.glyphStyle(color, __active ? UI.fontStyleColor : UI.annotationStyleColor)
        styleColor: __active ? UI.fontStyleColor : UI.annotationStyleColor
        smooth: true
    }

    Text {
        id: annotationLabel2
        text: "…" //__annotationLabelNormal

        anchors.right: thumbKeyboard ? undefined : key.right
        anchors.rightMargin: UI.elipsisMargin
        anchors.horizontalCenter: thumbKeyboard ? buttonImage.horizontalCenter : undefined
        anchors.horizontalCenterOffset: thumbKeyboard ? UI.keyWidth / 14 : 0

        /*anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: thumbKeyboard ? UI.keyHeight / 14 : useHorizontalLayout ? UI.keyHeight / 1.5 : UI.formFactor === "phone" && !UI.isLandscape ? UI.keyHeight / 0.25 : UI.keyHeight / 0.5 */
        
        anchors.bottom: parent.bottom
        //anchors.bottomMargin: thumbKeyboard ? UI.keyHeight / 14 : UI.formFactor === "tablet" ? UI.keyHeight / 0.8 : UI.keyHeight / 3  //Units.gu(1.00) : Units.gu(0.50)
        anchors.bottomMargin: thumbKeyboard ? UI.keyHeight / 1.5 : UI.elipsisMargin

        font.family: UI.fontFamily
        font.pixelSize: UI.elipsisFontPx
        font.bold: false
        style: UI.glyphStyle(UI.fontColor, UI.fontStyleColor)
        styleColor: UI.fontStyleColor
        color: UI.fontColor
        smooth: true
        visible: showAnnotation2 && activeExtendedModel !== undefined
                 && (UI.formFactor !== "tablet" || UI.extendedKeysShown)
    }

    PressArea {
        id: keyMouseArea
        anchors.fill: key

        onKeyPressedAndHold: {
            if (activeExtendedModel !== undefined) {
                UI.showExtendedKeys(activeExtendedModel, key);
            }
        }

        onKeyReleased: {
            if (!extendedKeysShown) {
                if (maliit_input_method.useAudioFeedback)
                    audioFeedback.play();

                event_handler.onKeyReleased(valueToSubmit, action);
                if (!skipAutoCaps)
                    if (UI.currentShiftState === "SHIFTED" && UI.currentSymbolState === "CHARACTERS")
                        UI.shiftedKeySent();
            }
            else if (activeExtendedModel != undefined) {
                UI.showExtendedKeys(activeExtendedModel, key);
            }
            else {
                UI.hideCurrentPopover();
            }
        }
        onKeyPressed: {
            event_handler.onKeyPressed(valueToSubmit, action);
        }
    }

    Connections {
        target: swipeArea.drag
        function onActiveChanged() {
            if (swipeArea.drag.active)
                keyMouseArea.cancelPress();
        }
    }

    Magnifier {
        anchors.horizontalCenter: buttonImage.horizontalCenter
        anchors.bottom: buttonImage.top
        width: key.width + Units.gu(UI.magnifierHorizontalPadding)
        height: key.height + Units.gu(UI.magnifierVerticalPadding)
        text: valueToSubmit
        shown: key.pressed && !noMagnifier && !extendedKeysShown
    }
}
