#ifndef TERMINALWIDGET_H
#define TERMINALWIDGET_H

#include <QWidget>
#include <QFont>
#include <QColor>
#include <QByteArray>
#include <QMutex>

struct VTerm;
struct VTermScreen;

// A self-contained ANSI terminal renderer backed by libvterm.
class TerminalWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    void feed(const QByteArray &data);
    void resizeTerminal(int cols, int rows);
    int cols() const { return m_cols; }
    int rows() const { return m_rows; }
    QSize cellSize() const { return m_cell; }

signals:
    void keyData(const QByteArray &data);
    void terminalResized(int cols, int rows);

protected:
    void paintEvent(QPaintEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    bool focusNextPrevChild(bool) override { return false; }

private:
    void recalcGeometry();

    VTerm *m_vt = nullptr;
    VTermScreen *m_screen = nullptr;
    int m_cols = 80;
    int m_rows = 24;
    QSize m_cell{8, 16};
    QFont m_font;
    QColor m_defaultFg{0xd8, 0xde, 0xe8};
    QColor m_defaultBg{0x1b, 0x20, 0x2b};
    QMutex m_mutex;
    bool m_dirty = true;
};

#endif // TERMINALWIDGET_H
