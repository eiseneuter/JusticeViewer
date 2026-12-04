// Druckwarteschlange: ein Auftrag nach dem anderen, PDF-Seiten werden passend
// (Seitenverhältnis erhalten, zentriert) auf den druckbaren Bereich gerendert.
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class QWidget;

namespace jv {

struct PrintRequest {
    QString path;
    bool silent = false;        // ohne Dialog auf den Standarddrucker
    QString queuePath;          // gesetzt, wenn der Auftrag aus der Druckerliste stammt
    bool useText = false;       // statt der Datei diesen Text drucken (Textansicht)
    QString text;
};

class PrintManager : public QObject
{
    Q_OBJECT
public:
    PrintManager(QWidget *dialogParent, std::function<QString()> exportDir, QObject *parent = nullptr);
    ~PrintManager() override;

    void enqueue(const PrintRequest &request);
    bool isBusy() const;
    bool hasQueueJobs() const;   // läuft oder wartet ein Auftrag aus der Druckerliste?
    void shutdown();             // Warteschlange leeren, laufenden Auftrag sauber beenden

signals:
    void jobStarted(const QString &path, const QString &queuePath);
    void jobFinished(const QString &path, const QString &queuePath, bool success);
    void allJobsFinished();
    void errorOccurred(const QString &title, const QString &text);

private:
    class Private;
    Private *d;
};

} // namespace jv
