#pragma once

#include "PhotoInfo.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QTableWidget;

// File > File Info: title, author, copyright and keywords to fill in, and what the camera wrote down.
class FileInfoDialog : public QDialog
{
    Q_OBJECT
public:
    FileInfoDialog(const std::vector<PsdKeep::Resource>& info, const QString& fileName, QWidget* parent = nullptr);
    std::vector<PsdKeep::Resource> result() const; // everything, with the changes made here

private:
    PhotoInfo::Details fields() const;
    void fill(const PhotoInfo::Details& d);
    void showCamera();

    std::vector<PsdKeep::Resource> m_info;
    PhotoInfo::Details m_shown;
    QLineEdit *m_title, *m_author, *m_keywords, *m_url, *m_city, *m_state, *m_country;
    QPlainTextEdit *m_description, *m_notice;
    QComboBox *m_copyright, *m_rating;
    QTableWidget* m_camera;
    QLabel* m_none;
};
