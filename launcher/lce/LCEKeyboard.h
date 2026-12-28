// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QList>
#include <QStringList>

class LCEKeyboardKey;

/** A keyboard on the screen that works like the ones of Xbox and PlayStation, to type with a controller. */
class LCEKeyboard : public QDialog {
    Q_OBJECT
   public:
    /** What the buttons are called on the controller that is used. */
    struct Hints {
        QString accept = "A", cancel = "B", erase = "X", space = "Y";
        QString left = "LB", right = "RB", symbols = "LT", shift = "LS", done = QStringLiteral("\u2261");
    };
    enum Action { Up, Down, Left, Right, Accept, Cancel, Erase, Space, CursorLeft, CursorRight, Shift, Symbols, Done };

    LCEKeyboard(QWidget* parent, const Hints& hints, QString text, int maxLength, bool password);

    QString text() const { return m_text; }
    void run(Action action);

   protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

   private:
    LCEKeyboardKey* add(const QString& label, const QString& hint, Action action, int row, int column, int rows, int columns);
    void move(int rows, int columns);
    void select(LCEKeyboardKey* key);
    void type(const QString& text);
    void updateLetters();

    enum class Case { Lower, Once, Locked };

    QString m_text;
    int m_cursor = 0;
    int m_maxLength;
    bool m_password;
    QString m_footer;
    Case m_case = Case::Lower;
    QElapsedTimer m_lastShift;
    bool m_showSymbols = false;
    QList<LCEKeyboardKey*> m_keys;
    QList<LCEKeyboardKey*> m_letters;
    LCEKeyboardKey* m_shift = nullptr;
    LCEKeyboardKey* m_symbols = nullptr;
    LCEKeyboardKey* m_current = nullptr;
    int m_row = 1;
    int m_column = 2;
};
