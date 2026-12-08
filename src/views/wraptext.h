#pragma once
#include <QHash>
#include <QTextBrowser>

/// Read-only text that wraps to any width, breaking a long word or link
/// where it has to, and is as tall as its text. A word-wrapped QLabel cannot
/// break a word, so one long URL used to widen the whole column of comments.
class WrapText : public QTextBrowser
{
    Q_OBJECT

public:
    explicit WrapText(QWidget* parent = nullptr);

    bool  hasHeightForWidth() const override { return true; }
    int   heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    /// A link other than http(s), which opens in the system browser.
    void linkActivated(const QString& link);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    mutable QHash<int, int> m_heights;
};
