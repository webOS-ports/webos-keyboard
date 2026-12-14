include(../config.pri)

TARGET = dummy
TEMPLATE = lib

styles.path = $${LUNEOS_KEYBOARD_DATA_DIR}
styles.files = styles

# Per-device physical keyboard profiles; see hwkeyboard/README.md.
hwkeyboard.path = $${LUNEOS_KEYBOARD_DATA_DIR}
hwkeyboard.files = hwkeyboard

# The Pre Keyboard's emoji page, and the emoji it offers for words.
# See pre/README.md for where it comes from and its licence.
pre.path = $${LUNEOS_KEYBOARD_DATA_DIR}
pre.files = pre

INSTALLS += styles hwkeyboard pre

# Predictive T9's word lists, one per language plugin: every word form of the
# language's hunspell dictionary (hunspell-dictionaries, in the sysroot at build
# time) with the digits a keypad types it with, ranked by the plugin's corpus.
# See tools/hunspell2t9.py. Made at install, as the plugins' presage databases
# are, and without a dictionary from the corpus alone. Override
# T9_HUNSPELL_DIR to take the dictionaries from elsewhere.
isEmpty(T9_HUNSPELL_DIR): T9_HUNSPELL_DIR = $$[QT_SYSROOT]$${HUNSPELL_DICT_PATH}
t9.path = $${LUNEOS_KEYBOARD_DATA_DIR}/t9
t9.commands = \
  python3 -I $$PWD/../tools/hunspell2t9.py --all \"$$T9_HUNSPELL_DIR\" \
    --output-dir \"$(INSTALL_ROOT)\"$$t9.path
QMAKE_EXTRA_TARGETS += t9
INSTALLS += t9
