// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

class QAbstractItemView;
class QLineEdit;
class QWidget;
class LCEKeyboard;
struct SDL_Gamepad;

/**
 * Lets the user control the launcher with a controller: the D-pad or left stick moves between the buttons and lists of the
 * active window, the other buttons press, go back and so on. Only listens while a window of the launcher is active, so it
 * does nothing during a game.
 */
class LCEController : public QObject {
    Q_OBJECT
   public:
    explicit LCEController(QObject* parent);
    ~LCEController() override;

    /** The setting that turns this on and off. */
    static constexpr auto Setting = "UseController";
    /** What the buttons do, to show to the user. */
    static QString help();

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

   private:
    enum Button { Up, Down, Left, Right, Accept, Back, Edit, Menu, PreviousPage, NextPage, Launch, Add, LeftStick, LeftTrigger, RightTrigger, ButtonCount };

    void update();
    void openControllers();
    void closeControllers();
    void poll();

    void press(Button button);
    void pressInPopup(QWidget* popup, Button button);
    void move(QWidget* window, Button direction);
    bool moveInside(QWidget* control, Button direction);
    void accept(QWidget* control);
    void openMenu(QWidget* control);
    void back(QWidget* window);
    void changePage(QWidget* window, int step);
    void scroll(QWidget* window, float speed);
    void focus(QWidget* control);
    void showRing(QWidget* window);
    void typeText(QLineEdit* edit);
    void pressInKeyboard(LCEKeyboard* keyboard, Button button);
    bool isPlayStation() const;

    bool m_ready = false;
    QHash<quint32, SDL_Gamepad*> m_controllers;
    quint32 m_lastUsed = 0;
    QTimer m_timer;
    bool m_held[ButtonCount] = {};
    QElapsedTimer m_heldSince;
    qint64 m_nextRepeat = 0;
    /** Buttons that were already down when the window became active don't count. */
    bool m_skipHeld = true;
    /** The controller was used last, not the mouse or keyboard. */
    bool m_inUse = false;
    float m_scrollRest = 0;
    QPointer<QWidget> m_ring;
};
