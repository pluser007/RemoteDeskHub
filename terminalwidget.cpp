#include "terminalwidget.h"

#include <vterm.h>
#include <QPainter>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QFontMetricsF>
#include <QApplication>
#include <cmath>

static QColor vtermColorToQColor(VTermColor c, const QColor &fallback, VTermScreen *screen = 0)
{
#ifdef VTERM_COLOR_IS_RGB
    // libvterm 0.1.2 (Kylin): tagged union with RGB / indexed / default colors.
    if (VTERM_COLOR_IS_DEFAULT_FG(&c) || VTERM_COLOR_IS_DEFAULT_BG(&c)) return fallback;
    if (VTERM_COLOR_IS_INDEXED(&c)) {
        if (!screen) return fallback;
        vterm_screen_convert_color_to_rgb(screen, &c);
    }
    if (!VTERM_COLOR_IS_RGB(&c)) return fallback;
    return QColor(c.rgb.red, c.rgb.green, c.rgb.blue);
#else
    Q_UNUSED(screen);
    // vterm 0~bzr718 on UOS: VTermColor is a plain RGB struct; pure black
    // usually means "default" palette entry, so fall back to theme color.
    if (c.red == 0 && c.green == 0 && c.blue == 0) return fallback;
    return QColor(c.red, c.green, c.blue);
#endif
}

TerminalWidget::TerminalWidget(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_DeleteOnClose, false);
    m_font.setFamily("DejaVu Sans Mono");
    m_font.setStyleHint(QFont::Monospace);
    m_font.setPointSize(10);
    recalcGeometry();

    m_vt = vterm_new(m_rows, m_cols);
    m_screen = vterm_obtain_screen(m_vt);
    vterm_screen_enable_altscreen(m_screen, 1);
    vterm_screen_reset(m_screen, 1);
    VTermState *state = vterm_obtain_state(m_vt);
#ifdef VTERM_COLOR_IS_RGB
    VTermColor defFg, defBg;
    vterm_color_rgb(&defFg, 0xd8, 0xde, 0xe8);
    vterm_color_rgb(&defBg, 0x1b, 0x20, 0x2b);
#else
    VTermColor defFg{0xd8, 0xde, 0xe8};
    VTermColor defBg{0x1b, 0x20, 0x2b};
#endif
    vterm_state_set_default_colors(state, &defFg, &defBg);
    m_dirty = true;
}

TerminalWidget::~TerminalWidget()
{
    if (m_vt) vterm_free(m_vt);
}

void TerminalWidget::recalcGeometry()
{
    QFontMetricsF fm(m_font);
    m_cell.setWidth(qMax(6, (int)ceil(fm.horizontalAdvance('M'))));
    m_cell.setHeight(qMax(12, (int)ceil(fm.height())));
    int c = qMax(20, width() / m_cell.width());
    int r = qMax(5, height() / m_cell.height());
    if (c != m_cols || r != m_rows) {
        m_cols = c;
        m_rows = r;
        if (m_vt) {
            vterm_set_size(m_vt, m_rows, m_cols);
            m_dirty = true;
            emit terminalResized(m_cols, m_rows);
        }
    }
}

void TerminalWidget::resizeTerminal(int cols, int rows)
{
    m_cols = cols; m_rows = rows;
    if (m_vt) vterm_set_size(m_vt, rows, cols);
    setMinimumSize(cols * m_cell.width(), rows * m_cell.height());
    m_dirty = true;
    update();
}

void TerminalWidget::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    recalcGeometry();
    update();
}

// Strip OSC title / hyperlink sequences (ESC ] ... BEL or ESC ] ... ESC \\)
// that the bundled libvterm 0~bzr718 does not fully consume, which otherwise
// leaks stray characters like "+h/f" into the top-left corner.
static QByteArray stripOsc(const QByteArray &in)
{
    QByteArray out;
    out.reserve(in.size());
    int i = 0, n = in.size();
    while (i < n) {
        if (in[i] == 0x1b && i + 1 < n && in[i + 1] == ']') {
            int j = i + 2;
            while (j < n) {
                if (in[j] == 0x07) { j++; break; }
                if (in[j] == 0x1b && j + 1 < n && in[j + 1] == '\\') { j += 2; break; }
                j++;
            }
            i = j;
            continue;
        }
        out.append(in[i++]);
    }
    return out;
}

void TerminalWidget::feed(const QByteArray &data)
{
    QMutexLocker lk(&m_mutex);
    if (!m_vt || data.isEmpty()) return;
    QByteArray clean = stripOsc(data);
    if (!clean.isEmpty())
        vterm_input_write(m_vt, clean.constData(), (size_t)clean.size());
    vterm_screen_flush_damage(m_screen);
    m_dirty = true;
    lk.unlock();
    update();
}

void TerminalWidget::paintEvent(QPaintEvent *)
{
    QMutexLocker lk(&m_mutex);
    QPainter p(this);
    p.fillRect(rect(), m_defaultBg);
    if (!m_screen) return;
    p.setFont(m_font);
    const double cw = m_cell.width();
    const double ch = m_cell.height();
    const double baseline = ch * 0.82;

    for (int row = 0; row < m_rows; ++row) {
        for (int col = 0; col < m_cols; ++col) {
            VTermPos pos{row, col};
            VTermScreenCell cell;
            if (!vterm_screen_get_cell(m_screen, pos, &cell)) continue;
            if (cell.width == 0) continue;

            QColor fg = vtermColorToQColor(cell.fg, m_defaultFg, m_screen);
            QColor bg = vtermColorToQColor(cell.bg, m_defaultBg, m_screen);
            if (cell.attrs.reverse) qSwap(fg, bg);

            QRectF r(col * cw, row * ch, cw * cell.width, ch);
            if (bg != m_defaultBg) {
                p.fillRect(r, bg);
            }
            QString text;
            for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i]; ++i)
                text += QString::fromUcs4(&cell.chars[i], 1);
            if (text.isEmpty() || text == " ") continue;
            if (cell.attrs.bold) {
                QFont b = m_font; b.setBold(true); p.setFont(b);
            }
            p.setPen(fg);
            p.drawText(QPointF(col * cw, row * ch + baseline), text);
            if (cell.attrs.bold) p.setFont(m_font);
            if (cell.attrs.underline)
                p.drawLine(QPointF(col * cw, row * ch + ch - 1),
                           QPointF((col + cell.width) * cw, row * ch + ch - 1));
        }
    }
    m_dirty = false;
}

void TerminalWidget::mousePressEvent(QMouseEvent *e)
{
    setFocus();
    QWidget::mousePressEvent(e);
}

void TerminalWidget::wheelEvent(QWheelEvent *e)
{
    // pass through scroll as arrow keys for TUIs
    int steps = e->angleDelta().y() / 120;
    QByteArray seq;
    for (int i = 0; i < qAbs(steps); ++i)
        seq += (steps > 0 ? "\x1b[A" : "\x1b[B");
    if (!seq.isEmpty()) emit keyData(seq);
    e->accept();
}

void TerminalWidget::keyPressEvent(QKeyEvent *e)
{
    QByteArray out;
    int k = e->key();
    Qt::KeyboardModifiers m = e->modifiers();

    if (m & Qt::ControlModifier) {
        if (k >= Qt::Key_A && k <= Qt::Key_Z) {
            out.append(char(k - Qt::Key_A + 1));
        } else if (k == Qt::Key_BracketLeft) { out.append("\x1b"); }
        else if (k == Qt::Key_Backslash) { out.append("\x1c"); }
        emit keyData(out); e->accept(); return;
    }

    if (m & Qt::AltModifier && k >= Qt::Key_A && k <= Qt::Key_Z) {
        out.append('\x1b'); out.append(char('a' + (k - Qt::Key_A)));
        emit keyData(out); e->accept(); return;
    }

    switch (k) {
    case Qt::Key_Return: case Qt::Key_Enter: out.append('\r'); break;
    case Qt::Key_Backspace: out.append('\x7f'); break;
    case Qt::Key_Tab: out.append('\t'); break;
    case Qt::Key_Escape: out.append('\x1b'); break;
    case Qt::Key_Up: out.append("\x1b[A"); break;
    case Qt::Key_Down: out.append("\x1b[B"); break;
    case Qt::Key_Right: out.append("\x1b[C"); break;
    case Qt::Key_Left: out.append("\x1b[D"); break;
    case Qt::Key_Home: out.append("\x1b[H"); break;
    case Qt::Key_End: out.append("\x1b[F"); break;
    case Qt::Key_Insert: out.append("\x1b[2~"); break;
    case Qt::Key_Delete: out.append("\x1b[3~"); break;
    case Qt::Key_PageUp: out.append("\x1b[5~"); break;
    case Qt::Key_PageDown: out.append("\x1b[6~"); break;
    case Qt::Key_F1: out.append("\x1bOP"); break;
    case Qt::Key_F2: out.append("\x1bOQ"); break;
    case Qt::Key_F3: out.append("\x1bOR"); break;
    case Qt::Key_F4: out.append("\x1bOS"); break;
    case Qt::Key_F5: out.append("\x1b[15~"); break;
    case Qt::Key_F6: out.append("\x1b[17~"); break;
    case Qt::Key_F7: out.append("\x1b[18~"); break;
    case Qt::Key_F8: out.append("\x1b[19~"); break;
    case Qt::Key_F9: out.append("\x1b[20~"); break;
    case Qt::Key_F10: out.append("\x1b[21~"); break;
    case Qt::Key_F11: out.append("\x1b[23~"); break;
    case Qt::Key_F12: out.append("\x1b[24~"); break;
    default:
        if (!e->text().isEmpty()) out.append(e->text().toUtf8());
        break;
    }
    if (!out.isEmpty()) emit keyData(out);
    e->accept();
}
