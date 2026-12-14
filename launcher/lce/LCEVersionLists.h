// SPDX-License-Identifier: GPL-3.0-only
/*
 *  MultiLCE - version lists for Prism's version selector
 *
 *  Branches: the release groups of a game (Stable, Beta, nightly, ...), like Prism's Minecraft versions.
 *  Builds:   the releases in one branch, newest first, like Prism's mod loader versions.
 */
#pragma once

#include <QDateTime>
#include <QString>

#include "BaseVersionList.h"
#include "lce/LCE.h"

class LCEReleaseVersion : public BaseVersion {
   public:
    LCEReleaseVersion(QString id, QString name, QString type, QDateTime published, bool recommended)
        : m_id(std::move(id)), m_name(std::move(name)), m_type(std::move(type)), m_published(std::move(published)), m_recommended(recommended)
    {}
    QString descriptor() const override { return m_id; }
    QString name() const override { return m_name; }
    QString typeString() const override { return m_type; }
    QDateTime published() const { return m_published; }
    bool recommended() const { return m_recommended; }

   private:
    QString m_id;
    QString m_name;
    QString m_type;
    QDateTime m_published;
    bool m_recommended;
};

class LCEReleaseList : public BaseVersionList {
    Q_OBJECT
   public:
    enum class Mode { Branches, Builds };
    explicit LCEReleaseList(Mode mode, QObject* parent = nullptr) : BaseVersionList(parent), m_mode(mode) {}

    /** The game's download link (its releases are read from there). */
    void setUrl(const QString& url);
    /** Builds mode: the branch whose builds are listed. */
    void setBranch(const QString& branch);
    QString url() const { return m_url; }

    /** Fill the list from release info (empty when the link has no releases). */
    void setInfo(const std::optional<LCE::BranchInfo>& info);

    Task::Ptr getLoadTask(bool forceReload = false) override;
    bool isLoaded() const override { return m_loaded; }
    const BaseVersion::Ptr at(int i) const override { return m_versions.at(i); }
    int count() const override { return m_versions.size(); }
    void sortVersions() override {}
    QVariant data(const QModelIndex& index, int role) const override;
    RoleList providesRoles() const override;

   protected slots:
    void updateListData(QList<BaseVersion::Ptr>) override {}

   private:
    void rebuild();

    Mode m_mode;
    QString m_url;
    QString m_branch = "Stable";
    std::optional<LCE::BranchInfo> m_info;
    QList<BaseVersion::Ptr> m_versions;
    bool m_loaded = false;
};
