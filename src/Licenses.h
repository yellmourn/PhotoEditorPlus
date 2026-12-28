#pragma once

#include <QString>
#include <QStringList>

#include <vector>

// The licenses of this program and of everything by others in it: resources/licenses/licenses.json (groups of entries), the texts
// beside it or where the piece itself is (licenses.qrc). A new library, model or data file needs an entry there: the checks
// (PEP_STUDIO=about) compare the list with third_party/ and the catalog of AI models.
namespace Licenses {

struct Item {
    QString group;            // "Libraries", "AI models"...
    QString name, what;       // what it does here
    QString license, url;
    QStringList texts;        // files in :/licenses
    QStringList folders;      // in third_party/
    QStringList models, packs; // in resources/ai/models.json (the beginning of the model ids)
};

const std::vector<Item>& items(); // the first one is this program
QString text(const Item& item);   // the whole license, empty when there is only a web page

} // namespace Licenses
