// SPDX-License-Identifier: MIT
#pragma once

#include <QElapsedTimer>
#include <QScrollArea>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

namespace chatterino {

// Reflow can fit more items in the same number of rows. Fade only the
// new indices. Scrolling and already visible items stay immediate.
class InventoryColumnFade
{
public:
    explicit InventoryColumnFade(QWidget *canvas);
    void observe(int columns, int first, int end);
    qreal opacity(int index) const;

private:
    struct Band {
        int first, end;
        qint64 start;
    };
    QElapsedTimer clock_;
    QTimer tick_;
    std::vector<Band> bands_;
    int columns_ = 0;
    int first_ = 0;
    int end_ = 0;
    qint64 now_ = 0;
};

class InventoryScroll : public QScrollArea
{
public:
    explicit InventoryScroll(QWidget *parent);
    void setRowHeight(int row);
    static qreal rowExposure(const QWidget *grid, int top, int stride,
                             int pinned = 0);

protected:
    void wheelEvent(QWheelEvent *event) override;

private:
    int row_ = 1;
    int remainder_ = 0;
};

// Sticky collection switcher. Twitch keeps its existing strip and animations.
// 7TV shares the same height budget, with separate scroll positions.
class UsercardInventory final : public QWidget
{
public:
    explicit UsercardInventory(QWidget *parent);
    ~UsercardInventory() override;

    void setIdentity(QString id, QString nick, bool offline);
    void setMetrics(int twitchCount, float scale);
    void open();
    void setPickerMode();
    std::function<void(bool)> pinForLogin;
    std::function<void()> cosmeticsChanged;
    void closeCollection();
    void setCollapseButtonVisible(bool visible);
    bool enabledForUser() const;
    bool showsSevenTV() const;
    static int headerHeightFor(float scale);
    int headerHeight() const;
    int pageHeight(int available, int width) const;
    std::function<void()> collapse;
    std::function<void()> changed;

protected:
    void resizeEvent(QResizeEvent *) override;

private:
    struct State;
    std::unique_ptr<State> state_;
    void fetch();
    void choose(int index);
    void status(bool badge, const QString &message);
    void sync(const QString &profile, bool badge, const QString &active);
    void select(int page);
    void layoutItems();
    void refresh();
};

}  // namespace chatterino
