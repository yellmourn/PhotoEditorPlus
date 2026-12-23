#include "dialogs/CloudDialog.h"
#include "looks/Icons.h"

#include "FileFormats.h"
#include "cloud/CloudProviders.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kIcon = 112;
constexpr int kThumbsAtOnce = 4;

QIcon tile(const QImage& thumb, bool folder, const QString& ext, qreal dpr)
{
    QPixmap pm(QSize(kIcon, kIcon) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(folder ? Qt::transparent : QColor(0x30, 0x30, 0x30));
    QPainter p(&pm);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (folder) {
        Icons::get(":/icons/folder.svg").paint(&p, QRect(16, 16, kIcon - 32, kIcon - 32));
    } else if (!thumb.isNull()) {
        const QSizeF s = QSizeF(thumb.size()).scaled(kIcon - 10, kIcon - 10, Qt::KeepAspectRatio);
        p.drawImage(QRectF(QPointF((kIcon - s.width()) / 2, (kIcon - s.height()) / 2), s), thumb);
    } else {
        p.setPen(QPen(QColor(150, 150, 150), 1.4));
        p.drawRect(QRectF(34, 24, 44, 60));
        QFont f = p.font();
        f.setPixelSize(12);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(24, 24, 64, 60), Qt::AlignCenter, ext.toUpper().left(5));
    }
    p.end();
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected);
    return icon;
}

// What to do once at each service so that this program may sign in. Plain steps: the reader isn't a programmer.
QString steps(const QString& id)
{
    auto link = [](const char* url, const char* text) { return QString("<a href=\"%1\" style=\"color:#6cb4ff\">%2</a>").arg(url, text); };
    if (id == "gdrive")
        return "<ol>"
               "<li>Open " + link("https://console.cloud.google.com/auth/overview/personal?clientType=desktop", "Google's set-up page for personal use")
               + " and sign in with the Google account whose Drive you want to use.</li>"
               "<li>Let it create a new project, choose <b>Desktop app</b>, accept the terms and click <b>Continue</b>.</li>"
               "<li>In the box that says <b>OAuth client created</b>, click <b>Download JSON</b> before closing it "
               "(Google shows the secret only once).</li>"
               "<li>Open the " + link("https://console.cloud.google.com/apis/library/drive.googleapis.com", "Google Drive API page")
               + ", check that the same project is chosen at the top, and click <b>Enable</b>.</li>"
               "<li>Click <b>Use Downloaded File…</b> below and pick the file from step 3, then click <b>Connect</b>.</li></ol>";
    if (id == "dropbox")
        return "<ol>"
               "<li>Open the " + link("https://www.dropbox.com/developers/apps/create", "Dropbox app page") + " and sign in.</li>"
               "<li>Choose <b>Scoped access</b>, then <b>Full Dropbox</b>, type any name (it has to be one nobody else uses) and click <b>Create app</b>.</li>"
               "<li>On the <b>Permissions</b> tab, tick <b>files.metadata.read</b>, <b>files.content.read</b> and "
               "<b>files.content.write</b>, then click <b>Submit</b>.</li>"
               "<li>On the <b>Settings</b> tab, under <b>Redirect URIs</b>, add exactly <b>http://localhost:" + QString::number(kDropboxPort)
               + "/</b></li>"
               "<li>Copy the <b>App key</b> from the same tab, paste it below and click <b>Connect</b>. The App secret isn't needed.</li></ol>";
    return "<p>Microsoft only lets people with a (free) Azure account do this, and signing up for one asks for a payment card. "
           "The OneDrive folder on this PC, further down, needs none of it.</p><ol>"
           "<li>Open " + link("https://portal.azure.com/#view/Microsoft_AAD_RegisteredApps/ApplicationsListBlade", "App registrations")
           + ", sign in and click <b>New registration</b>.</li>"
           "<li>Type any name. Under <b>Supported account types</b> choose <b>Personal Microsoft accounts only</b>, then click <b>Register</b>.</li>"
           "<li>Open <b>Authentication</b>, click <b>Add a platform</b>, choose <b>Mobile and desktop applications</b>, "
           "type <b>http://localhost</b> as the custom address and click <b>Configure</b>.</li>"
           "<li>Open <b>Overview</b>, copy the <b>Application (client) ID</b>, paste it below and click <b>Connect</b>.</li></ol>";
}
} // namespace

CloudDialog::CloudDialog(Mode mode, const QStringList& openable, QWidget* parent)
    : QDialog(parent), m_mode(mode), m_openable(openable)
{
    setWindowTitle(mode == Open ? "Open from Cloud" : "Save to Cloud");
    resize(980, 640);

    m_services = new QListWidget(this);
    m_services->setFixedWidth(190);
    m_services->setIconSize(QSize(22, 22));
    for (CloudService* s : CloudService::all())
        (new QListWidgetItem(Icons::get(":/icons/cloud.svg"), s->title(), m_services))
            ->setSizeHint(QSize(0, 48)); // (padding from a style sheet makes Qt draw the icons twice)

    m_pages = new QStackedWidget(this);

    // ---------------------------------------------------------------- set-up and sign-in
    auto* area = new QScrollArea(m_pages);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto* setup = new QWidget(area);
    auto* sl = new QVBoxLayout(setup);
    sl->setContentsMargins(20, 12, 20, 12);
    sl->setSpacing(10);
    m_setupTitle = new QLabel(setup);
    m_setupTitle->setStyleSheet("font-size: 18px; font-weight: 600;");
    m_steps = new QLabel(setup);
    m_steps->setWordWrap(true);
    m_steps->setTextFormat(Qt::RichText);
    m_steps->setOpenExternalLinks(true);
    m_steps->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_keys = new QWidget(setup);
    auto* form = new QFormLayout(m_keys);
    form->setContentsMargins(0, 0, 0, 0);
    m_id = new QLineEdit(m_keys);
    m_secret = new QLineEdit(m_keys);
    m_secret->setEchoMode(QLineEdit::Password);
    m_secretLabel = new QLabel("Client secret:", m_keys);
    m_idLabel = new QLabel(m_keys);
    form->addRow(m_idLabel, m_id);
    form->addRow(m_secretLabel, m_secret);
    m_loadKeys = new QPushButton(QString::fromUtf8("Use Downloaded File…"), setup);
    m_connect = new QPushButton("Connect", setup);
    m_connect->setDefault(true);
    m_changeKeys = new QPushButton("Change Key", setup);
    auto* row = new QHBoxLayout;
    row->addWidget(m_loadKeys);
    row->addWidget(m_connect);
    row->addWidget(m_changeKeys);
    row->addStretch();
    m_setupNote = new QLabel(setup);
    m_setupNote->setWordWrap(true);
    auto* line = new QFrame(setup);
    m_line = line;
    line->setFrameShape(QFrame::HLine);
    line->setStyleSheet("color: #3a3a3a;");
    m_localText = new QLabel(setup);
    m_localText->setWordWrap(true);
    m_localBtn = new QPushButton(setup);
    m_photosBtn = new QPushButton("Open from iCloud Photos", setup);
    m_chooseBtn = new QPushButton(QString::fromUtf8("Choose the Folder…"), setup);
    sl->addWidget(m_setupTitle);
    sl->addWidget(m_steps);
    sl->addWidget(m_keys);
    sl->addLayout(row);
    sl->addWidget(m_setupNote);
    sl->addSpacing(6);
    sl->addWidget(line);
    sl->addWidget(m_localText);
    for (QPushButton* b : {m_localBtn, m_photosBtn, m_chooseBtn})
        sl->addWidget(b, 0, Qt::AlignLeft);
    sl->addStretch();
    area->setWidget(setup);
    m_pages->addWidget(area);

    // ---------------------------------------------------------------- browser
    auto* browse = new QWidget(m_pages);
    auto* bl = new QVBoxLayout(browse);
    bl->setContentsMargins(8, 0, 0, 0);
    auto* top = new QHBoxLayout;
    m_crumbs = new QWidget(browse);
    auto* cl = new QHBoxLayout(m_crumbs);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);
    m_search = new QLineEdit(browse);
    m_search->setPlaceholderText("Search by name");
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(190);
    m_newFolder = new QPushButton("New Folder", browse);
    m_newFolder->setVisible(mode == Save);
    m_account = new QPushButton(browse);
    m_account->setToolTip("The account you're signed in to");
    top->addWidget(m_crumbs, 1);
    top->addWidget(m_search);
    top->addWidget(m_newFolder);
    top->addWidget(m_account);
    m_list = new QListWidget(browse);
    m_list->setViewMode(QListView::IconMode);
    m_list->setIconSize(QSize(kIcon, kIcon));
    m_list->setGridSize(QSize(kIcon + 30, kIcon + 50));
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setWordWrap(true);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setSelectionMode(mode == Open ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection);
    bl->addLayout(top);
    bl->addWidget(m_list, 1);
    if (mode == Save) {
        auto* nameRow = new QHBoxLayout;
        m_name = new QLineEdit(browse);
        m_format = new QComboBox(browse);
        for (const FileFormats::Format& f : FileFormats::writable())
            m_format->addItem(f.name + " (." + f.ext + ")", f.ext);
        nameRow->addWidget(new QLabel("File name:", browse));
        nameRow->addWidget(m_name, 1);
        nameRow->addWidget(m_format);
        bl->addLayout(nameRow);
        connect(m_name, &QLineEdit::textChanged, this, &CloudDialog::updateButtons);
    }
    m_pages->addWidget(browse);

    // ---------------------------------------------------------------- bottom row
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    m_bar = new QProgressBar(this);
    m_bar->setFixedWidth(180);
    m_bar->hide();
    m_ok = new QPushButton(mode == Open ? "Open" : "Save", this);
    m_cancel = new QPushButton("Cancel", this);
    for (QPushButton* b : {m_loadKeys, m_connect, m_changeKeys, m_localBtn, m_photosBtn, m_chooseBtn, m_newFolder, m_account, m_ok, m_cancel})
        b->setAutoDefault(false);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_note, 1);
    bottom->addWidget(m_bar);
    bottom->addWidget(m_ok);
    bottom->addWidget(m_cancel);

    auto* mid = new QHBoxLayout;
    mid->addWidget(m_services);
    mid->addWidget(m_pages, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(mid, 1);
    lay->addLayout(bottom);

    // ---------------------------------------------------------------- behaviour
    connect(m_services, &QListWidget::currentRowChanged, this, &CloudDialog::chooseService);
    connect(m_connect, &QPushButton::clicked, this, &CloudDialog::connectAccount);
    connect(m_changeKeys, &QPushButton::clicked, this, [this] { m_editKeys = true; fillSetup(); });
    connect(m_loadKeys, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Use Downloaded File", {}, "Google's key file (*.json)");
        if (f.isEmpty())
            return;
        QFile file(f);
        const QJsonObject o = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.read(65536)).object().value("installed").toObject()
                                                             : QJsonObject();
        if (o.value("client_id").toString().isEmpty() || o.value("client_secret").toString().isEmpty()) {
            m_setupNote->setText("That isn't the file from step 3 (or the app type there wasn't \"Desktop app\").");
            return;
        }
        m_id->setText(o.value("client_id").toString());
        m_secret->setText(o.value("client_secret").toString());
        m_setupNote->setText("The keys are filled in. Click Connect.");
    });
    connect(m_localBtn, &QPushButton::clicked, this, [this] {
        m_localFolder = m_service->syncedFolder();
        accept();
    });
    connect(m_photosBtn, &QPushButton::clicked, this, [this] {
        m_localFolder = ICloudFolders::onThisPc().photos;
        accept();
    });
    connect(m_chooseBtn, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, "Where Is Your iCloud Drive Folder?", QDir::homePath());
        if (d.isEmpty())
            return;
        ICloudFolders::choose(d);
        updateServices();
        fillSetup();
    });
    connect(m_account, &QPushButton::clicked, this, [this] {
        QMenu menu(this);
        menu.addAction(m_service->account())->setEnabled(false);
        const QAction* out = menu.addAction("Sign Out");
        if (menu.exec(m_account->mapToGlobal(QPoint(0, m_account->height()))) == out) {
            m_service->signOut();
            updateServices();
            showPage();
        }
    });
    connect(m_newFolder, &QPushButton::clicked, this, &CloudDialog::newFolder);
    connect(m_list, &QListWidget::itemDoubleClicked, this, &CloudDialog::activate);
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this] {
        if (m_mode == Save) { // clicking a file takes over its name
            const QList<CloudItem> c = chosen();
            if (c.size() == 1 && !c.first().folder) {
                const int f = m_format->findData(QFileInfo(c.first().name).suffix().toLower());
                if (f >= 0) {
                    m_name->setText(QFileInfo(c.first().name).completeBaseName());
                    m_format->setCurrentIndex(f);
                }
            }
        }
        updateButtons();
    });
    auto* wait = new QTimer(this);
    wait->setSingleShot(true);
    wait->setInterval(450);
    connect(m_search, &QLineEdit::textChanged, wait, qOverload<>(&QTimer::start));
    connect(wait, &QTimer::timeout, this, &CloudDialog::reload);
    connect(m_ok, &QPushButton::clicked, this, &CloudDialog::accepted);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        if (m_job)
            m_job->cancel(); // stops the download, the window stays
        else
            reject();
    });

    updateServices();
    int start = 0;
    const QString last = QSettings().value("cloud/last").toString();
    for (int i = 0; i < CloudService::all().size(); ++i) {
        if (last.isEmpty() ? CloudService::all()[i]->signedIn() : CloudService::all()[i]->id() == last) {
            start = i;
            break;
        }
    }
    m_services->setCurrentRow(start);
}

CloudDialog::~CloudDialog()
{
    if (m_signingIn)
        m_service->cancelSignIn();
    if (m_job)
        m_job->cancel();
}

void CloudDialog::setSaveName(const QString& base, const QString& ext)
{
    m_name->setText(base);
    m_format->setCurrentIndex(qMax(0, m_format->findData(ext)));
}

void CloudDialog::goTo(CloudService* s, const CloudSync::Trail& trail)
{
    m_services->setCurrentRow(int(CloudService::all().indexOf(s)));
    if (!trail.isEmpty() && s->signedIn()) {
        m_trail = trail;
        reload();
    }
}

void CloudDialog::say(const QString& text, bool error)
{
    m_note->setStyleSheet(error ? "color: #ff9a8a;" : "color: #a8a8a8;");
    m_note->setText(text);
}

void CloudDialog::updateServices()
{
    for (int i = 0; i < CloudService::all().size(); ++i) {
        CloudService* s = CloudService::all()[i];
        m_services->item(i)->setText(s->title() + "\n" + (s->folderOnly() ? (s->syncedFolder().isEmpty() ? "Not found on this PC" : "On this PC")
                                                                : s->signedIn() ? "Connected" : "Not connected"));
    }
}

void CloudDialog::chooseService(int row)
{
    if (row < 0)
        return;
    if (m_signingIn)
        m_service->cancelSignIn();
    m_service = CloudService::all()[row];
    QSettings().setValue("cloud/last", m_service->id());
    m_editKeys = false;
    m_trail = {m_service->places().first()};
    showPage();
}

void CloudDialog::showPage()
{
    ++m_round;
    m_loading = false;
    say({});
    if (m_service->signedIn()) {
        m_pages->setCurrentIndex(1);
        m_account->setText(m_service->account().isEmpty() ? QString("Account") : m_service->account());
        const QSignalBlocker b(m_search);
        m_search->clear();
        reload();
    } else {
        m_pages->setCurrentIndex(0);
        m_setupNote->clear();
        fillSetup();
    }
    updateButtons();
}

// ------------------------------------------------------------------ set-up and sign-in

// iCloud has no sign-in for other companies' programs, only the folder that Apple's own program keeps on the PC.
void CloudDialog::fillICloud()
{
    const ICloudFolders f = ICloudFolders::onThisPc();
    const bool found = !f.drive.isEmpty() || (m_mode == Open && !f.photos.isEmpty());
    m_setupTitle->setText("iCloud");
    m_steps->setText(found
        ? QString("<p>Apple's iCloud app is on this PC. Files you open from its folder and save there again go to your other "
                  "devices by themselves. Large files may take a moment to open: they're downloaded first.</p>")
        : QString("<p>Apple doesn't let other programs sign in to iCloud, but its free app for Windows puts your iCloud files in a "
                  "folder that PhotoEditorPlus can use.</p><ol>"
                  "<li>Get <b>iCloud</b> from the <a href=\"https://apps.microsoft.com/detail/9pktq5699m62\" style=\"color:#6cb4ff\">Microsoft Store</a> "
                  "and sign in with your Apple Account (<a href=\"https://support.apple.com/102595\" style=\"color:#6cb4ff\">Apple's guide</a>).</li>"
                  "<li>Turn on <b>iCloud Drive</b> there, and <b>Photos</b> if you want those too.</li>"
                  "<li>Open this window again.</li></ol>"));
    for (QWidget* w : std::initializer_list<QWidget*>{m_keys, m_loadKeys, m_connect, m_changeKeys, m_line})
        w->hide();
    m_localText->setText(!f.drive.isEmpty() ? "Your iCloud Drive folder: " + QDir::toNativeSeparators(f.drive)
                                            : QString("Is iCloud Drive already on this PC, in a place of its own? Then show PhotoEditorPlus where."));
    m_localBtn->setVisible(!f.drive.isEmpty());
    m_localBtn->setText(m_mode == Open ? "Open from iCloud Drive" : "Save to iCloud Drive");
    m_photosBtn->setVisible(m_mode == Open && !f.photos.isEmpty()); // (new pictures are added in Apple's own way)
    m_chooseBtn->setVisible(true);
}

void CloudDialog::fillSetup()
{
    if (m_service->folderOnly()) {
        fillICloud();
        return;
    }
    m_photosBtn->hide();
    m_chooseBtn->hide();
    m_connect->show();
    m_line->show();
    const bool keys = m_service->hasKeys() && !m_editKeys;
    m_setupTitle->setText((keys ? "Sign in to " : "Connect ") + m_service->title());
    m_steps->setText(keys ? QString("<p>Your web browser opens so that you can sign in there. PhotoEditorPlus never sees your password.</p>")
                          : "<p>This is needed once. It gives your copy of PhotoEditorPlus its own key to " + m_service->title() + ".</p>"
                                + steps(m_service->id()));
    m_keys->setVisible(!keys);
    m_id->setText(m_service->clientId());
    m_idLabel->setText(m_service->id() == "dropbox" ? "App key:" : "Client ID:");
    m_secret->clear();
    for (QWidget* w : std::initializer_list<QWidget*>{m_secret, m_secretLabel})
        w->setVisible(m_service->needsSecret());
    m_loadKeys->setVisible(!keys && m_service->id() == "gdrive");
    m_changeKeys->setVisible(keys);
    m_connect->setText(m_signingIn ? "Stop Waiting" : keys ? "Sign In" : "Connect");
    const QString local = m_service->syncedFolder();
    m_localText->setText(local.isEmpty()
            ? "No key needed: with " + m_service->title() + "'s own app installed on this PC, its folder shows up here and works right away."
            : "No key needed: " + m_service->title() + "'s own app is installed on this PC and keeps this folder in step: " + local);
    m_localBtn->setVisible(!local.isEmpty());
    m_localBtn->setText("Use the " + m_service->title() + " Folder on This PC");
}

void CloudDialog::connectAccount()
{
    if (m_signingIn) {
        m_service->cancelSignIn();
        return;
    }
    if (!m_keys->isHidden()) {
        const QString key = m_id->text().trimmed(), secret = m_secret->text().trimmed();
        if (key.isEmpty() || (m_service->needsSecret() && secret.isEmpty())) {
            m_setupNote->setText(m_service->needsSecret() ? "Fill in the client ID and the client secret first."
                                                          : "Paste the key first.");
            return;
        }
        m_service->setKeys(key, secret);
    }
    m_editKeys = false;
    m_signingIn = true;
    fillSetup();
    m_setupNote->setText("Waiting for you to sign in, in the web browser…");
    const QPointer<CloudDialog> self(this);
    CloudService* s = m_service;
    s->signIn([self, s](const QString& error) {
        if (!self)
            return;
        self->m_signingIn = false;
        self->updateServices();
        if (self->m_service != s)
            return;
        if (error.isEmpty()) {
            self->raise();
            self->activateWindow();
            self->showPage();
        } else {
            self->fillSetup();
            self->m_setupNote->setText(error);
        }
    });
}

// ------------------------------------------------------------------ browsing

void CloudDialog::updateTrail()
{
    auto* l = static_cast<QHBoxLayout*>(m_crumbs->layout());
    while (QLayoutItem* it = l->takeAt(0)) {
        if (it->widget()) {
            it->widget()->hide();
            it->widget()->deleteLater(); // (one of them may be the button being clicked)
        }
        delete it;
    }
    const int skip = m_trail.size() > 4 ? int(m_trail.size()) - 3 : 1; // long ways lose their middle
    for (int i = 0; i < m_trail.size(); ++i) {
        if (i > 0 && i < skip)
            continue;
        if (i > 0)
            l->addWidget(new QLabel(i == skip && skip > 1 ? QString::fromUtf8(" › … › ") : QString::fromUtf8(" › "), m_crumbs));
        auto* b = new QToolButton(m_crumbs);
        b->setAutoRaise(true);
        b->setText(QFontMetrics(b->font()).elidedText(m_trail[i].title, Qt::ElideMiddle, 160));
        if (i == 0 && m_service->places().size() > 1) {
            auto* menu = new QMenu(b);
            for (const CloudService::Place& p : m_service->places())
                menu->addAction(p.title, this, [this, p] { m_trail = {p}; m_search->clear(); reload(); });
            b->setMenu(menu);
            b->setPopupMode(QToolButton::MenuButtonPopup);
        }
        connect(b, &QToolButton::clicked, this, [this, i] {
            m_trail.resize(i + 1);
            const QSignalBlocker block(m_search);
            m_search->clear();
            reload();
        });
        l->addWidget(b);
    }
    l->addStretch();
}

void CloudDialog::enter(const CloudItem& folder)
{
    if (m_searching) // where it lies isn't known
        m_trail = {m_service->places().first()};
    m_trail.push_back({folder.id, folder.name});
    const QSignalBlocker b(m_search);
    m_search->clear();
    reload();
}

void CloudDialog::reload()
{
    if (!m_service->signedIn() || m_busy)
        return;
    ++m_round;
    m_items.clear();
    m_list->clear();
    m_thumbQueue.clear();
    m_folderCount = 0;
    m_complete = false;
    m_searching = !m_search->text().trimmed().isEmpty();
    updateTrail();
    say("Loading…");
    fetch({});
}

void CloudDialog::fetch(const QString& next)
{
    m_loading = true;
    updateButtons();
    const QPointer<CloudDialog> self(this);
    const int round = m_round;
    auto got = [self, round](const QVector<CloudItem>& items, const QString& more, const QString& error) {
        if (!self || round != self->m_round)
            return;
        if (!error.isEmpty()) {
            self->m_loading = false;
            if (!self->m_service->signedIn()) { // the sign-in ran out
                self->updateServices();
                self->showPage();
                self->m_setupNote->setText(error);
                return;
            }
            self->say(error, true);
            self->updateButtons();
            return;
        }
        self->addItems(items);
        if (!more.isEmpty() && self->m_items.size() < 20000) {
            self->fetch(more);
            return;
        }
        self->m_loading = false;
        self->m_complete = true;
        const int shown = self->m_list->count();
        const int hidden = int(self->m_items.size()) - shown;
        QString t = shown == 0 ? QString(self->m_searching ? "Nothing found." : "Nothing to show in this folder.") : QString();
        if (hidden > 0)
            t += QString("%1%2 not shown: PhotoEditorPlus can't open %3.").arg(t.isEmpty() ? "" : " ").arg(hidden == 1 ? QString("1 file is")
                     : QString("%1 files are").arg(hidden)).arg(hidden == 1 ? "it" : "them");
        self->say(t);
        self->updateButtons();
    };
    if (m_searching)
        m_service->search(m_search->text().trimmed(), next, got);
    else
        m_service->list(m_trail.last().id, next, got);
}

bool CloudDialog::canOpen(const CloudItem& i) const
{
    return i.folder || m_openable.contains(QFileInfo(i.name).suffix().toLower());
}

void CloudDialog::addItems(const QVector<CloudItem>& items)
{
    for (const CloudItem& i : items) {
        const int index = int(m_items.size());
        m_items << i;
        if (!canOpen(i))
            continue;
        auto* it = new QListWidgetItem(tile({}, i.folder, QFileInfo(i.name).suffix(), devicePixelRatioF()), i.name);
        it->setData(Qt::UserRole, index);
        it->setToolTip(i.folder ? i.name
                                : i.name + "\n" + QLocale().formattedDataSize(i.size)
                               + (i.modified.isValid() ? "\n" + QLocale().toString(i.modified.toLocalTime(), QLocale::ShortFormat) : QString()));
        // Folders first, whatever order the service sends them in.
        m_list->insertItem(i.folder ? m_folderCount++ : m_list->count(), it);
        if (!i.folder && index < 600)
            m_thumbQueue << it;
    }
    nextThumb();
}

void CloudDialog::nextThumb()
{
    while (m_thumbsRunning < kThumbsAtOnce && !m_thumbQueue.isEmpty()) {
        QListWidgetItem* entry = m_thumbQueue.takeFirst();
        const CloudItem item = m_items[entry->data(Qt::UserRole).toInt()];
        ++m_thumbsRunning;
        const QPointer<CloudDialog> self(this);
        const int round = m_round;
        m_service->thumbnail(item, [self, round, entry](const QImage& img) {
            if (!self)
                return;
            --self->m_thumbsRunning;
            if (round == self->m_round && !img.isNull()) // (same round: the list still holds it)
                entry->setIcon(tile(img, false, {}, self->devicePixelRatioF()));
            // (not from in here: services without a picture answer at once)
            QTimer::singleShot(0, self, &CloudDialog::nextThumb);
        });
    }
}

QList<CloudItem> CloudDialog::chosen() const
{
    QList<CloudItem> r;
    for (const QListWidgetItem* it : m_list->selectedItems())
        r << m_items[it->data(Qt::UserRole).toInt()];
    return r;
}

void CloudDialog::activate(QListWidgetItem* it)
{
    if (m_busy || !it)
        return;
    const CloudItem i = m_items[it->data(Qt::UserRole).toInt()];
    if (i.folder)
        enter(i);
    else
        accepted();
}

void CloudDialog::keyPressEvent(QKeyEvent* e)
{
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && m_pages->currentIndex() == 0) {
        if (!m_signingIn && !m_service->folderOnly())
            connectAccount();
    } else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        if (m_list->hasFocus() && m_list->currentItem())
            activate(m_list->currentItem());
        else if (!m_search->hasFocus() && m_ok->isEnabled())
            accepted();
    } else if (e->key() == Qt::Key_Backspace && m_list->hasFocus() && m_trail.size() > 1 && !m_busy) {
        m_trail.removeLast();
        reload();
    } else if (e->key() == Qt::Key_Escape && m_job) {
        m_job->cancel();
    } else {
        QDialog::keyPressEvent(e);
    }
}

void CloudDialog::updateButtons()
{
    bool ok = m_pages->currentIndex() == 1 && !m_busy;
    if (m_mode == Open)
        ok = ok && !chosen().isEmpty();
    else // the list has to be complete, to know whether the name is taken
        ok = ok && !m_name->text().trimmed().isEmpty() && !m_searching && m_complete && m_trail.first().id != "@shared";
    m_ok->setEnabled(ok);
    m_newFolder->setEnabled(!m_busy && !m_loading && !m_searching && !m_trail.isEmpty() && m_trail.first().id != "@shared");
}

void CloudDialog::setBusy(bool on)
{
    m_busy = on;
    for (QWidget* w : std::initializer_list<QWidget*>{m_services, m_crumbs, m_search, m_list, m_account})
        w->setEnabled(!on);
    m_bar->setVisible(on);
    m_cancel->setText(on ? "Stop" : "Cancel");
    updateButtons();
}

void CloudDialog::newFolder()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, "New Folder", "Name:", QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    if (name != CloudSync::safeName(name)) {
        say("A folder name can't contain \\ / : * ? \" < > |", true);
        return;
    }
    const QPointer<CloudDialog> self(this);
    const int round = m_round;
    m_service->createFolder(m_trail.last().id, name, [self, round](CloudService::Lookup r, const CloudItem& f, const QString& error) {
        if (!self || round != self->m_round)
            return;
        if (r == CloudService::Lookup::Found)
            self->enter(f);
        else
            self->say(error, true);
    });
}

// ------------------------------------------------------------------ results

void CloudDialog::accepted()
{
    if (!m_ok->isEnabled())
        return;
    m_mode == Open ? openSelected() : saveHere();
}

void CloudDialog::openSelected()
{
    const QList<CloudItem> all = chosen();
    if (all.size() == 1 && all.first().folder) {
        enter(all.first());
        return;
    }
    auto files = std::make_shared<QList<CloudItem>>();
    qint64 total = 0;
    for (const CloudItem& i : all)
        if (!i.folder) {
            *files << i;
            total += i.size;
        }
    if (files->isEmpty())
        return;
    m_job = std::make_shared<CloudJob>();
    m_opened.clear();
    m_bar->setRange(0, 1000);
    m_bar->setValue(0);
    setBusy(true);
    const QPointer<CloudDialog> self(this);
    const CloudSync::Trail trail = m_searching ? CloudSync::Trail{} : m_trail;
    auto before = std::make_shared<qint64>(0);
    auto next = std::make_shared<std::function<void()>>();
    // (`next` holds itself while files are left; clearing it at the end lets it go)
    *next = [self, files, total, trail, before, next] {
        if (!self) {
            QTimer::singleShot(0, qApp, [next] { *next = nullptr; });
            return;
        }
        if (files->isEmpty()) {
            self->m_job.reset();
            QTimer::singleShot(0, self, [next] { *next = nullptr; });
            self->accept();
            return;
        }
        const CloudItem i = files->takeFirst();
        self->say("Downloading " + i.name + "…");
        CloudSync::instance()->open(self->m_service, i, trail, self->m_job,
            [self, before, total](qint64 done, qint64) {
                if (self && total > 0)
                    self->m_bar->setValue(int((*before + done) * 1000 / total));
            },
            [self, before, i, next](const QString& path, const QString& error) {
                if (!self) {
                    QTimer::singleShot(0, qApp, [next] { *next = nullptr; });
                    return;
                }
                if (!error.isEmpty()) {
                    self->m_job.reset();
                    self->setBusy(false);
                    self->say(i.name + ": " + error, true);
                    QTimer::singleShot(0, self, [next] { *next = nullptr; });
                    return;
                }
                self->m_opened << path;
                *before += i.size;
                (*next)();
            });
    };
    (*next)();
}

void CloudDialog::saveHere()
{
    QString name = m_name->text().trimmed();
    const QString ext = m_format->currentData().toString();
    const FileFormats::Format* fmt = FileFormats::bySuffix(ext);
    if (!fmt || !fmt->exts.contains(QFileInfo(name).suffix().toLower()))
        name += "." + ext;
    if (name != CloudSync::safeName(name)) {
        say("A file name can't contain \\ / : * ? \" < > | or be longer than 120 letters.", true);
        return;
    }
    m_target = {{}, {}, m_trail.last().id, name};
    for (const CloudItem& i : std::as_const(m_items)) {
        if (i.name.compare(name, Qt::CaseInsensitive) != 0)
            continue;
        if (i.folder) {
            say("There already is a folder with that name.", true);
            return;
        }
        if (QMessageBox::question(this, "Save to Cloud", QString("\"%1\" is already in this folder. Replace it?").arg(i.name),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        m_target.itemId = i.id;
        m_target.rev = i.rev;
        m_target.name = i.name;
        break;
    }
    accept();
}
