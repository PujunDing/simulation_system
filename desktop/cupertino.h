#pragma once
#include <QString>

// QtUI style 11. Tint only the surface behind widgets so media and CJK text stay sharp.
inline QString cupertinoStyle() {
    return QStringLiteral(R"QSS(
        QWidget { color: #1D1D1F; font-size: 10pt; }
        QMainWindow, QWidget#canvas { background: #F5F5F7; }
        QFrame#settingsCard { background-color: rgba(255,255,255,184); border: none; border-radius: 12px; }
        QWidget#resultCard { background: white; border: none; border-radius: 12px; }
        QLabel { background: transparent; }
        QLabel#title { font-size: 17pt; font-weight: 600; }
        QLabel#panelTitle { font-size: 13pt; font-weight: 600; }
        QLabel#fieldLabel, QLabel#sourceLabel, QLabel#status { color: #575760; font-size: 9pt; }
        QLabel#profileInfo { color: #494951; font-size: 9pt; }
        QPushButton, QComboBox, QSpinBox, QDoubleSpinBox {
            background-color: #EDEDF1; border: 1px solid transparent;
            border-radius: 8px; padding: 4px 9px; min-height: 20px;
        }
        QSpinBox, QDoubleSpinBox { padding-right: 60px; }
        QSpinBox::up-button, QSpinBox::down-button,
        QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {
            subcontrol-origin: border; subcontrol-position: center right;
            position: relative; width: 24px; height: 22px;
            background-color: #FAFAFC; border: none;
        }
        QSpinBox::up-button, QDoubleSpinBox::up-button {
            right: 4px; border-top-right-radius: 6px; border-bottom-right-radius: 6px;
        }
        QSpinBox::down-button, QDoubleSpinBox::down-button {
            right: 28px; border-top-left-radius: 6px; border-bottom-left-radius: 6px;
            border-right: 1px solid #D9D9DF;
        }
        QSpinBox::up-button:hover, QSpinBox::down-button:hover,
        QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background-color: #EEEFF2; }
        QSpinBox::up-button:pressed, QSpinBox::down-button:pressed,
        QDoubleSpinBox::up-button:pressed, QDoubleSpinBox::down-button:pressed { background-color: #E1E2E7; }
        QSpinBox::up-button:off, QSpinBox::down-button:off,
        QDoubleSpinBox::up-button:off, QDoubleSpinBox::down-button:off { background-color: #F1F1F4; }
        QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/workbench/icons/plus.svg); width: 12px; height: 12px; }
        QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/workbench/icons/minus.svg); width: 12px; height: 12px; }
        QPushButton:hover, QComboBox:hover { background: #E3E3E9; }
        QPushButton:pressed { background: #D5D5DC; }
        QPushButton:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #007AFF; }
        QPushButton:disabled, QComboBox:disabled { color:#797980; background:#EBEBEF; }
        QComboBox { padding-right: 24px; }
        QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: center right;
            border: none; background: transparent; width: 24px; }
        QComboBox::down-arrow { image: url(:/workbench/chevron.svg); width: 12px; height: 12px; }
        QPushButton#start { background: #007AFF; color: white; padding: 5px 16px; font-weight: 600; }
        QPushButton#start:hover { background: #0069DF; }
        QPushButton#start:pressed { background: #005FC7; }
        QPushButton#start:disabled { background: #DFDFE5; color: #787880; }
        QComboBox QAbstractItemView { background: white; border: 1px solid #D9D9DF;
            selection-background-color: #007AFF; selection-color: white; padding: 3px; }
        QTabWidget::pane { background: white; border: none; }
        QTabBar::tab { background: #F1F1F4; color: #55555D; padding: 5px 14px; margin: 2px 2px 6px 0; border-radius: 7px; }
        QTabBar::tab:selected { background: #E0EDFF; color: #004B9F; font-weight: 600; }
        QTabBar::tab:hover:!selected { background: #E6E6EC; }
        QTableWidget, QPlainTextEdit { background: white; alternate-background-color: #F7F7FA; border: none;
            gridline-color: #E7E7EC; selection-color: #1D1D1F; selection-background-color: #DBEBFF; }
        QHeaderView::section { background: #F1F1F4; color: #4A4A52; border: none; padding: 5px; }
        QSlider::groove:horizontal { background: #DCDCE1; border: none; border-radius: 2px; height: 4px; }
        QSlider::sub-page:horizontal { background: #007AFF; border-radius: 2px; }
        QSlider::handle:horizontal { background: white; border: 1px solid #B7B7BF; width: 14px;
            margin: -5px 0; border-radius: 7px; }
    )QSS");
}
