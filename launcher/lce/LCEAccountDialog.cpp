// SPDX-License-Identifier: GPL-3.0-only
#include "LCEAccountDialog.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "FileSystem.h"
#include "lce/LCE.h"
#include "lce/LCEInstance.h"
#include "lce/LCETasks.h"

LCEAccountDialog::LCEAccountDialog(QWidget* parent, const QString& username, const QString& uid) : QDialog(parent)
{
    setWindowTitle(username.isEmpty() ? tr("Add LCE Account") : tr("Edit LCE Account"));
    m_name = new QLineEdit(username, this);
    m_name->setPlaceholderText("Player");
    m_name->setMaxLength(32);
    m_uid = new QLineEdit(uid.isEmpty() ? LCE::newUid() : uid, this);
    auto* generate = new QPushButton(tr("Generate"), this);
    auto* import = new QPushButton(tr("From instance..."), this);
    auto* uidRow = new QHBoxLayout();
    uidRow->addWidget(m_uid, 1);
    uidRow->addWidget(generate);
    uidRow->addWidget(import);

    auto* form = new QFormLayout();
    form->addRow(tr("Username:"), m_name);
    form->addRow(tr("UID:"), uidRow);

    auto* hint = new QLabel(tr("Legacy Console Edition identifies players by their UID (uid.dat). Keep the same UID to keep "
                               "your identity on servers and in shared worlds; give every player a different one."),
                            this);
    hint->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &LCEAccountDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &LCEAccountDialog::reject);
    connect(generate, &QPushButton::clicked, this, [this] { m_uid->setText(LCE::newUid()); });
    connect(import, &QPushButton::clicked, this, &LCEAccountDialog::importFromInstance);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(hint);
    layout->addWidget(buttons);
    resize(520, sizeHint().height());
}

QString LCEAccountDialog::username() const
{
    return m_name->text().trimmed();
}

QString LCEAccountDialog::uid() const
{
    return m_uid->text().trimmed();
}

void LCEAccountDialog::importFromInstance()
{
    QStringList names;
    QStringList uids;
    for (auto* inst : LCE::allInstances()) {
        QFile f(FS::PathCombine(inst->gameRoot(), "uid.dat"));
        if (f.open(QIODevice::ReadOnly)) {
            const auto uid = QString::fromUtf8(f.readAll()).trimmed();
            if (!uid.isEmpty()) {
                names << QString("%1 (%2)").arg(inst->name(), uid);
                uids << uid;
            }
        }
    }
    if (names.isEmpty()) {
        QMessageBox::information(this, tr("Import UID"), tr("No LCE instance has a uid.dat yet."));
        return;
    }
    bool ok = false;
    const auto choice = QInputDialog::getItem(this, tr("Import UID"), tr("Use the UID from:"), names, 0, false, &ok);
    if (ok)
        m_uid->setText(uids.at(names.indexOf(choice)));
}

void LCEAccountDialog::accept()
{
    if (username().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("The username cannot be empty."));
        return;
    }
    if (uid().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("The UID cannot be empty."));
        return;
    }
    if (username().size() > 16 &&
        QMessageBox::question(this, windowTitle(), tr("Names longer than 16 characters may be cut off in-game. Use it anyway?")) !=
            QMessageBox::Yes)
        return;
    QDialog::accept();
}
