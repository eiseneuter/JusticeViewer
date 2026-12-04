// Textvorschau mit Editor, Suchen/Ersetzen und geteilter Ansicht: links der Text,
// rechts das Original (PDF oder Bild), beide Seiten laufen seitenweise synchron.
#pragma once

#include <QList>
#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;

namespace jv {

class PdfView;

class TextPreviewPanel : public QWidget
{
    Q_OBJECT
public:
    explicit TextPreviewPanel(QWidget *parent = nullptr);
    ~TextPreviewPanel() override;

    // Lädt den Text und richtet die rechte Seite für origPath ein (PDF / Bild / nichts).
    // splitSourcePath: abweichende Datei für die rechte Seite, z. B. das PDF zu einem Office-Dokument.
    void showDocument(const QString &txtPath, const QString &origPath,
                      const QString &splitSourcePath = QString());
    void clear();
    QString txtPath() const { return m_txtPath; }
    QString origPath() const { return m_origPath; }
    QString text() const;                 // aktueller Editorinhalt samt Kopfzeile

    bool isUnsaved() const { return m_unsaved; }
    bool save();                          // false und Fehlermeldung, wenn das Schreiben scheitert
    bool confirmLeave();                  // true = Ansicht darf verlassen werden
    // Nach einer Tag-Änderung von außen: nur die Kopfzeile aus der Datei übernehmen,
    // ungespeicherte Textänderungen bleiben erhalten.
    void reloadHeaderFromFile();

    bool isSplitEnabled() const { return m_splitEnabled; }
    void setSplitEnabled(bool enabled);

    QPlainTextEdit *editor() const { return m_editor; }
    QList<QWidget *> navigationWidgets() const;

signals:
    void saved(const QString &txtPath, const QString &origPath);
    void unsavedChanged(bool unsaved);
    void splitToggled(bool enabled);
    void loadFailed(const QString &txtPath);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // Wer gerade die andere Seite nachführt; solange das gesetzt ist, löst deren Bewegung nichts aus.
    enum class SyncSource { None, Text, Pdf };
    enum class SideMode { Placeholder, Image, Pdf };
    struct Marker {
        int block = 0;
        int page = 0;
        bool strict = false;   // nur saubere Markerzeilen sind Sprungziele
    };
    struct Hit {
        int start = 0;
        int length = 0;
    };

    QWidget *buildToolbar();
    void layoutFieldButtons();

    void onTextChanged();
    void setUnsaved(bool unsaved);
    void updateHistoryButtons();
    void updateSplitButton();

    void resetSearchFields();
    void refreshHits(bool jumpToFirst);
    void applyHitHighlights();
    void gotoHit(int step);
    void revealCurrentHit();
    void replaceHits();

    void updateSide();
    void setSideMode(SideMode mode, const QString &placeholder = QString());
    void applyPdfFit();
    void updatePageTab();
    void placePageTab();

    bool syncActive() const;
    void ensureMarkers();
    int pageOfBlock(int blockNumber);
    int markerBlock(int page);
    int pageAtReadingLine();
    bool scrollTextToPage(int page);
    void movePdfToPage(int page);
    void onTextScrolled();
    void onPdfPageChanged();

    QString m_txtPath;
    QString m_origPath;
    QString m_splitSource;
    QString m_baseline;        // Inhalt wie geladen bzw. zuletzt gespeichert
    bool m_unsaved = false;

    QPushButton *m_saveButton = nullptr;
    QLabel *m_fileLabel = nullptr;
    QLineEdit *m_search = nullptr;
    QToolButton *m_searchClear = nullptr;
    QToolButton *m_searchPrev = nullptr;
    QToolButton *m_searchNext = nullptr;
    QLabel *m_hitLabel = nullptr;
    QLineEdit *m_replace = nullptr;
    QToolButton *m_replaceClear = nullptr;
    QPushButton *m_replaceButton = nullptr;
    QPushButton *m_undoButton = nullptr;
    QPushButton *m_redoButton = nullptr;
    QPushButton *m_splitButton = nullptr;
    QPlainTextEdit *m_editor = nullptr;

    QSplitter *m_splitter = nullptr;
    QWidget *m_side = nullptr;
    QStackedWidget *m_sideStack = nullptr;
    QLabel *m_placeholder = nullptr;
    QWidget *m_imageView = nullptr;
    PdfView *m_pdf = nullptr;
    QLabel *m_pageTab = nullptr;
    SideMode m_sideMode = SideMode::Placeholder;
    QString m_sidePath;
    bool m_splitEnabled = true;
    bool m_pdfAutoFit = true;  // endet, sobald der Benutzer selbst zoomt
    bool m_applyingFit = false;
    double m_pdfPageWidth = 0; // breiteste Seite in Punkt

    QList<Hit> m_hits;
    int m_hit = -1;

    QList<Marker> m_markers;
    bool m_markersDirty = true;
    SyncSource m_syncSource = SyncSource::None;
    int m_textPage = 0;        // Seite unter der Leselinie bei der letzten Auswertung
};

} // namespace jv
