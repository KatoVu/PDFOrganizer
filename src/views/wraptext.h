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

    /// @p text as Markdown with LaTeX math; each @mention in @p pathsBySlug becomes a paper: link.
    void setRichText(const QString& text, const QHash<QString, QString>& pathsBySlug = {}, bool hardBreaks = true);

    bool  hasHeightForWidth() const override { return true; }
    int   heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    /// A link other than http(s), which opens in the system browser.
    void linkActivated(const QString& link);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void renderRich();

    mutable QHash<int, int> m_heights;
    QString                 m_rich;
    QHash<QString, QString> m_slugs;
    bool                    m_hardBreaks = true;
    bool                    m_isRich = false;
};
