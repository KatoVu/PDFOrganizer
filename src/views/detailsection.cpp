#include "detailsection.h"

#include "views/readerstyle.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

DetailSection::DetailSection(const QString& id, const QString& title, QWidget* parent)
    : QWidget(parent)
    , m_id(id)
{
    setObjectName(QStringLiteral("detailSection"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* rule = new QFrame(this);
    rule->setObjectName(QStringLiteral("detailRule"));
    rule->setFixedHeight(1);
    root->addWidget(rule);

    auto* head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(4);
    m_header = new QToolButton(this);
    m_header->setObjectName(QStringLiteral("detailSectionHeader"));
    m_header->setText(title);
    m_header->setCheckable(true);
    m_header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_header->setIconSize(QSize(12, 12));
    m_header->setCursor(Qt::PointingHandCursor);
    m_header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    head->addWidget(m_header, 1);
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("detailSectionCount"));
    m_count->hide();
    head->addWidget(m_count);
    m_actions = new QHBoxLayout;
    m_actions->setSpacing(2);
    head->addLayout(m_actions);
    root->addLayout(head);

    m_content = new QWidget(this);
    m_body = new QVBoxLayout(m_content);
    m_body->setContentsMargins(0, 2, 0, 14);
    m_body->setSpacing(8);
    root->addWidget(m_content);

    connect(m_header, &QToolButton::toggled, this, [this](bool open) {
        setExpanded(open);
        QSettings().setValue(QStringLiteral("details/%1Folded").arg(m_id), !open);
    });
    const bool open = !QSettings().value(QStringLiteral("details/%1Folded").arg(m_id)).toBool();
    m_header->setChecked(open);
    setExpanded(open);
}

void DetailSection::setCount(const QString& count)
{
    m_count->setText(count);
    m_count->setVisible(!count.isEmpty());
}

bool DetailSection::expanded() const
{
    return m_header->isChecked();
}

void DetailSection::setExpanded(bool expanded)
{
    m_header->setIcon(ReaderStyle::icon(expanded ? ReaderStyle::Icon::Down : ReaderStyle::Icon::Right));
    m_header->setToolTip(expanded ? tr("Fold away") : tr("Show"));
    m_content->setVisible(expanded);
}
