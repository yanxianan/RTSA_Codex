#include "ui/ApplicationTheme.h"

#include <QApplication>
#include <QColor>
#include <QStyle>
#include <QStyleFactory>

namespace rtsa {
namespace {

void setNormalColors(QPalette& palette, QPalette::ColorGroup group)
{
    palette.setColor(group, QPalette::Window, QColor(20, 25, 32));
    palette.setColor(group, QPalette::WindowText, QColor(230, 237, 243));
    palette.setColor(group, QPalette::Base, QColor(13, 20, 27));
    palette.setColor(group, QPalette::AlternateBase, QColor(25, 33, 41));
    palette.setColor(group, QPalette::Text, QColor(242, 245, 247));
    palette.setColor(group, QPalette::Button, QColor(39, 50, 61));
    palette.setColor(group, QPalette::ButtonText, QColor(244, 247, 250));
    palette.setColor(group, QPalette::BrightText, QColor(255, 255, 255));
    palette.setColor(group, QPalette::Light, QColor(83, 97, 112));
    palette.setColor(group, QPalette::Midlight, QColor(61, 72, 84));
    palette.setColor(group, QPalette::Mid, QColor(46, 55, 65));
    palette.setColor(group, QPalette::Dark, QColor(22, 28, 35));
    palette.setColor(group, QPalette::Shadow, QColor(9, 12, 16));
    palette.setColor(group, QPalette::Highlight, QColor(14, 116, 144));
    palette.setColor(group, QPalette::HighlightedText, QColor(255, 255, 255));
    palette.setColor(group, QPalette::ToolTipBase, QColor(247, 249, 251));
    palette.setColor(group, QPalette::ToolTipText, QColor(17, 24, 32));
    palette.setColor(group, QPalette::Link, QColor(34, 211, 238));
    palette.setColor(group, QPalette::LinkVisited, QColor(188, 140, 255));
    palette.setColor(group, QPalette::PlaceholderText, QColor(139, 151, 162));
}

void setDisabledColors(QPalette& palette)
{
    constexpr QPalette::ColorGroup group = QPalette::Disabled;
    palette.setColor(group, QPalette::Window, QColor(20, 25, 32));
    palette.setColor(group, QPalette::WindowText, QColor(169, 179, 188));
    palette.setColor(group, QPalette::Base, QColor(39, 49, 58));
    palette.setColor(group, QPalette::AlternateBase, QColor(45, 56, 66));
    palette.setColor(group, QPalette::Text, QColor(208, 216, 223));
    palette.setColor(group, QPalette::Button, QColor(37, 45, 53));
    palette.setColor(group, QPalette::ButtonText, QColor(190, 200, 209));
    palette.setColor(group, QPalette::BrightText, QColor(238, 243, 247));
    palette.setColor(group, QPalette::Light, QColor(72, 83, 94));
    palette.setColor(group, QPalette::Midlight, QColor(58, 68, 78));
    palette.setColor(group, QPalette::Mid, QColor(44, 53, 62));
    palette.setColor(group, QPalette::Dark, QColor(22, 28, 34));
    palette.setColor(group, QPalette::Shadow, QColor(9, 12, 15));
    palette.setColor(group, QPalette::Highlight, QColor(30, 78, 95));
    palette.setColor(group, QPalette::HighlightedText, QColor(232, 238, 243));
    palette.setColor(group, QPalette::ToolTipBase, QColor(247, 249, 251));
    palette.setColor(group, QPalette::ToolTipText, QColor(17, 24, 32));
    palette.setColor(group, QPalette::Link, QColor(125, 211, 252));
    palette.setColor(group, QPalette::LinkVisited, QColor(190, 161, 226));
    palette.setColor(group, QPalette::PlaceholderText, QColor(151, 162, 172));
}

} // namespace

QPalette createApplicationPalette()
{
    QPalette palette;
    setNormalColors(palette, QPalette::Active);
    setNormalColors(palette, QPalette::Inactive);
    setDisabledColors(palette);
    return palette;
}

void applyApplicationTheme(QApplication& application)
{
    if (QStyle* fusionStyle = QStyleFactory::create(QStringLiteral("Fusion"))) {
        application.setStyle(fusionStyle);
    }
    application.setPalette(createApplicationPalette());
    application.setStyleSheet(QStringLiteral(
        // Global dark instrument canvas & typography polish
        "QMainWindow, QDialog { background-color: #11161e; color: #e6edf3; }"
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }"

        // Sleek instrument tab bar
        "QTabWidget::pane { border: 1px solid #263344; border-radius: 4px; top: -1px; background: #131922; padding: 2px; }"
        "QTabBar::tab { background: #192230; color: #94a3b8; border: 1px solid #263344; border-bottom: none; padding: 7px 11px; font-weight: 600; font-size: 11px; margin-right: 2px; border-top-left-radius: 4px; border-top-right-radius: 4px; }"
        "QTabBar::tab:selected { background: #1d2838; color: #22d3ee; border-color: #2c3e54; border-top: 2px solid #22d3ee; }"
        "QTabBar::tab:hover:!selected { background: #222e40; color: #e2e8f0; }"

        // Crisp menu bar & dropdowns
        "QMenuBar { background-color: #0e131a; color: #dbe5f0; border-bottom: 1px solid #233041; font-size: 12px; spacing: 2px; }"
        "QMenuBar::item { padding: 5px 10px; background: transparent; border-radius: 3px; }"
        "QMenuBar::item:selected { background-color: #164e63; color: #ffffff; }"
        "QMenu { background-color: #151d28; color: #e6edf3; border: 1px solid #2e3e52; border-radius: 5px; padding: 5px; }"
        "QMenu::item { padding: 6px 26px 6px 12px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: #0e7490; color: #ffffff; }"
        "QMenu::item:disabled { color: #64748b; }"
        "QMenu::separator { height: 1px; background: #263344; margin: 5px 8px; }"

        // Bottom instrument status bar
        "QStatusBar { background: #0e131a; border-top: 1px solid #233041; color: #94a3b8; font-size: 11px; min-height: 24px; }"
        "QStatusBar::item { border: none; }"

        // Modern modular instrument cards (replaces harsh nested wireframes)
        "QGroupBox { font-weight: 600; font-size: 11px; background-color: #161e29; border: 1px solid #263344; border-radius: 6px; margin-top: 9px; padding: 8px 6px 5px 6px; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 10px; padding: 0px 6px; color: #a8c0d6; background-color: #131922; border-radius: 3px; }"

        // Inputs: ComboBox & SpinBox
        "QComboBox { background-color: #1a2432; color: #e6edf3; border: 1px solid #304156; border-radius: 4px; padding: 3px 6px; font-weight: 600; min-height: 22px; }"
        "QComboBox:hover { border-color: #38bdf8; background-color: #1f2b3b; }"
        "QComboBox:focus { border-color: #22d3ee; }"
        "QComboBox:disabled { background-color: #151c26; color: #64748b; border-color: #232f3e; }"
        "QComboBox QAbstractItemView { background-color: #161f2c; color: #e6edf3; border: 1px solid #33475e; selection-background-color: #0e7490; selection-color: #ffffff; outline: none; padding: 2px; }"
        "QComboBox::drop-down { border: none; width: 16px; }"
        "QDoubleSpinBox, QSpinBox { background-color: #0d141d; color: #f1f5f9; border: 1px solid #304156; border-radius: 4px; padding: 3px 6px; min-height: 22px; }"
        "QDoubleSpinBox:hover, QSpinBox:hover { border-color: #7dd3fc; }"
        "QDoubleSpinBox:focus, QSpinBox:focus { border-color: #22d3ee; background-color: #0f1a26; }"
        "QDoubleSpinBox:disabled, QSpinBox:disabled { background-color: #151c26; color: #64748b; border-color: #232f3e; }"

        // Refined buttons
        "QPushButton { background-color: #1c2634; color: #e2eaf2; border: 1px solid #334559; border-radius: 4px; padding: 4px 10px; font-weight: 600; }"
        "QPushButton:hover { background-color: #243346; border-color: #22d3ee; color: #f0f9ff; }"
        "QPushButton:pressed { background-color: #111924; }"
        "QPushButton:disabled { background-color: #141b24; color: #64748b; border-color: #232f3e; }"
        "QPushButton:checked { background-color: #0e7490; border-color: #22d3ee; color: #ffffff; }"

        // CheckBoxes
        "QCheckBox { spacing: 6px; color: #dbe5f0; }"
        "QCheckBox::indicator { width: 14px; height: 14px; border-radius: 3px; border: 1px solid #3b4f66; background-color: #0d141d; }"
        "QCheckBox::indicator:hover { border-color: #22d3ee; }"
        "QCheckBox::indicator:checked { background-color: #0891b2; border-color: #22d3ee; }"
        "QCheckBox::indicator:disabled { background-color: #161e29; border-color: #263344; }"

        // Clean instrument tables (Marker & Calibration tables)
        "QTableWidget, QTableView { background-color: #0e141d; alternate-background-color: #131b27; color: #e6edf3; gridline-color: #223041; border: 1px solid #263344; border-radius: 4px; selection-background-color: #134e63; selection-color: #ffffff; outline: none; }"
        "QHeaderView::section { background-color: #182230; color: #9fb3c8; border: none; border-right: 1px solid #263344; border-bottom: 1px solid #2c3c50; padding: 4px 6px; font-weight: 600; font-size: 11px; }"

        // Minimalist dark scrollbars
        "QScrollBar:vertical { background: #10161f; width: 8px; margin: 0; border-radius: 4px; }"
        "QScrollBar::handle:vertical { background: #2c3b4e; min-height: 28px; border-radius: 4px; }"
        "QScrollBar::handle:vertical:hover { background: #3f5570; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }"
        "QScrollBar:horizontal { background: #10161f; height: 8px; margin: 0; border-radius: 4px; }"
        "QScrollBar::handle:horizontal { background: #2c3b4e; min-width: 28px; border-radius: 4px; }"
        "QScrollBar::handle:horizontal:hover { background: #3f5570; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }"
        "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: none; }"

        // Subtle splitter handle with hover highlight
        "QSplitter::handle { background-color: #11161e; }"
        "QSplitter::handle:horizontal { border-left: 1px solid #1e2938; border-right: 1px solid #1e2938; }"
        "QSplitter::handle:vertical { border-top: 1px solid #1e2938; border-bottom: 1px solid #1e2938; }"
        "QSplitter::handle:hover { background-color: #164e63; }"

        // Dark sleek tooltips (replaces jarring white tooltip box)
        "QToolTip { background-color: #0f172a; color: #f1f5f9; border: 1px solid #22d3ee; border-radius: 4px; padding: 4px 8px; font-size: 11px; }"
    ));
}

} // namespace rtsa
