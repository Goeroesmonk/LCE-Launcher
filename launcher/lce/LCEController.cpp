// SPDX-License-Identifier: GPL-3.0-only
#include "LCEController.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QGroupBox>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeView>
#include <algorithm>
#include <array>
#include <optional>

#include "Application.h"
#include "lce/LCEKeyboard.h"
#include "settings/Setting.h"
#include "settings/SettingsObject.h"
#include "ui/MainWindow.h"
#include "ui/widgets/PageContainer.h"

namespace {
constexpr int PollInterval = 16;
constexpr int SearchInterval = 1000;
constexpr int RepeatDelay = 400;
constexpr int RepeatInterval = 90;
constexpr float StickThreshold = 0.5F;

/** The frame around the control that has the focus. Many themes hardly show it. */
class Ring : public QWidget {
   public:
    explicit Ring(QWidget* parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

   protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette().color(QPalette::Highlight), 3));
        painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
    }
};

bool isControl(const QWidget* w)
{
    if (const auto* box = qobject_cast<const QGroupBox*>(w))
        return box->isCheckable();
    if (qobject_cast<const QHeaderView*>(w) || qobject_cast<const QScrollBar*>(w))
        return false;
    return qobject_cast<const QAbstractButton*>(w) || qobject_cast<const QAbstractItemView*>(w) || qobject_cast<const QComboBox*>(w) ||
           qobject_cast<const QAbstractSpinBox*>(w) || qobject_cast<const QLineEdit*>(w) || qobject_cast<const QAbstractSlider*>(w) ||
           qobject_cast<const QTabBar*>(w) || qobject_cast<const QPlainTextEdit*>(w) || qobject_cast<const QTextEdit*>(w);
}

/** The control that w is or belongs to: the arrows of a spin box are not controls of their own. */
QWidget* controlOf(QWidget* w)
{
    QWidget* control = nullptr;
    for (; w && !w->isWindow(); w = w->parentWidget()) {
        // A group box is a control next to the ones in it.
        if (isControl(w) && !(control && qobject_cast<QGroupBox*>(w)))
            control = w;
    }
    return control;
}

QScrollArea* scrollAreaOf(QWidget* w)
{
    for (w = w->parentWidget(); w && !w->isWindow(); w = w->parentWidget()) {
        if (auto* area = qobject_cast<QScrollArea*>(w))
            return area;
    }
    return nullptr;
}

/** Where to start from or go to, in the coordinates of the window. */
QRect rectOf(QWidget* control, QWidget* window)
{
    QRect rect = control->rect();
    if (qobject_cast<QGroupBox*>(control))
        rect.setHeight(control->fontMetrics().height() + 4);
    return { control->mapTo(window, rect.topLeft()), rect.size() };
}

/** The part of a control that can be seen. */
QRect visibleRectOf(QWidget* control, QWidget* window)
{
    auto rect = rectOf(control, window);
    for (auto* w = control->parentWidget(); w && w != window; w = w->parentWidget())
        rect &= QRect(w->mapTo(window, QPoint(0, 0)), w->size());
    return rect & window->rect();
}

QList<QWidget*> controlsIn(QWidget* window)
{
    QList<QWidget*> out;
    for (auto* w : window->findChildren<QWidget*>()) {
        if (w->window() == window && w->isVisible() && w->isEnabled() && !w->size().isEmpty() && controlOf(w) == w)
            out << w;
    }
    return out;
}

QWidget* focusedControl(QWidget* window)
{
    auto* control = controlOf(window->focusWidget());
    return control && control->isVisible() && control->isEnabled() ? control : nullptr;
}

/** Runs something that may open a window and wait for it, which would stop the timer if it was done right here. */
template <typename F>
void later(QObject* context, F&& function)
{
    QMetaObject::invokeMethod(context, std::forward<F>(function), Qt::QueuedConnection);
}

void postKey(QWidget* target, int key)
{
    QCoreApplication::postEvent(target, new QKeyEvent(QEvent::KeyPress, key, Qt::NoModifier));
    QCoreApplication::postEvent(target, new QKeyEvent(QEvent::KeyRelease, key, Qt::NoModifier));
}

/** On an empty list this returns an invalid index. */
QModelIndex currentIndex(QAbstractItemView* view)
{
    if (!view->currentIndex().isValid() && view->model()) {
        const auto first = view->model()->index(0, view->model()->columnCount(view->rootIndex()) > 0 ? 0 : -1, view->rootIndex());
        if (first.isValid())
            view->setCurrentIndex(first);
    }
    return view->currentIndex();
}

bool scrollBy(QScrollBar* bar, int distance)
{
    const int old = bar->value();
    bar->setValue(old + distance);
    return bar->value() != old;
}
}  // namespace

LCEController::LCEController(QObject* parent) : QObject(parent)
{
    connect(&m_timer, &QTimer::timeout, this, &LCEController::poll);
    qApp->installEventFilter(this);
    // Looking for controllers takes a moment: first let the window open.
    QTimer::singleShot(1000, this, [this] {
        connect(qApp, &QGuiApplication::applicationStateChanged, this, &LCEController::update);
        connect(APPLICATION->settings()->getSetting(Setting).get(), &Setting::SettingChanged, this, &LCEController::update);
        update();
    });
}

LCEController::~LCEController()
{
    closeControllers();
    if (m_ready)
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

QString LCEController::help()
{
    return tr("D-pad or left stick: move\n"
              "Right stick: scroll\n"
              "A (Cross): select, or start the game\n"
              "B (Circle): back\n"
              "X (Square): edit the instance\n"
              "Y (Triangle): menu\n"
              "LB and RB (L1 and R1): previous and next tab\n"
              "Menu (Options): start the game\n"
              "View (Create): add an instance");
}

void LCEController::update()
{
    const bool enabled = APPLICATION->settings()->get(Setting).toBool();
    if (enabled && !m_ready) {
        SDL_SetMainReady();
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        // SDL has no window of its own here, so to SDL the launcher is always in the background.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        // Leave PlayStation controllers in the mode they are in: a game may be using it.
        SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "0");
        m_ready = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!m_ready)
            qWarning() << "LCE: controllers don't work:" << SDL_GetError();
    }
    if (m_ready && enabled && QGuiApplication::applicationState() == Qt::ApplicationActive) {
        if (!m_timer.isActive()) {
            m_skipHeld = true;
            m_timer.start(SearchInterval);
        }
        return;
    }
    m_timer.stop();
    closeControllers();
    if (m_ring)
        m_ring->hide();
}

void LCEController::openControllers()
{
    int count = 0;
    auto* ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count; i++) {
        if (m_controllers.contains(ids[i]))
            continue;
        if (auto* controller = SDL_OpenGamepad(ids[i])) {
            qDebug() << "LCE: controller" << SDL_GetGamepadName(controller);
            m_controllers.insert(ids[i], controller);
            m_skipHeld = true;
        }
    }
    SDL_free(ids);
    for (auto it = m_controllers.begin(); it != m_controllers.end();) {
        if (SDL_GamepadConnected(it.value())) {
            ++it;
        } else {
            SDL_CloseGamepad(it.value());
            it = m_controllers.erase(it);
        }
    }
    m_timer.setInterval(m_controllers.isEmpty() ? SearchInterval : PollInterval);
}

void LCEController::closeControllers()
{
    for (auto* controller : std::as_const(m_controllers))
        SDL_CloseGamepad(controller);
    m_controllers.clear();
}

void LCEController::poll()
{
    SDL_Event event;
    bool changed = m_controllers.isEmpty();
    while (SDL_PollEvent(&event))
        changed |= event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED;
    if (changed)
        openControllers();
    if (m_controllers.isEmpty()) {
        if (m_ring)
            m_ring->hide();
        return;
    }

    bool down[ButtonCount] = {};
    float scrollSpeed = 0;
    bool anyDown = false;
    for (auto* controller : std::as_const(m_controllers)) {
        const auto axis = [controller](SDL_GamepadAxis a) { return float(SDL_GetGamepadAxis(controller, a)) / SDL_JOYSTICK_AXIS_MAX; };
        const float x = axis(SDL_GAMEPAD_AXIS_LEFTX);
        const float y = axis(SDL_GAMEPAD_AXIS_LEFTY);
        // One direction at a time
        const bool horizontal = std::abs(x) > std::abs(y);
        down[Up] |= !horizontal && y < -StickThreshold;
        down[Down] |= !horizontal && y > StickThreshold;
        down[Left] |= horizontal && x < -StickThreshold;
        down[Right] |= horizontal && x > StickThreshold;
        const float right = axis(SDL_GAMEPAD_AXIS_RIGHTY);
        if (std::abs(right) > 0.2F)
            scrollSpeed = right;

        down[LeftTrigger] |= axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > StickThreshold;
        down[RightTrigger] |= axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > StickThreshold;

        constexpr std::array map{
            std::pair{ Up, SDL_GAMEPAD_BUTTON_DPAD_UP },
            std::pair{ Down, SDL_GAMEPAD_BUTTON_DPAD_DOWN },
            std::pair{ Left, SDL_GAMEPAD_BUTTON_DPAD_LEFT },
            std::pair{ Right, SDL_GAMEPAD_BUTTON_DPAD_RIGHT },
            std::pair{ Accept, SDL_GAMEPAD_BUTTON_SOUTH },
            std::pair{ Back, SDL_GAMEPAD_BUTTON_EAST },
            std::pair{ Edit, SDL_GAMEPAD_BUTTON_WEST },
            std::pair{ Menu, SDL_GAMEPAD_BUTTON_NORTH },
            std::pair{ PreviousPage, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER },
            std::pair{ NextPage, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER },
            std::pair{ Launch, SDL_GAMEPAD_BUTTON_START },
            std::pair{ Add, SDL_GAMEPAD_BUTTON_BACK },
            std::pair{ LeftStick, SDL_GAMEPAD_BUTTON_LEFT_STICK },
        };
        for (const auto& [button, sdl] : map)
            down[button] |= SDL_GetGamepadButton(controller, sdl);
        if (std::any_of(std::begin(down), std::end(down), [](bool d) { return d; }) && !anyDown) {
            anyDown = true;
            m_lastUsed = SDL_GetGamepadID(controller);
        }
    }

    const bool skip = std::exchange(m_skipHeld, false);
    auto* keyboard = qobject_cast<LCEKeyboard*>(QApplication::activeModalWidget());
    const auto repeats = [keyboard](Button button) {
        return button <= Right || (keyboard && (button == Edit || button == Menu || button == PreviousPage || button == NextPage));
    };
    for (int i = 0; i < ButtonCount; i++) {
        const auto button = Button(i);
        const bool isNew = down[i] && !m_held[i];
        m_held[i] = down[i];
        if (skip || !down[i])
            continue;
        if (isNew) {
            m_heldSince.start();
            m_nextRepeat = RepeatDelay;
            m_inUse = true;
            press(button);
        } else if (repeats(button) && m_inUse && m_heldSince.elapsed() >= m_nextRepeat) {
            m_nextRepeat = m_heldSince.elapsed() + RepeatInterval;
            press(button);
        }
    }

    auto* window = QApplication::activeModalWidget() ? QApplication::activeModalWidget() : QApplication::activeWindow();
    if (qobject_cast<LCEKeyboard*>(window))
        return;  // shows by itself which key is selected
    if (scrollSpeed != 0 && window) {
        m_inUse = true;
        scroll(window, scrollSpeed);
    }
    // A message, for example, opens without the focus on one of its buttons.
    if (m_inUse && window && window->isVisible() && !QApplication::activePopupWidget() && !focusedControl(window))
        move(window, Down);
    showRing(window);
}

void LCEController::press(Button button)
{
    if (auto* popup = QApplication::activePopupWidget()) {
        pressInPopup(popup, button);
        return;
    }
    // Nothing while a window of Windows itself is open, such as the one to choose a file.
    auto* window = QApplication::activeModalWidget() ? QApplication::activeModalWidget() : QApplication::activeWindow();
    if (!window || !window->isVisible())
        return;

    if (auto* keyboard = qobject_cast<LCEKeyboard*>(window)) {
        pressInKeyboard(keyboard, button);
        return;
    }

    const auto trigger = [window](const char* name) {
        auto* action = window->findChild<QAction*>(name);
        if (action && action->isEnabled())
            later(action, [action] { action->trigger(); });
    };
    const bool isMain = qobject_cast<MainWindow*>(window) != nullptr;
    auto* control = focusedControl(window);
    switch (button) {
        case Up:
        case Down:
        case Left:
        case Right:
            move(window, button);
            break;
        case Accept:
            if (control)
                accept(control);
            else
                move(window, Down);
            break;
        case Back:
            back(window);
            break;
        case Edit:
            if (isMain)
                trigger("actionEditInstance");
            break;
        case Menu:
            if (control)
                openMenu(control);
            break;
        case PreviousPage:
            changePage(window, -1);
            break;
        case NextPage:
            changePage(window, 1);
            break;
        case Launch:
            if (isMain)
                trigger("actionLaunchInstance");
            break;
        case Add:
            if (isMain)
                trigger("actionAddInstance");
            break;
        default:
            break;
    }
}

void LCEController::pressInPopup(QWidget* popup, Button button)
{
    auto* target = popup->focusWidget() ? popup->focusWidget() : popup;
    switch (button) {
        case Up:
            postKey(target, Qt::Key_Up);
            break;
        case Down:
            postKey(target, Qt::Key_Down);
            break;
        case Left:
            postKey(target, Qt::Key_Left);
            break;
        case Right:
            postKey(target, Qt::Key_Right);
            break;
        case Accept:
            postKey(target, Qt::Key_Return);
            break;
        case Back:
        case Menu:
            postKey(target, Qt::Key_Escape);
            break;
        default:
            break;
    }
}

void LCEController::move(QWidget* window, Button direction)
{
    const auto controls = controlsIn(window);
    auto* current = focusedControl(window);
    if (!current) {
        // Start in the list, or else with the button that Enter would press.
        QWidget* first = nullptr;
        for (auto* control : controls) {
            if (visibleRectOf(control, window).isEmpty())
                continue;
            const auto* button = qobject_cast<QPushButton*>(control);
            if (qobject_cast<QAbstractItemView*>(control) || (button && button->isDefault())) {
                first = control;
                break;
            }
            if (!first)
                first = control;
        }
        if (first)
            focus(first);
        return;
    }
    if (moveInside(current, direction))
        return;

    auto from = rectOf(current, window);
    if (auto* view = qobject_cast<QAbstractItemView*>(current); view && view->currentIndex().isValid()) {
        const auto item = view->visualRect(view->currentIndex()) & view->viewport()->rect();
        if (!item.isEmpty())
            from = QRect(view->viewport()->mapTo(window, item.topLeft()), item.size());
    }

    const auto nearest = [&](bool inArea, QScrollArea* area) {
        QWidget* best = nullptr;
        int bestScore = 0;
        for (auto* control : controls) {
            if (control == current)
                continue;
            if (inArea && !area->isAncestorOf(control))
                continue;
            // What was scrolled away in this area can still be reached, but not in another one.
            const auto to = inArea ? rectOf(control, window) : visibleRectOf(control, window);
            if (to.isEmpty())
                continue;
            int distance = 0, sideways = 0;
            constexpr int overlap = 6;
            const int besides = std::max({ 0, to.top() - from.bottom(), from.top() - to.bottom() });
            const int above = std::max({ 0, to.left() - from.right(), from.left() - to.right() });
            switch (direction) {
                case Up:
                    distance = from.top() - to.bottom();
                    sideways = above;
                    break;
                case Down:
                    distance = to.top() - from.bottom();
                    sideways = above;
                    break;
                case Left:
                    distance = from.left() - to.right();
                    sideways = besides;
                    break;
                default:
                    distance = to.left() - from.right();
                    sideways = besides;
                    break;
            }
            if (distance < -overlap)
                continue;
            // With the same distance, the one that lines up best
            const bool vertical = direction == Up || direction == Down;
            const int center = vertical ? std::abs(to.left() - from.left()) : std::abs(to.center().y() - from.center().y());
            const int score = std::max(0, distance) * 4 + sideways * 12 + std::min(center, 400) / 4;
            if (!best || score < bestScore) {
                best = control;
                bestScore = score;
            }
        }
        return best;
    };

    auto* area = scrollAreaOf(current);
    auto* next = area ? nearest(true, area) : nullptr;
    if (!next)
        next = nearest(false, nullptr);
    if (next)
        focus(next);
}

/** Moves within a list, or changes a value. Returns whether it did, otherwise the focus goes to another control. */
bool LCEController::moveInside(QWidget* control, Button direction)
{
    const bool horizontal = direction == Left || direction == Right;
    const int step = direction == Left || direction == Up ? -1 : 1;
    if (auto* view = qobject_cast<QAbstractItemView*>(control)) {
        const auto old = currentIndex(view);
        if (!old.isValid())
            return false;
        if (auto* tree = qobject_cast<QTreeView*>(view); tree && horizontal) {
            const auto item = old.siblingAtColumn(0);
            if (direction == Right && tree->model()->hasChildren(item) && !tree->isExpanded(item)) {
                tree->expand(item);
                return true;
            }
            if (direction == Left && tree->isExpanded(item) && tree->itemsExpandable()) {
                tree->collapse(item);
                return true;
            }
            if (direction == Left && item.parent().isValid() && item.parent() != tree->rootIndex()) {
                tree->setCurrentIndex(item.parent());
                return true;
            }
            return false;
        }
        const QPersistentModelIndex before(old);
        constexpr int keys[] = { Qt::Key_Up, Qt::Key_Down, Qt::Key_Left, Qt::Key_Right };
        QKeyEvent key(QEvent::KeyPress, keys[direction], Qt::NoModifier);
        // Not through the parents, which would get it if the list doesn't use it.
        static_cast<QObject*>(view)->event(&key);
        return view->currentIndex() != before;
    }
    if (auto* tabs = qobject_cast<QTabBar*>(control); tabs && horizontal) {
        const int index = tabs->currentIndex() + step;
        if (index < 0 || index >= tabs->count())
            return false;
        tabs->setCurrentIndex(index);
        return true;
    }
    if (auto* spin = qobject_cast<QAbstractSpinBox*>(control); spin && horizontal) {
        spin->stepBy(step);
        return true;
    }
    if (auto* slider = qobject_cast<QAbstractSlider*>(control); slider && horizontal) {
        slider->triggerAction(step < 0 ? QAbstractSlider::SliderSingleStepSub : QAbstractSlider::SliderSingleStepAdd);
        return true;
    }
    if (qobject_cast<QPlainTextEdit*>(control) || qobject_cast<QTextEdit*>(control)) {
        auto* bar = static_cast<QAbstractScrollArea*>(control)->verticalScrollBar();
        return !horizontal && scrollBy(bar, step * std::max(1, bar->singleStep()) * 3);
    }
    return false;
}

void LCEController::accept(QWidget* control)
{
    if (auto* box = qobject_cast<QGroupBox*>(control)) {
        later(box, [box] { box->setChecked(!box->isChecked()); });
    } else if (auto* tool = qobject_cast<QToolButton*>(control)) {
        later(tool, [tool] {
            if (tool->menu() && tool->popupMode() == QToolButton::InstantPopup)
                tool->showMenu();
            else
                tool->click();
        });
    } else if (auto* button = qobject_cast<QAbstractButton*>(control)) {
        later(button, [button] { button->click(); });
    } else if (auto* combo = qobject_cast<QComboBox*>(control)) {
        later(combo, [combo] { combo->showPopup(); });
    } else if (auto* edit = qobject_cast<QLineEdit*>(control)) {
        if (!edit->isReadOnly())
            later(edit, [this, edit] { typeText(edit); });
    } else if (auto* view = qobject_cast<QAbstractItemView*>(control)) {
        const auto index = currentIndex(view);
        if (!index.isValid())
            return;
        for (const auto& item : { index, index.siblingAtColumn(0) }) {
            const auto state = item.data(Qt::CheckStateRole);
            if (!state.isValid() || !item.flags().testFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled))
                continue;
            const auto next = state.toInt() == Qt::Checked ? Qt::Unchecked : Qt::Checked;
            later(view, [view, item = QPersistentModelIndex(item), next] {
                if (item.isValid())
                    view->model()->setData(item, next, Qt::CheckStateRole);
            });
            return;
        }
        later(view, [view, item = QPersistentModelIndex(index)] {
            if (item.isValid())
                emit view->activated(item);
        });
    }
}

void LCEController::openMenu(QWidget* control)
{
    if (auto* tool = qobject_cast<QToolButton*>(control); tool && tool->menu()) {
        later(tool, [tool] { tool->showMenu(); });
        return;
    }
    auto* target = control;
    auto pos = control->rect().center();
    if (auto* view = qobject_cast<QAbstractItemView*>(control)) {
        target = view->viewport();
        pos = view->visualRect(currentIndex(view)).center();
    }
    QCoreApplication::postEvent(target, new QContextMenuEvent(QContextMenuEvent::Keyboard, pos, target->mapToGlobal(pos)));
}

void LCEController::back(QWidget* window)
{
    if (qobject_cast<QDialog*>(window)) {
        // Like the Esc key, because some dialogs don't allow it.
        postKey(window, Qt::Key_Escape);
    } else if (qobject_cast<MainWindow*>(window)) {
        for (auto* control : controlsIn(window)) {
            if (qobject_cast<QAbstractItemView*>(control)) {
                focus(control);
                return;
            }
        }
    } else {
        later(window, [window] { window->close(); });
    }
}

void LCEController::changePage(QWidget* window, int step)
{
    QTabBar* tabs = nullptr;
    for (auto* w = window->focusWidget(); w && w != window && !tabs; w = w->parentWidget()) {
        if (auto* widget = qobject_cast<QTabWidget*>(w))
            tabs = widget->tabBar();
    }
    if (!tabs) {
        for (auto* container : window->findChildren<PageContainer*>()) {
            auto* list = container->findChild<QListView*>(QString(), Qt::FindDirectChildrenOnly);
            if (!list || !list->isVisible() || !list->model())
                continue;
            const auto index = list->model()->index(list->currentIndex().row() + step, 0);
            if (index.isValid()) {
                list->setCurrentIndex(index);
                focus(list);
            }
            return;
        }
        for (auto* bar : window->findChildren<QTabBar*>()) {
            if (bar->isVisible() && bar->window() == window) {
                tabs = bar;
                break;
            }
        }
    }
    if (tabs && tabs->currentIndex() + step >= 0 && tabs->currentIndex() + step < tabs->count())
        tabs->setCurrentIndex(tabs->currentIndex() + step);
}

void LCEController::scroll(QWidget* window, float speed)
{
    const auto canScroll = [](QAbstractScrollArea* area) {
        return area && area->isVisible() && area->verticalScrollBar()->maximum() > area->verticalScrollBar()->minimum();
    };
    QAbstractScrollArea* target = nullptr;
    auto* start = QApplication::activePopupWidget() ? QApplication::activePopupWidget()->focusWidget() : window->focusWidget();
    for (auto* w = start; w && !canScroll(target); w = w->parentWidget())
        target = qobject_cast<QAbstractScrollArea*>(w);
    if (!canScroll(target)) {
        target = nullptr;
        for (auto* area : window->findChildren<QAbstractScrollArea*>()) {
            if (area->window() == window && canScroll(area) &&
                (!target || area->width() * area->height() > target->width() * target->height()))
                target = area;
        }
    }
    if (!target)
        return;
    auto* bar = target->verticalScrollBar();
    // Some lists count in rows, others in pixels.
    const float perTick = bar->pageStep() < 100 ? 0.4F : 25.0F;
    m_scrollRest += speed * std::abs(speed) * perTick;
    const int distance = int(m_scrollRest);
    m_scrollRest -= float(distance);
    scrollBy(bar, distance);
}

void LCEController::focus(QWidget* control)
{
    control->setFocus(Qt::TabFocusReason);
    if (auto* view = qobject_cast<QAbstractItemView*>(control))
        currentIndex(view);
    for (auto* area = scrollAreaOf(control); area; area = scrollAreaOf(area))
        area->ensureWidgetVisible(control);
}

void LCEController::showRing(QWidget* window)
{
    auto* control = m_inUse && window && window->isVisible() ? focusedControl(window) : nullptr;
    const auto rect = control ? visibleRectOf(control, window) : QRect();
    if (rect.isEmpty()) {
        if (m_ring)
            m_ring->hide();
        return;
    }
    if (!m_ring || m_ring->parentWidget() != window) {
        delete m_ring;
        m_ring = new Ring(window);
    }
    m_ring->setGeometry(rect.adjusted(-3, -3, 3, 3) & window->rect());
    if (!m_ring->isVisible()) {
        m_ring->show();
        m_ring->raise();
    }
}

/** What the buttons are called on the controller that was used last. */
static LCEKeyboard::Hints hintsFor(SDL_Gamepad* controller, bool playStation)
{
    LCEKeyboard::Hints hints;
    const auto label = [controller](SDL_GamepadButton button, const QString& fallback) -> QString {
        switch (SDL_GetGamepadButtonLabel(controller, button)) {
            case SDL_GAMEPAD_BUTTON_LABEL_A:
                return "A";
            case SDL_GAMEPAD_BUTTON_LABEL_B:
                return "B";
            case SDL_GAMEPAD_BUTTON_LABEL_X:
                return "X";
            case SDL_GAMEPAD_BUTTON_LABEL_Y:
                return "Y";
            case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
                return QStringLiteral("\u2715");
            case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
                return QStringLiteral("\u25cb");
            case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
                return QStringLiteral("\u25a1");
            case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
                return QStringLiteral("\u25b3");
            default:
                return fallback;
        }
    };
    hints.accept = label(SDL_GAMEPAD_BUTTON_SOUTH, hints.accept);
    hints.cancel = label(SDL_GAMEPAD_BUTTON_EAST, hints.cancel);
    hints.erase = label(SDL_GAMEPAD_BUTTON_WEST, hints.erase);
    hints.space = label(SDL_GAMEPAD_BUTTON_NORTH, hints.space);
    if (playStation) {
        hints.left = "L1";
        hints.right = "R1";
        hints.shift = "L2";
        hints.symbols = "L3";
        hints.done = "R2";
    } else if (const auto type = SDL_GetGamepadType(controller);
               type >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && type <= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) {
        hints.left = "L";
        hints.right = "R";
        hints.symbols = "ZL";
        hints.done = "+";
    }
    return hints;
}

bool LCEController::isPlayStation() const
{
    auto* controller = m_controllers.value(m_lastUsed);
    if (!controller)
        return false;
    const auto type = SDL_GetGamepadType(controller);
    return type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
}

/** There may not be a real keyboard within reach. */
void LCEController::typeText(QLineEdit* edit)
{
    LCEKeyboard keyboard(edit->window(), hintsFor(m_controllers.value(m_lastUsed), isPlayStation()), edit->text(), edit->maxLength(),
                         edit->echoMode() != QLineEdit::Normal);
    const QPointer<QLineEdit> guard(edit);
    if (keyboard.exec() != QDialog::Accepted || !guard || keyboard.text() == edit->text())
        return;
    // As if it was typed, so that the window notices
    edit->selectAll();
    if (keyboard.text().isEmpty())
        edit->del();
    else
        edit->insert(keyboard.text());
}

void LCEController::pressInKeyboard(LCEKeyboard* keyboard, Button button)
{
    const bool playStation = isPlayStation();
    const auto action = [&]() -> std::optional<LCEKeyboard::Action> {
        switch (button) {
            case Up:
                return LCEKeyboard::Up;
            case Down:
                return LCEKeyboard::Down;
            case Left:
                return LCEKeyboard::Left;
            case Right:
                return LCEKeyboard::Right;
            case Accept:
                return LCEKeyboard::Accept;
            case Back:
                return LCEKeyboard::Cancel;
            case Edit:
                return LCEKeyboard::Erase;
            case Menu:
                return LCEKeyboard::Space;
            case PreviousPage:
                return LCEKeyboard::CursorLeft;
            case NextPage:
                return LCEKeyboard::CursorRight;
            case Launch:
                return LCEKeyboard::Done;
            // Shift and the symbols are the other way around on PlayStation
            case LeftTrigger:
                return playStation ? LCEKeyboard::Shift : LCEKeyboard::Symbols;
            case LeftStick:
                return playStation ? LCEKeyboard::Symbols : LCEKeyboard::Shift;
            case RightTrigger:
                if (playStation)
                    return LCEKeyboard::Done;
                return {};
            default:
                return {};
        }
    }();
    if (action)
        keyboard->run(*action);
}

bool LCEController::eventFilter(QObject* watched, QEvent* event)
{
    if (m_inUse && event->spontaneous() && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress))
        m_inUse = false;
    return QObject::eventFilter(watched, event);
}
