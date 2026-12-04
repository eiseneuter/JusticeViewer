// Die einfachen Seiten des Vorschaubereichs: Über-Seite, Bildvorschau, Hinweisseite.
#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QScrollArea;
class QSlider;

namespace jv {

class ScaledImageLabel;

QPixmap loadPreviewPixmap(const QString &path);   // berücksichtigt die EXIF-Ausrichtung

class AboutPage : public QWidget
{
    Q_OBJECT
public:
    explicit AboutPage(QWidget *parent = nullptr);
};

class ImagePreviewPage : public QWidget
{
    Q_OBJECT
public:
    explicit ImagePreviewPage(QWidget *parent = nullptr);
    void showImage(const QString &path);
    void clear();
    QSlider *zoomSlider() const { return m_slider; }

private:
    void applyZoom(int sliderValue);
    QScrollArea *m_scroll;
    ScaledImageLabel *m_label;
    QSlider *m_slider;
};

// Mittig gesetzter Hinweistext, z. B. "Preview not avaliable …".
class MessagePage : public QWidget
{
    Q_OBJECT
public:
    explicit MessagePage(QWidget *parent = nullptr);
    void setMessage(const QString &text);

private:
    QLabel *m_label;
};

} // namespace jv
