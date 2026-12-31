#pragma once

#include "UltraHdr.h"
#include "dialogs/PreviewDialog.h"

// File > Export > HDR Photo for Phones: a JPEG whose bright parts shine on HDR screens and that looks as usual elsewhere.
class PhoneHdrDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `info`: the photo's notes, for "All" and "Author and Copyright". `folder`, `name`: what the file window suggests.
    PhoneHdrDialog(const UltraHdr::Photo& photo, const std::vector<PsdKeep::Resource>& info, double dpi, const QString& folder, const QString& name, QWidget* parent = nullptr);
    QString savedTo() const { return m_saved; } // after OK
    bool save(const QString& path, QString* error);

protected:
    void accept() override;

private:
    struct Last;
    std::vector<PsdKeep::Resource> m_info;
    double m_dpi;
    QString m_folder, m_name, m_saved;
    std::shared_ptr<const UltraHdr::Photo> m_photo;
    std::shared_ptr<Last> m_last; // what the preview worked out
    QLabel* m_told;
};
