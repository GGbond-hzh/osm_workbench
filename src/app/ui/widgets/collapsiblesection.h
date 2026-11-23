#pragma once
#include <QToolButton>
#include <QVBoxLayout>

namespace app {
// A compact disclosure that preserves the existing widgets and their actions.
inline QWidget *collapsibleSection(const QString &title, const QString &id,
                                   QWidget *content, QWidget *parent)
{
    auto *section = new QWidget(parent);
    section->setObjectName(id);
    auto *layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(4);
    auto *toggle = new QToolButton(section);
    toggle->setObjectName(id + QStringLiteral("Toggle"));
    toggle->setText(title); toggle->setCheckable(true);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setArrowType(Qt::RightArrow);
    toggle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    content->setParent(section); content->hide();
    layout->addWidget(toggle); layout->addWidget(content);
    QObject::connect(toggle, &QToolButton::toggled, content, [toggle, content](bool open) {
        toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        content->setVisible(open);
    });
    return section;
}
}
