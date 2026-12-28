// SPDX-License-Identifier: GPL-3.0-only
#include "LCEKeyboard.h"

#include <QAbstractButton>
#include <QGridLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <algorithm>

namespace {
constexpr int Columns = 14;
constexpr int Rows = 5;
constexpr int FirstLetter = 2;
constexpr int KeySize = 48;
constexpr int SideKeyWidth = 92;
constexpr int Gap = 4;
constexpr int Margin = 14;
constexpr int FieldHeight = 44;
constexpr int FooterHeight = 24;
// Like on the consoles, always dark
constexpr QColor PanelColor(28, 28, 30), FieldColor(12, 12, 13), KeyColor(58, 58, 62), SideKeyColor(42, 42, 46);

const QStringList Letters{ "1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm,.?" };
const QStringList Symbols{ "!@#$%^&*()", "-_=+[]{}\\|", ";:\"/<>~`'\u20ac", "\u00e9\u00e8\u00eb\u00ef\u00f6\u00fc\u00e1\u00f1\u00e7\u00df" };

/** The color of the button on the controller. */
QColor hintColor(const QString& hint)
{
    if (hint == "A" || hint == "\u25b3")
        return { 90, 190, 90 };
    if (hint == "B" || hint == "\u25cb")
        return { 220, 80, 75 };
    if (hint == "X" || hint == "\u2715")
        return { 80, 140, 230 };
    if (hint == "Y")
        return { 230, 185, 60 };
    if (hint == "\u25a1")
        return { 215, 125, 180 };
    return { 170, 170, 175 };
}
}  // namespace

class LCEKeyboardKey : public QAbstractButton {
   public:
    LCEKeyboardKey(QWidget* parent, const QString& label, QString hint, LCEKeyboard::Action action)
        : QAbstractButton(parent), hint(std::move(hint)), action(action)
    {
        setText(label);
        setFocusPolicy(Qt::NoFocus);
        setMinimumSize(KeySize, KeySize);
    }

    QString hint;
    LCEKeyboard::Action action;
    int row = 0, column = 0, rows = 1, columns = 1;
    bool selected = false;
    bool active = false;

   protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto highlight = palette().color(QPalette::Highlight);
        const bool isLetter = action == LCEKeyboard::Accept;
        auto fill = selected ? highlight : isLetter ? KeyColor : SideKeyColor;
        if (isDown())
            fill = fill.darker(130);
        painter.setBrush(fill);
        painter.setPen(active ? QPen(highlight, 2) : QPen(Qt::NoPen));
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 4, 4);

        const auto textColor = selected ? palette().color(QPalette::HighlightedText) : QColor(Qt::white);
        auto textFont = font();
        textFont.setPixelSize(isLetter ? 20 : 14);
        painter.setFont(textFont);
        painter.setPen(textColor);
        if (hint.isEmpty()) {
            painter.drawText(rect(), Qt::AlignCenter, text());
            return;
        }
        // The button on the controller, then what it does: below each other on high keys, otherwise in a row
        auto hintFont = font();
        hintFont.setPixelSize(12);
        hintFont.setBold(true);
        const int hintWidth = std::max(22, QFontMetrics(hintFont).horizontalAdvance(hint) + 12);
        const int textWidth = QFontMetrics(textFont).horizontalAdvance(text());
        QRect badge(0, 0, hintWidth, 22), label;
        if (rows > 1) {
            badge.moveCenter({ width() / 2, height() / 2 - 15 });
            label = QRect(0, height() / 2, width(), 30);
        } else {
            badge.moveTopLeft({ (width() - hintWidth - 8 - textWidth) / 2, (height() - badge.height()) / 2 });
            label = QRect(badge.right() + 9, 0, textWidth + 4, height());
        }
        painter.drawText(label, rows > 1 ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter, text());
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(20, 20, 22));
        painter.drawRoundedRect(badge, 11, 11);
        painter.setPen(hintColor(hint));
        painter.setFont(hintFont);
        painter.drawText(badge, Qt::AlignCenter, hint);
    }
};

LCEKeyboard::LCEKeyboard(QWidget* parent, const Hints& hints, QString text, int maxLength, bool password)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint)
    , m_text(std::move(text))
    , m_cursor(int(m_text.size()))
    , m_maxLength(maxLength)
    , m_password(password)
    , m_footer(tr("%1  Select      %2  Cancel").arg(hints.accept, hints.cancel))
{
    setWindowTitle(tr("Type with the controller"));
    setFocusPolicy(Qt::StrongFocus);

    auto* grid = new QGridLayout(this);
    grid->setSpacing(Gap);
    grid->setContentsMargins(Margin, Margin + FieldHeight + 10, Margin, Margin + FooterHeight);
    for (int i = 0; i < Columns; i++)
        grid->setColumnStretch(i, 1);

    add(tr("Symbols"), hints.symbols, Symbols, 0, 0, 2, 2);
    m_symbols = m_keys.last();
    add(tr("Shift"), hints.shift, Shift, 2, 0, 2, 2);
    m_shift = m_keys.last();
    for (int row = 0; row < Letters.size(); row++) {
        for (int column = 0; column < Letters[row].size(); column++)
            m_letters << add({}, {}, Accept, row, FirstLetter + column, 1, 1);
    }
    add(tr("Delete"), hints.erase, Erase, 0, 12, 2, 2);
    add(tr("Done"), hints.done, Done, 2, 12, 2, 2);
    add(QStringLiteral("\u25c0"), hints.left, CursorLeft, 4, 0, 1, 2);
    add(tr("Space"), hints.space, Space, 4, 2, 1, 10);
    add(QStringLiteral("\u25b6"), hints.right, CursorRight, 4, 12, 1, 2);
    updateLetters();
    select(m_letters.at(10));
}

LCEKeyboardKey* LCEKeyboard::add(const QString& label, const QString& hint, Action action, int row, int column, int rows, int columns)
{
    auto* key = new LCEKeyboardKey(this, label, hint, action);
    key->row = row;
    key->column = column;
    key->rows = rows;
    key->columns = columns;
    if (columns == 2)
        key->setMinimumWidth(SideKeyWidth);
    key->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    static_cast<QGridLayout*>(layout())->addWidget(key, row, column, rows, columns);
    connect(key, &QAbstractButton::clicked, this, [this, key] {
        select(key);
        m_row = key->row;
        m_column = key->column;
        if (key->action == Accept)
            type(key->text());
        else
            run(key->action);
    });
    m_keys << key;
    return key;
}

void LCEKeyboard::select(LCEKeyboardKey* key)
{
    if (m_current) {
        m_current->selected = false;
        m_current->update();
    }
    m_current = key;
    m_current->selected = true;
    m_current->update();
}

/** Moves to the next key, and from the last one back to the first. */
void LCEKeyboard::move(int rows, int columns)
{
    for (int i = 0; i < Columns; i++) {
        m_row = (m_row + rows + Rows) % Rows;
        m_column = (m_column + columns + Columns) % Columns;
        for (auto* key : std::as_const(m_keys)) {
            if (key != m_current && m_row >= key->row && m_row < key->row + key->rows && m_column >= key->column &&
                m_column < key->column + key->columns) {
                select(key);
                return;
            }
        }
    }
}

void LCEKeyboard::type(const QString& text)
{
    if (m_text.size() + text.size() > m_maxLength)
        return;
    m_text.insert(m_cursor, text);
    m_cursor += int(text.size());
    if (m_case == Case::Once) {
        m_case = Case::Lower;
        updateLetters();
    }
    update();
}

void LCEKeyboard::run(Action action)
{
    // Characters outside the first 65536 are two units long
    const auto lengthBefore = [this] { return m_cursor > 1 && m_text.at(m_cursor - 1).isLowSurrogate() ? 2 : 1; };
    switch (action) {
        case Up:
            move(-1, 0);
            break;
        case Down:
            move(1, 0);
            break;
        case Left:
            move(0, -1);
            break;
        case Right:
            move(0, 1);
            break;
        case Accept:
            // Not click(), which would forget the column within a wide key
            if (m_current->action == Accept)
                type(m_current->text());
            else
                run(m_current->action);
            break;
        case Cancel:
            reject();
            break;
        case Erase:
            if (m_cursor > 0) {
                const int length = lengthBefore();
                m_cursor -= length;
                m_text.remove(m_cursor, length);
            }
            break;
        case Space:
            type(" ");
            break;
        case CursorLeft:
            if (m_cursor > 0)
                m_cursor -= lengthBefore();
            break;
        case CursorRight:
            if (m_cursor < m_text.size())
                m_cursor += m_text.at(m_cursor).isHighSurrogate() ? 2 : 1;
            break;
        case Shift:
            // Once for one letter, twice quickly to keep it on
            if (m_case == Case::Once && m_lastShift.isValid() && m_lastShift.elapsed() < 500)
                m_case = Case::Locked;
            else
                m_case = m_case == Case::Lower ? Case::Once : Case::Lower;
            m_lastShift.start();
            updateLetters();
            break;
        case Symbols:
            m_showSymbols = !m_showSymbols;
            updateLetters();
            break;
        case Done:
            accept();
            break;
    }
    update();
}

void LCEKeyboard::updateLetters()
{
    const auto all = (m_showSymbols ? ::Symbols : Letters).join(QString());
    for (int i = 0; i < m_letters.size(); i++) {
        const auto letter = all.at(i);
        m_letters[i]->setText(m_case == Case::Lower ? letter : letter.toUpper());
    }
    m_symbols->setText(m_showSymbols ? tr("Letters") : tr("Symbols"));
    m_shift->setText(m_case == Case::Locked ? tr("Caps Lock") : tr("Shift"));
    m_shift->active = m_case != Case::Lower;
    m_shift->update();
}

void LCEKeyboard::keyPressEvent(QKeyEvent* event)
{
    // A real keyboard works too
    switch (event->key()) {
        case Qt::Key_Escape:
            run(Cancel);
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            run(Done);
            break;
        case Qt::Key_Backspace:
            run(Erase);
            break;
        case Qt::Key_Left:
            run(CursorLeft);
            break;
        case Qt::Key_Right:
            run(CursorRight);
            break;
        default:
            if (!event->text().isEmpty() && event->text().at(0).isPrint())
                type(event->text());
    }
}

void LCEKeyboard::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    painter.fillRect(rect(), PanelColor);
    const QRect field(Margin, Margin, width() - 2 * Margin, FieldHeight);
    painter.fillRect(field, FieldColor);
    painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
    painter.drawRect(field);

    auto textFont = font();
    textFont.setPixelSize(20);
    painter.setFont(textFont);
    const QFontMetrics metrics(textFont);
    const auto shown = m_password ? QString(m_text.size(), QChar(0x2022)) : m_text;
    const auto inner = field.adjusted(10, 0, -10, 0);
    const int cursor = metrics.horizontalAdvance(shown.left(m_cursor));
    const int offset = std::max(0, cursor - inner.width() + 2);  // a long text moves along with the cursor
    painter.save();
    painter.setClipRect(inner);
    painter.setPen(Qt::white);
    painter.drawText(QRect(inner.left() - offset, inner.top(), metrics.horizontalAdvance(shown) + 20, inner.height()),
                     Qt::AlignLeft | Qt::AlignVCenter, shown);
    painter.fillRect(inner.left() - offset + cursor, inner.top() + 9, 2, inner.height() - 18, Qt::white);
    painter.restore();

    auto footerFont = font();
    footerFont.setPixelSize(13);
    painter.setFont(footerFont);
    painter.setPen(QColor(190, 190, 195));
    painter.drawText(QRect(Margin, height() - FooterHeight - 6, width() - 2 * Margin, FooterHeight), Qt::AlignCenter, m_footer);
}

void LCEKeyboard::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    setFocus();
    // At the bottom of the window, but never outside the screen
    const auto window = parentWidget() ? parentWidget()->window()->frameGeometry() : screen()->availableGeometry();
    const auto available = (parentWidget() ? parentWidget()->screen() : screen())->availableGeometry();
    QPoint pos(window.center().x() - width() / 2, window.bottom() - height());
    pos.setX(std::clamp(pos.x(), available.left(), std::max(available.left(), available.right() - width())));
    pos.setY(std::clamp(pos.y(), available.top(), std::max(available.top(), available.bottom() - height())));
    QWidget::move(pos);
}
