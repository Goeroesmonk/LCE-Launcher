// SPDX-License-Identifier: GPL-3.0-only
#include "LCEWorkshopDialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkReply>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <algorithm>

#include "Application.h"
#include "lce/LCE.h"
#include "ui/widgets/ProjectItem.h"

static const QString WorkshopUrl = "https://raw.githubusercontent.com/LCE-Hub/LCE-Workshop/refs/heads/main/";
constexpr QSize IconSize(64, 64);

LCEWorkshopDialog::LCEWorkshopDialog(LCEWorkshopContent content, QString editionId, QWidget* parent)
    : QDialog(parent), m_content(std::move(content)), m_editionId(std::move(editionId))
{
    setWindowTitle(m_content.title);
    resize(960, 600);
    auto* layout = new QVBoxLayout(this);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search the LCE Workshop..."));
    m_search->setClearButtonEnabled(true);
    layout->addWidget(m_search);

    auto* splitter = new QSplitter(this);
    splitter->setChildrenCollapsible(false);
    m_list = new QListWidget(splitter);
    m_list->setIconSize(IconSize);
    m_list->setItemDelegate(new ProjectItemDelegate(this));
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setAlternatingRowColors(true);
    auto* side = new QWidget(splitter);
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    m_picture = new QLabel(side);
    m_picture->setAlignment(Qt::AlignCenter);
    m_details = new QTextBrowser(side);
    m_details->setOpenExternalLinks(true);
    sideLayout->addWidget(m_picture);
    sideLayout->addWidget(m_details, 1);
    splitter->setSizes({ 480, 480 });
    layout->addWidget(splitter, 1);

    auto* bottom = new QHBoxLayout();
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_retry = new QPushButton(tr("Try Again"), this);
    m_retry->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_download = buttons->addButton(tr("Download"), QDialogButtonBox::ActionRole);
    m_download->setEnabled(false);
    bottom->addWidget(m_status, 1);
    bottom->addWidget(m_retry);
    bottom->addWidget(buttons);
    layout->addLayout(bottom);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_retry, &QPushButton::clicked, this, &LCEWorkshopDialog::loadList);
    connect(m_download, &QPushButton::clicked, this, &LCEWorkshopDialog::download);
    connect(m_search, &QLineEdit::textChanged, this, &LCEWorkshopDialog::filter);
    connect(m_list, &QListWidget::currentItemChanged, this, &LCEWorkshopDialog::showSelected);
    m_search->setFocus();
    loadList();
}

void LCEWorkshopDialog::loadList()
{
    m_retry->hide();
    m_status->setText(tr("Loading the list..."));
    auto* reply = APPLICATION->network()->get(LCE::makeRequest(QUrl(WorkshopUrl + "registry.json")));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_status->setText(tr("The list could not be loaded: %1").arg(reply->errorString()));
            m_retry->show();
            return;
        }
        parseList(reply->readAll());
        if (m_packages.isEmpty()) {
            m_status->setText(tr("The list could not be read."));
            m_retry->show();
            return;
        }
        m_status->clear();
        fill();
        loadPictures();
    });
}

void LCEWorkshopDialog::parseList(const QByteArray& json)
{
    m_packages.clear();
    static const QRegularExpression safeId("^[\\w-][\\w.-]*$");
    for (const auto& value : QJsonDocument::fromJson(json).object().value("packages").toArray()) {
        const auto o = value.toObject();
        Package p;
        p.id = o.value("id").toString();
        if (!o.value("category").toArray().contains(m_content.category) || !safeId.match(p.id).hasMatch())
            continue;
        const auto fileUrl = [&p](const QString& name) {
            return QUrl(WorkshopUrl + p.id + '/' + QString::fromLatin1(QUrl::toPercentEncoding(name)));
        };
        bool known = true;
        const auto zips = o.value("zips").toObject();
        static const QRegularExpression part("^(.+\\.zip)\\.\\d+$", QRegularExpression::CaseInsensitiveOption);
        for (auto it = zips.begin(); it != zips.end(); ++it) {  // sorted by name, so parts are in order
            known = known && m_content.destinations.contains(it.value().toString());
            if (const auto match = part.match(it.key()); match.hasMatch() && zips.contains(match.captured(1))) {
                p.archives.last() << fileUrl(it.key());
                continue;
            }
            known = known && it.key().endsWith(".zip", Qt::CaseInsensitive);
            p.archives << QList<QUrl>{ fileUrl(it.key()) };
        }
        if (!known || p.archives.isEmpty())
            continue;
        p.name = o.value("name").toString().simplified();
        p.author = o.value("author").toString().simplified();
        p.version = o.value("version").toString();
        p.description = o.value("description").toString().trimmed();
        const auto more = o.value("extended_description").toString().trimmed();
        if (more.startsWith(p.description))
            p.description = more;
        else if (!more.isEmpty())
            p.description += "\n\n" + more;
        for (const auto& edition : o.value("required_versions").toArray())
            p.editions << edition.toString();
        if (!o.value("thumbnail").toString().isEmpty())
            p.picture = fileUrl(o.value("thumbnail").toString());
        m_packages << p;
    }
    std::sort(m_packages.begin(), m_packages.end(), [](const Package& a, const Package& b) { return a.name.localeAwareCompare(b.name) < 0; });
}

void LCEWorkshopDialog::fill()
{
    m_list->clear();
    for (const auto& p : m_packages) {
        auto* item = new QListWidgetItem(m_list);
        item->setData(UserDataTypes::TITLE, p.name);
        item->setData(UserDataTypes::DESCRIPTION, tr("By %1. %2").arg(p.author, p.description));
        item->setData(UserDataTypes::INSTALLED, m_content.installed.contains(p.id));
        item->setIcon(QIcon::fromTheme(m_content.icon));
        item->setSizeHint(QSize(0, IconSize.height() + 8));
    }
    filter();
}

void LCEWorkshopDialog::filter()
{
    const auto text = m_search->text().trimmed();
    int shown = 0;
    for (int i = 0; i < m_list->count(); i++) {
        const auto& p = m_packages[i];
        const bool match = p.name.contains(text, Qt::CaseInsensitive) || p.author.contains(text, Qt::CaseInsensitive) ||
                           p.description.contains(text, Qt::CaseInsensitive);
        m_list->item(i)->setHidden(!match);
        shown += match;
    }
    if (!m_packages.isEmpty())
        m_status->setText(shown == 0 ? tr("Nothing found.") : QString());
}

void LCEWorkshopDialog::loadPictures()
{
    for (int i = 0; i < m_packages.size(); i++) {
        const auto& p = m_packages[i];
        if (!p.picture.isValid())
            continue;
        auto* reply = APPLICATION->network()->get(LCE::makeRequest(p.picture));
        connect(reply, &QNetworkReply::finished, this, [this, reply, i, id = p.id] {
            reply->deleteLater();
            QPixmap picture;
            if (reply->error() != QNetworkReply::NoError || !picture.loadFromData(reply->readAll()) || i >= m_list->count() ||
                m_packages[i].id != id)
                return;
            // The full pictures are large; keep what is shown.
            picture = picture.scaled(QSize(480, 270), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_pictures[id] = picture;
            QPixmap square = picture.scaled(IconSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            square = square.copy((square.width() - IconSize.width()) / 2, (square.height() - IconSize.height()) / 2, IconSize.width(),
                                 IconSize.height());
            m_list->item(i)->setIcon(QIcon(square));
            if (m_list->currentRow() == i)
                showSelected();
        });
    }
}

const LCEWorkshopDialog::Package* LCEWorkshopDialog::selected() const
{
    const int row = m_list->currentRow();
    return row >= 0 && row < m_packages.size() ? &m_packages[row] : nullptr;
}

bool LCEWorkshopDialog::fits(const Package& package) const
{
    // Nobody can tell for custom games.
    return package.editions.isEmpty() || package.editions.contains(m_editionId) || !LCE::edition(m_editionId) ||
           m_editionId == LCE::CustomEditionId;
}

void LCEWorkshopDialog::showSelected()
{
    const auto* p = selected();
    m_download->setEnabled(p != nullptr);
    m_picture->setPixmap(p ? m_pictures.value(p->id) : QPixmap());
    if (!p) {
        m_details->clear();
        return;
    }
    m_download->setText(m_content.installed.contains(p->id) ? tr("Download Again") : tr("Download"));
    QStringList names;
    for (const auto& id : p->editions) {
        const auto* edition = LCE::edition(id);
        names << (edition ? edition->name : id);
    }
    auto html = QString("<h2>%1</h2><p>%2</p>").arg(p->name.toHtmlEscaped(), tr("By %1, version %2").arg(p->author, p->version).toHtmlEscaped());
    if (!names.isEmpty())
        html += QString("<p><b>%1</b></p>").arg(tr("Made for: %1").arg(names.join(", ")).toHtmlEscaped());
    html += "<p>" + p->description.toHtmlEscaped().replace('\n', "<br>") + "</p>";
    m_details->setHtml(html);
}

void LCEWorkshopDialog::download()
{
    const auto* p = selected();
    if (!p)
        return;
    const auto package = *p;
    if (!fits(package) &&
        QMessageBox::question(this, m_content.title,
                              tr("\"%1\" was made for other games and may not work in this one. Download it anyway?").arg(package.name)) != QMessageBox::Yes)
        return;
    int added = 0;
    for (const auto& parts : package.archives) {
        const auto task = m_content.task(parts, package.id, package.name);
        if (!LCE::runWorldTask(this, m_content.title, *task))
            break;
        added += task->added();
    }
    if (added == 0)
        return;
    m_content.installed << package.id;
    m_list->currentItem()->setData(UserDataTypes::INSTALLED, true);
    showSelected();
    m_status->setText(tr("\"%1\" was added.").arg(package.name));
}
