// SPDX-License-Identifier: GPL-3.0-only
#include "LCEVersionLists.h"

#include "meta/VersionList.h"
#include "tasks/Task.h"

#include <QPointer>
#include <QTimer>

namespace {
/** Reads a game's releases (from the cache unless forced) and fills the list. */
class LCEReleaseLoadTask : public Task {
   public:
    LCEReleaseLoadTask(LCEReleaseList* list, bool force) : m_list(list), m_force(force) {}

   protected:
    void executeTask() override
    {
        // Prism's version view deletes the task when it reports, so never report from inside start()
        QTimer::singleShot(0, this, [this] { load(); });
    }

   private:
    void load()
    {
        if (!m_list) {
            emitSucceeded();
            return;
        }
        const auto url = m_list->url();
        if (!LCE::isReleaseUrl(url)) {
            m_list->setInfo(std::nullopt);
            emitSucceeded();
            return;
        }
        setStatus(tr("Loading releases..."));
        LCE::fetchBranches(
            url, this,
            [this, url](std::optional<LCE::BranchInfo> info) {
                if (m_list && m_list->url() == url)
                    m_list->setInfo(info);
                emitSucceeded();
            },
            m_force);
    }

    QPointer<LCEReleaseList> m_list;
    bool m_force;
};

QString typeOf(const QString& branch)
{
    if (branch == "Stable")
        return QObject::tr("Release");
    if (branch == "Beta" || LCE::isBetaTag(branch))
        return QObject::tr("Beta");
    return QObject::tr("Development");
}
}  // namespace

void LCEReleaseList::setUrl(const QString& url)
{
    if (url == m_url)
        return;
    m_url = url;
    m_loaded = false;
    m_info.reset();
    rebuild();
}

void LCEReleaseList::setBranch(const QString& branch)
{
    if (branch == m_branch)
        return;
    m_branch = branch;
    rebuild();
}

void LCEReleaseList::setInfo(const std::optional<LCE::BranchInfo>& info)
{
    m_info = info;
    m_loaded = true;
    rebuild();
}

Task::Ptr LCEReleaseList::getLoadTask(bool forceReload)
{
    return Task::Ptr(new LCEReleaseLoadTask(this, forceReload));
}

void LCEReleaseList::rebuild()
{
    beginResetModel();
    m_versions.clear();
    if (m_info) {
        const auto& info = *m_info;
        if (m_mode == Mode::Branches) {
            bool first = true;
            for (const auto& branch : info.branches) {
                const auto builds = info.builds.value(branch);
                const auto label = info.branchLabel(branch);
                m_versions.append(std::make_shared<LCEReleaseVersion>(branch, label, typeOf(label),
                                                                      builds.isEmpty() ? QDateTime() : builds.first().published, first));
                first = false;
            }
        } else {
            bool first = true;
            const auto type = typeOf(info.branchLabel(m_branch));
            for (const auto& build : info.builds.value(m_branch)) {
                m_versions.append(std::make_shared<LCEReleaseVersion>(build.tag, build.tag, type, build.published, first));
                first = false;
            }
        }
    }
    endResetModel();
}

QVariant LCEReleaseList::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_versions.size())
        return {};
    const auto version = std::dynamic_pointer_cast<LCEReleaseVersion>(m_versions.at(index.row()));
    switch (role) {
        case RecommendedRole:
            return version && version->recommended();
        case Meta::VersionList::TimeRole:
            return version ? version->published() : QDateTime();
        case SortRole:  // Prism's version view sorts this high to low: keep our order (newest first)
            return int(m_versions.size() - index.row());
        default:
            return BaseVersionList::data(index, role);
    }
}

BaseVersionList::RoleList LCEReleaseList::providesRoles() const
{
    return { VersionPointerRole, VersionRole, VersionIdRole, TypeRole, RecommendedRole, Meta::VersionList::TimeRole };
}
