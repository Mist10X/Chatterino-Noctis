// SPDX-FileCopyrightText: 2020 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/SelectChannelFiltersDialog.hpp"

#include "controllers/filters/FilterRecord.hpp"
#include "singletons/Settings.hpp"
#include "util/WidgetHelpers.hpp"
#include "widgets/helper/ContentSizedScrollArea.hpp"

#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace chatterino {

SelectChannelFiltersDialog::SelectChannelFiltersDialog(
    const QList<QUuid> &previousSelection, QWidget *parent)
    : QDialog(parent)
{
    auto *vbox = new QVBoxLayout(this);
    auto *itemVbox = new QVBoxLayout;
    auto *buttonBox = new QHBoxLayout;
    auto *okButton = new QPushButton(uiText("Ok"));
    auto *cancelButton = new QPushButton(uiText("Cancel"));

    auto *scrollAreaContent = new QWidget;
    scrollAreaContent->setLayout(itemVbox);

    auto *scrollArea = new ContentSizedScrollArea;
    scrollArea->setWidgetResizable(true);
    scrollArea->setWidget(scrollAreaContent);

    vbox->addWidget(scrollArea);
    vbox->addLayout(buttonBox);

    buttonBox->addStretch(1);
    buttonBox->addWidget(okButton);
    buttonBox->addWidget(cancelButton);

    QObject::connect(okButton, &QAbstractButton::clicked, [this] {
        this->accept();
        this->close();
    });
    QObject::connect(cancelButton, &QAbstractButton::clicked, [this] {
        this->reject();
        this->close();
    });

    this->setWindowFlags(
        (this->windowFlags() & ~(Qt::WindowContextHelpButtonHint)) |
        Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);

    auto availableFilters = getSettings()->filterRecords.readOnly();

    if (availableFilters->size() == 0)
    {
        auto *text = new QLabel(uiText("No filters defined"));
        itemVbox->addWidget(text);
    }
    else
    {
        for (const auto &f : *availableFilters)
        {
            auto *checkbox = new QCheckBox(f->getName(), this);
            bool alreadySelected = previousSelection.contains(f->getId());
            checkbox->setCheckState(alreadySelected
                                        ? Qt::CheckState::Checked
                                        : Qt::CheckState::Unchecked);
            if (alreadySelected)
            {
                this->currentSelection_.append(f->getId());
            }

            QObject::connect(checkbox, &QCheckBox::stateChanged,
                             [this, id = f->getId()](int state) {
                                 if (state == 0)
                                 {
                                     this->currentSelection_.removeOne(id);
                                 }
                                 else
                                 {
                                     this->currentSelection_.append(id);
                                 }
                             });

            itemVbox->addWidget(checkbox);
        }
    }

    const auto margins = vbox->contentsMargins();
    const auto contentWidth = scrollAreaContent->sizeHint().width() +
        2 * scrollArea->frameWidth() +
        scrollArea->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr,
                                         scrollArea);
    const auto preferredWidth = contentWidth + margins.left() + margins.right();
    widgets::fitWindowToContent(this, parent ? parent->screen() : this->screen(),
                                QSize(preferredWidth, sizeHint().height()));
}

const QList<QUuid> &SelectChannelFiltersDialog::getSelection() const
{
    return this->currentSelection_;
}

}  // namespace chatterino
