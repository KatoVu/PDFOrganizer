#pragma once
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QToolButton;
class QVBoxLayout;

/// One part of the library's details pane, under a header that folds it
/// away. Whether it is folded is remembered between runs.
class DetailSection : public QWidget
{
    Q_OBJECT

public:
    DetailSection(const QString& id, const QString& title, QWidget* parent = nullptr);

    QVBoxLayout* body() const { return m_body; }
    /// Buttons that act on the whole section go here, at the header's right.
    QHBoxLayout* actions() const { return m_actions; }
    /// A short figure beside the title, such as how many there are.
    void setCount(const QString& count);
    bool expanded() const;

private:
    void setExpanded(bool expanded);

    QString      m_id;
    QToolButton* m_header;
    QLabel*      m_count;
    QHBoxLayout* m_actions;
    QWidget*     m_content;
    QVBoxLayout* m_body;
};
