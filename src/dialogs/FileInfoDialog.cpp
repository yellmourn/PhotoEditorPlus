#include "dialogs/FileInfoDialog.h"

#include "ExifData.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

FileInfoDialog::FileInfoDialog(const std::vector<PsdKeep::Resource>& info, const QString& fileName, QWidget* parent)
    : QDialog(parent), m_info(info)
{
    setWindowTitle("File Info: " + fileName);
    resize(620, 600);
    auto* tabs = new QTabWidget(this);

    auto* basic = new QWidget(tabs);
    auto* form = new QFormLayout(basic);
    m_title = new QLineEdit(basic);
    m_author = new QLineEdit(basic);
    m_description = new QPlainTextEdit(basic);
    m_description->setTabChangesFocus(true);
    m_keywords = new QLineEdit(basic);
    m_keywords->setPlaceholderText("Separate keywords with commas");
    m_rating = new QComboBox(basic);
    m_rating->addItem("No rating");
    for (int i = 1; i <= 5; ++i)
        m_rating->addItem(QString(i, QChar(0x2605)));
    m_copyright = new QComboBox(basic);
    m_copyright->addItems({"Not said", "Copyrighted", "Public Domain"});
    m_notice = new QPlainTextEdit(basic);
    m_notice->setTabChangesFocus(true);
    m_url = new QLineEdit(basic);
    m_city = new QLineEdit(basic);
    m_state = new QLineEdit(basic);
    m_country = new QLineEdit(basic);
    form->addRow("Title:", m_title);
    form->addRow("Author:", m_author);
    form->addRow("Description:", m_description);
    form->addRow("Keywords:", m_keywords);
    form->addRow("Rating:", m_rating);
    form->addRow("Copyright:", m_copyright);
    form->addRow("Copyright Notice:", m_notice);
    form->addRow("Copyright Web Page:", m_url);
    form->addRow("City:", m_city);
    form->addRow("State or Province:", m_state);
    form->addRow("Country:", m_country);
    tabs->addTab(basic, "Basic");

    auto* camera = new QWidget(tabs);
    auto* cl = new QVBoxLayout(camera);
    m_none = new QLabel("This picture has no camera details.", camera);
    cl->addWidget(m_none);
    m_camera = new QTableWidget(0, 2, camera);
    m_camera->horizontalHeader()->hide();
    m_camera->verticalHeader()->hide();
    m_camera->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_camera->horizontalHeader()->setStretchLastSection(true);
    m_camera->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_camera->setShowGrid(false);
    cl->addWidget(m_camera, 1);
    tabs->addTab(camera, "Camera Data");

    auto* place = new QPushButton("Remove Location", this);
    place->setToolTip("Takes out where the picture was taken, before you share it");
    auto* all = new QPushButton("Remove Everything", this);
    all->setToolTip("Takes out the author, the camera details and all other notes");
    connect(place, &QPushButton::clicked, this, [this] {
        m_info = PhotoInfo::withoutLocation(result());
        fill(PhotoInfo::details(m_info));
        showCamera();
    });
    connect(all, &QPushButton::clicked, this, [this] {
        m_info.erase(std::remove_if(m_info.begin(), m_info.end(), [](const PsdKeep::Resource& r) {
            return r.id == PhotoInfo::kIptc || r.id == PhotoInfo::kCopyright || r.id == PhotoInfo::kUrl || r.id == PhotoInfo::kExif
                   || r.id == PhotoInfo::kXmp;
        }), m_info.end());
        fill({});
        showCamera();
    });
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* note = new QLabel("Kept in PSD, JPEG, PNG, TIFF, WebP, HEIC, AVIF and JPEG XL files.", this);
    note->setStyleSheet("color: #9a9a9a;");
    auto* row = new QHBoxLayout;
    row->addWidget(place);
    row->addWidget(all);
    row->addStretch();
    row->addWidget(bb);
    auto* l = new QVBoxLayout(this);
    l->addWidget(tabs, 1);
    l->addWidget(note);
    l->addLayout(row);
    fill(PhotoInfo::details(m_info));
    showCamera();
}

void FileInfoDialog::fill(const PhotoInfo::Details& d)
{
    m_title->setText(d.title);
    m_author->setText(d.author);
    m_description->setPlainText(d.description);
    m_keywords->setText(d.keywords.join(", "));
    m_rating->setCurrentIndex(d.rating);
    m_copyright->setCurrentIndex(d.copyright < 0 ? 0 : d.copyright ? 1 : 2);
    m_notice->setPlainText(d.notice);
    m_url->setText(d.url);
    m_city->setText(d.city);
    m_state->setText(d.state);
    m_country->setText(d.country);
    for (QLineEdit* e : {m_title, m_author, m_keywords, m_url, m_city, m_state, m_country})
        e->setCursorPosition(0);
    m_shown = fields();
}

PhotoInfo::Details FileInfoDialog::fields() const
{
    PhotoInfo::Details d;
    d.title = m_title->text().trimmed();
    d.author = m_author->text().trimmed();
    d.description = m_description->toPlainText().trimmed();
    for (const QString& k : m_keywords->text().split(','))
        if (!k.trimmed().isEmpty() && !d.keywords.contains(k.trimmed()))
            d.keywords << k.trimmed();
    d.rating = m_rating->currentIndex();
    d.copyright = m_copyright->currentIndex() == 0 ? -1 : m_copyright->currentIndex() == 1 ? 1 : 0;
    d.notice = m_notice->toPlainText().trimmed();
    d.url = m_url->text().trimmed();
    d.city = m_city->text().trimmed();
    d.state = m_state->text().trimmed();
    d.country = m_country->text().trimmed();
    return d;
}

void FileInfoDialog::showCamera()
{
    const auto list = ExifData::describe(PhotoInfo::exif(m_info));
    m_none->setVisible(list.isEmpty());
    m_camera->setVisible(!list.isEmpty());
    m_camera->setRowCount(int(list.size()));
    for (int i = 0; i < list.size(); ++i) {
        m_camera->setItem(i, 0, new QTableWidgetItem(list[i].first));
        m_camera->setItem(i, 1, new QTableWidgetItem(list[i].second));
    }
}

std::vector<PsdKeep::Resource> FileInfoDialog::result() const
{
    const PhotoInfo::Details d = fields();
    return d == m_shown ? m_info : PhotoInfo::withDetails(m_info, d); // untouched stays byte for byte
}
