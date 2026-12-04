// Vergleich zweier Bestandslisten: ordnet jedes Dokument einer Gruppe zu und schlägt je Eintrag
// eine Aktion vor. Vorgaben sind nie zerstörend, außer der Stand des letzten Abgleichs belegt eine
// Löschung – und auch dann geht es nur in den Papierkorb.
#pragma once

#include "SyncFiles.h"

#include <QList>
#include <QMetaType>
#include <QString>

namespace jv::sync {

enum class Category {
    OnlyLocal,       // nur hier, neu seit dem letzten Abgleich (oder kein Stand bekannt)
    DeletedRemote,   // nur hier, beim letzten Abgleich auf beiden Seiten -> drüben gelöscht
    OnlyRemote,
    DeletedLocal,
    Renamed,         // gleicher Inhalt, anderer Dateiname
    Conflict,        // gleicher Name, anderer Inhalt
    Companion,       // gleiches Dokument, Begleittext/Tags verschieden
    Count
};

enum class Action {
    Skip,
    CopyToRemote,
    CopyToLocal,
    TrashLocal,
    TrashRemote,
    UseLocalName,
    UseRemoteName,
    KeepNewer,
    KeepLocal,
    KeepRemote,
    KeepBoth,
    TakeNewer,
    TakeLocal,
    TakeRemote
};

enum class Side { Unknown, Local, Remote };

struct Item {
    Category category = Category::OnlyLocal;
    bool hasLocal = false, hasRemote = false;
    DocEntry local, remote;
    Action action = Action::Skip;          // gewählte Aktion (anfangs die Vorgabe)
    Action defaultAction = Action::Skip;
    Side newer = Side::Unknown;            // Conflict / Companion: welche Seite als "neuer" gilt
    int renameItem = -1;                   // Companion: Index des zugehörigen Renamed-Eintrags

    const QString &displayName() const { return hasLocal ? local.name : remote.name; }
};

struct Comparison {
    QList<Item> items;
    int identical = 0;
    int localCount = 0, remoteCount = 0;
    bool hadSnapshot = false;
};

Comparison compare(const Inventory &local, const Inventory &remote, const Snapshot &snapshot);

QList<Action> actionsFor(Category category);
QString actionLabel(Action action, Category category);
QString categoryTitle(Category category, const QString &remoteHost);
QString categoryHint(Category category, const QString &remoteHost);
// KeepNewer / TakeNewer in eine eindeutige Aktion auflösen (unbekannt: KeepBoth bzw. Skip).
Action resolvedAction(const Item &item);
bool isDestructive(Action action);

struct Summary {
    int copyToRemote = 0, copyToLocal = 0, trashLocal = 0, trashRemote = 0, renames = 0, textUpdates = 0,
        keepBoth = 0, skipped = 0;
    int actions() const
    {
        return copyToRemote + copyToLocal + trashLocal + trashRemote + renames + textUpdates + keepBoth;
    }
};
Summary summarize(const QList<Item> &items);
QString summaryText(const Summary &summary, int identical);

} // namespace jv::sync

Q_DECLARE_METATYPE(jv::sync::Comparison)
Q_DECLARE_METATYPE(QList<jv::sync::Item>)
