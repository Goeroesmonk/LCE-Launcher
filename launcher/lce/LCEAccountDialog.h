// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDialog>

#include "lce/LCE.h"

class QLineEdit;

/** Username + UID editor for Legacy Console Edition accounts (like Emerald's profile/UID settings). */
class LCEAccountDialog : public QDialog {
    Q_OBJECT
   public:
    LCEAccountDialog(QWidget* parent, const QString& username = {}, const QString& uid = {});
    QString username() const;
    QString uid() const;

   public slots:
    void accept() override;

   private:
    void importFromInstance();
    void importFromEmerald();
    void applyEmerald(const LCE::EmeraldProfile& profile);

    QLineEdit* m_name;
    QLineEdit* m_uid;
    bool m_uidFollowsName = true;
};
