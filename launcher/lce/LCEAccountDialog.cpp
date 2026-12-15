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
    m_uid = new QLineEdit(uid.isEmpty() ? LCE::uidForUsername(username) : uid, this);
    // New accounts: the UID follows the username, so the same name always gets the same UID.
    m_uidFollowsName = uid.isEmpty();
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString& name) {
        if (m_uidFollowsName)
            m_uid->setText(LCE::uidForUsername(name));
    });
    connect(m_uid, &QLineEdit::textEdited, this, [this] { m_uidFollowsName = false; });
    auto* generate = new QPushButton(tr("From username"), this);
    auto* import = new QPushButton(tr("From instance..."), this);
    auto* emerald = new QPushButton(tr("From Emerald..."), this);
    emerald->setToolTip(tr("Use the username and UID from LCE Emerald Launcher"));
    emerald->setEnabled(!LCE::emeraldDataDir().isEmpty());
    auto* uidRow = new QHBoxLayout();
    uidRow->addWidget(m_uid, 1);
    uidRow->addWidget(generate);
    uidRow->addWidget(import);
    uidRow->addWidget(emerald);

    auto* form = new QFormLayout();
    form->addRow(tr("Username:"), m_name);
    form->addRow(tr("UID:"), uidRow);

    auto* hint = new QLabel(tr("Legacy Console Edition identifies players by their UID (uid.dat). The UID is made from the "
                               "username, so the same name always gets the same UID. Use \"From Emerald...\" to keep the "
                               "UID you already have in LCE Emerald Launcher."),
                            this);
    hint->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &LCEAccountDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &LCEAccountDialog::reject);
    generate->setToolTip(tr("Use the UID that belongs to this username (the same name always gives the same UID)"));
    connect(generate, &QPushButton::clicked, this, [this] {
        m_uidFollowsName = true;
        m_uid->setText(LCE::uidForUsername(this->username()));
    });
    connect(import, &QPushButton::clicked, this, &LCEAccountDialog::importFromInstance);
    connect(emerald, &QPushButton::clicked, this, &LCEAccountDialog::importFromEmerald);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(hint);

    // New account: start from the Emerald identity if there is one, so the player keeps their UID.
    if (username.isEmpty() && uid.isEmpty()) {
        const auto profiles = LCE::findEmeraldProfiles();
        if (!profiles.isEmpty()) {
            applyEmerald(profiles.first());
            auto* note = new QLabel(tr("Filled in from your LCE Emerald Launcher profile."), this);
            note->setWordWrap(true);
            layout->addWidget(note);
        }
    }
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
        QFile f(FS::PathCombine(inst->playerDataFolder(), "uid.dat"));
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
    if (ok) {
        m_uidFollowsName = false;
        m_uid->setText(uids.at(names.indexOf(choice)));
    }
}

void LCEAccountDialog::applyEmerald(const LCE::EmeraldProfile& profile)
{
    m_uidFollowsName = false;  // keep Emerald's UID even if the name is edited
    if (!profile.username.isEmpty())
        m_name->setText(profile.username);
    m_uid->setText(profile.uid);
}

void LCEAccountDialog::importFromEmerald()
{
    const auto profiles = LCE::findEmeraldProfiles();
    if (profiles.isEmpty()) {
        QMessageBox::information(this, tr("Import from Emerald"), tr("No uid.dat was found in LCE Emerald Launcher's instances."));
        return;
    }
    if (profiles.size() == 1) {
        applyEmerald(profiles.first());
        return;
    }
    QStringList names;
    for (const auto& p : profiles)
        names << QString("%1 (%2, %3)").arg(p.username.isEmpty() ? tr("no name") : p.username, p.uid, p.instance);
    bool ok = false;
    const auto choice = QInputDialog::getItem(this, tr("Import from Emerald"), tr("Use the UID from:"), names, 0, false, &ok);
    if (ok)
        applyEmerald(profiles.at(names.indexOf(choice)));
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
