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
        "QTabWidget::pane { border: 1px solid #37474f; top: -1px; background: #151a21; }"
        "QTabBar::tab { background: #212936; color: #b0bec5; border: 1px solid #37474f; padding: 6px 10px; font-weight: bold; font-size: 11px; margin-right: 2px; border-top-left-radius: 3px; border-top-right-radius: 3px; }"
        "QTabBar::tab:selected { background: #1e293b; color: #22d3ee; border-bottom-color: #151a21; border-top: 2px solid #22d3ee; }"
        "QTabBar::tab:hover:!selected { background: #2c3848; color: #eceff1; }"
        "QMenuBar { background-color: #141920; color: #e6edf3; border-bottom: 1px solid #2d3748; font-size: 12px; }"
        "QMenuBar::item { padding: 4px 10px; background: transparent; }"
        "QMenuBar::item:selected { background-color: #155e75; color: #ffffff; border-radius: 2px; }"
        "QMenu { background-color: #1a222d; color: #e6edf3; border: 1px solid #37474f; padding: 4px; }"
        "QMenu::item { padding: 6px 24px 6px 12px; border-radius: 2px; }"
        "QMenu::item:selected { background-color: #155e75; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #37474f; margin: 4px 6px; }"
        "QStatusBar { background: #141920; border-top: 1px solid #263238; color: #90a4ae; font-size: 11px; }"
        "QGroupBox { font-weight: bold; border: 1px solid #37474f; border-radius: 4px; margin-top: 8px; padding-top: 8px; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 8px; padding: 0 4px; color: #cbd5e1; }"
        "QComboBox { background-color: #1e2631; color: #e2e8f0; border: 1px solid #37474f; border-radius: 3px; padding: 2px 4px; font-weight: bold; min-height: 20px; }"
        "QComboBox:hover { border-color: #22d3ee; }"
        "QComboBox:focus { border-color: #22d3ee; }"
        "QComboBox QAbstractItemView { background-color: #1a222d; color: #e6edf3; selection-background-color: #155e75; selection-color: #ffffff; }"
        "QComboBox::drop-down { border: none; width: 14px; }"
        "QDoubleSpinBox, QSpinBox { background-color: #0d141b; color: #eceff1; border: 1px solid #37474f; border-radius: 3px; padding: 2px 4px; min-height: 20px; }"
        "QDoubleSpinBox:hover, QSpinBox:hover { border-color: #7dd3fc; }"
        "QDoubleSpinBox:focus, QSpinBox:focus { border-color: #22d3ee; background-color: #101a24; }"
        "QPushButton { background-color: #1b2430; color: #dbe6ef; border: 1px solid #3b4a5a; border-radius: 3px; padding: 4px 10px; font-weight: bold; }"
        "QPushButton:hover { background-color: #22303e; border-color: #22d3ee; color: #e6f7ff; }"
        "QPushButton:pressed { background-color: #111827; }"
        "QPushButton:disabled { background-color: #151c25; color: #64748b; border-color: #263241; }"
        "QPushButton:checked { background-color: #0e7490; border-color: #22d3ee; color: #ffffff; }"
    ));
}

} // namespace rtsa
