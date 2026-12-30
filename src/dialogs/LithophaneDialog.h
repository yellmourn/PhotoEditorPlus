#pragma once

#include "Lithophane.h"
#include "dialogs/PreviewDialog.h"

// 3D > Photo to 3D Print: the photo as a panel for a 3D printer that shows it when light shines through.
class LithophaneDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `folder`, `name`: what the file window suggests.
    LithophaneDialog(const QImage& photo, const QString& folder, const QString& name, QWidget* parent = nullptr);
    QString savedTo() const { return m_saved; } // after OK

    // Works the panel out in full detail and writes it (.3mf or .stl). False = didn't work (`error`), or stopped (no error).
    bool save(const QString& path, QString* error);

protected:
    void accept() override;

private:
    struct Kept;
    void describe();
    QImage m_photo, m_small;
    QString m_folder, m_name, m_saved;
    std::shared_ptr<Kept> m_kept;
    double m_yaw = -20, m_pitch = 8;
    QPointF m_last;
    QLabel* m_info;
    QWidget *m_flat, *m_curved, *m_lamp, *m_wide, *m_lay;
};
