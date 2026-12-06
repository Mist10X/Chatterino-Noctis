#pragma once

#include <QEvent>
#include <QComboBox>
#include <QFontMetrics>
#include <QHash>
#include <QHeaderView>
#include <QLineEdit>
#include <QStyledItemDelegate>
#include <QStringList>
#include <QTableWidget>
#include <QTimer>

#include <algorithm>
#include <numeric>
#include <utility>
#include <vector>

namespace chatterino {

// Unlike the default expanding Qt editor, keep a long phrase/reason inside
// its own column. QLineEdit scrolls horizontally as the user types.
class AutoModerationTextDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &) const override
    {
        return new QLineEdit(parent);
    }
    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                              const QModelIndex &) const override
    {
        editor->setGeometry(option.rect.adjusted(1, 0, -1, 0));
    }
};

// Keep localized captions readable without letting arbitrarily long cell
// contents dictate the width of the entire moderation editor.
class AutoModerationTable final : public QTableWidget
{
public:
    AutoModerationTable(int columns, QWidget *parent)
        : QTableWidget(0, columns, parent)
    {
        this->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        this->horizontalHeader()->setStretchLastSection(false);
        this->horizontalHeader()->setTextElideMode(Qt::ElideNone);
        this->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        this->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        this->viewport()->installEventFilter(this);
        if (columns == 6 || columns == 7)
        {
            this->setItemDelegateForColumn(1, new AutoModerationTextDelegate(this));
            this->setItemDelegateForColumn(4, new AutoModerationTextDelegate(this));
            connect(this->model(), &QAbstractItemModel::rowsInserted,
                    this, [this] { this->scheduleFit(); });
            connect(this->model(), &QAbstractItemModel::rowsRemoved,
                    this, [this] { this->scheduleFit(); });
        }
    }

    void setComboCaptions(int column, QStringList captions)
    {
        this->comboCaptions_.insert(column, std::move(captions));
        this->scheduleFit();
    }

    void fitHistoryContents()
    {
        this->fitColumns();
    }

    int preferredReadableWidth() const
    {
        const auto widths = this->baseColumnWidths();
        return std::accumulate(widths.begin(), widths.end(), 0);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == this->viewport() && event->type() == QEvent::Resize)
            this->scheduleFit();
        return QTableWidget::eventFilter(watched, event);
    }

    void showEvent(QShowEvent *event) override
    {
        QTableWidget::showEvent(event);
        this->fitColumns();
    }

    void changeEvent(QEvent *event) override
    {
        QTableWidget::changeEvent(event);
        if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange)
            this->scheduleFit();
    }

private:
    void scheduleFit()
    {
        if (this->fitScheduled_)
            return;
        this->fitScheduled_ = true;
        QTimer::singleShot(0, this, [this] {
            this->fitScheduled_ = false;
            this->fitColumns();
        });
    }

    bool fitScheduled_ = false;
    QHash<int, QStringList> comboCaptions_;

    std::vector<int> baseColumnWidths() const
    {
        auto *header = this->horizontalHeader();
        const QFontMetrics metrics(header->font());
        std::vector<int> widths;
        for (int column = 0; column < this->columnCount(); ++column)
        {
            if (this->isColumnHidden(column))
            {
                widths.push_back(0);
                continue;
            }
            const auto *item = this->horizontalHeaderItem(column);
            const int caption = item ? metrics.horizontalAdvance(item->text()) : 0;
            widths.push_back(std::max(header->minimumSectionSize(), caption + 18));
        }
        if (widths.size() == 4)
        {
            // History cells are read-only. Preserve the complete timestamp,
            // action and login rather than assigning all spare space to status.
            const QFontMetrics cellMetrics(this->font());
            for (int column = 0; column < 3; ++column)
                for (int row = 0; row < this->rowCount(); ++row)
                    if (const auto *item = this->item(row, column))
                        widths[column] = std::max(widths[column],
                            cellMetrics.horizontalAdvance(item->text()) + 20);
            widths[3] = std::max(widths[3], cellMetrics.horizontalAdvance(QStringLiteral("MMMMMMMMMMMMMM")) + 20);
        }
        else if (widths.size() == 6 || widths.size() == 7)
        {
            // Keep space for controls even before the first rule is added.
            widths[1] = std::max(widths[1], metrics.horizontalAdvance(QStringLiteral("MMMMMMMM")) + 20);
            widths[4] = std::max(widths[4], metrics.horizontalAdvance(QStringLiteral("MMMMMMMM")) + 20);
            for (int column : {2, 6})
            {
                if (column >= this->columnCount())
                    continue;
                for (const auto &caption : this->comboCaptions_.value(column))
                    widths[column] = std::max(widths[column],
                        std::min(360, metrics.horizontalAdvance(caption) + 52));
            }
            // Index widgets have more chrome than their header captions.
            // Reward names can be arbitrarily long, unlike the action labels.
            for (int row = 0; row < this->rowCount(); ++row)
                for (int column : {2, 3, 5, 6})
                {
                    if (column >= this->columnCount() || this->isColumnHidden(column))
                        continue;
                    if (auto *widget = this->cellWidget(row, column))
                        widths[column] = std::max(widths[column],
                            std::min(360, std::max(widget->sizeHint().width(),
                                widget->minimumSizeHint().width()) + 6));
                }
        }
        return widths;
    }

    void fitColumns()
    {
        auto widths = this->baseColumnWidths();
        if (widths.empty())
            return;
        const int extra = std::max(0, this->viewport()->width() - 2 -
                                        std::accumulate(widths.begin(), widths.end(), 0));
        if (widths.size() == 6 || widths.size() == 7)
        {
            // Phrase/reward and reason get the spare room; status, action,
            // duration and parameters keep their readable natural minima.
            const int subjectExtra = (extra * 3) / 5;
            widths[1] += subjectExtra;
            widths[4] += extra - subjectExtra;
        }
        else
        {
            widths.back() += extra;
        }
        for (int column = 0; column < this->columnCount(); ++column)
            if (!this->isColumnHidden(column) && this->columnWidth(column) != widths[column])
                this->setColumnWidth(column, widths[column]);
        if (widths.size() == 4)
            this->resizeRowsToContents();
        this->updateGeometries();
    }
};

}  // namespace chatterino
