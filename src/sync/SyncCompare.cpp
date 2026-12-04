#include "SyncCompare.h"

#include <QHash>
#include <QStringList>

namespace jv::sync {

namespace {

bool companionEqual(const DocEntry &a, const DocEntry &b)
{
    return a.hasTxt() == b.hasTxt() && (!a.hasTxt() || a.txtHash == b.txtHash);
}

Item companionItem(const DocEntry &l, const DocEntry &r, int renameItem)
{
    Item item;
    item.category = Category::Companion;
    item.hasLocal = item.hasRemote = true;
    item.local = l;
    item.remote = r;
    item.renameItem = renameItem;
    if (l.hasTxt() != r.hasTxt())
        item.newer = l.hasTxt() ? Side::Local : Side::Remote;   // fehlt drüben: dorthin kopieren
    else if (l.txtMtime != r.txtMtime)
        item.newer = l.txtMtime > r.txtMtime ? Side::Local : Side::Remote;
    item.defaultAction = item.newer == Side::Unknown ? Action::Skip : Action::TakeNewer;
    item.action = item.defaultAction;
    return item;
}

} // namespace

Comparison compare(const Inventory &local, const Inventory &remote, const Snapshot &snapshot)
{
    Comparison result;
    result.localCount = int(local.size());
    result.remoteCount = int(remote.size());
    result.hadSnapshot = snapshot.valid;

    QHash<QString, int> remoteByName;
    for (int i = 0; i < remote.size(); ++i)
        remoteByName.insert(remote.at(i).name, i);
    // Stand des letzten Abgleichs: Hash -> Eintrag; Name hier/dort -> Hash
    QHash<QString, const SnapEntry *> snapByHash;
    QHash<QString, QString> snapHashByLocalName, snapHashByRemoteName;
    for (const SnapEntry &e : snapshot.entries) {
        snapByHash.insert(e.hash, &e);
        snapHashByLocalName.insert(e.name, e.hash);
        snapHashByRemoteName.insert(e.peerName, e.hash);
    }

    QList<bool> remoteUsed(remote.size(), false);
    QList<int> localRest;

    // 1. Gleiche Namen
    for (int i = 0; i < local.size(); ++i) {
        const DocEntry &l = local.at(i);
        const auto it = remoteByName.constFind(l.name);
        if (it == remoteByName.constEnd()) {
            localRest << i;
            continue;
        }
        const DocEntry &r = remote.at(*it);
        remoteUsed[*it] = true;
        if (l.hash == r.hash) {
            if (companionEqual(l, r))
                ++result.identical;
            else
                result.items << companionItem(l, r, -1);
            continue;
        }
        Item item;
        item.category = Category::Conflict;
        item.hasLocal = item.hasRemote = true;
        item.local = l;
        item.remote = r;
        // Hat sich seit dem letzten Abgleich nur eine Seite geändert, ist sie die neuere – sonst zählt die Uhrzeit.
        const bool localUnchanged = snapshot.valid && snapHashByLocalName.value(l.name) == l.hash;
        const bool remoteUnchanged = snapshot.valid && snapHashByRemoteName.value(r.name) == r.hash;
        if (localUnchanged != remoteUnchanged)
            item.newer = localUnchanged ? Side::Remote : Side::Local;
        else if (l.mtime != r.mtime)
            item.newer = l.mtime > r.mtime ? Side::Local : Side::Remote;
        item.defaultAction = item.newer == Side::Unknown ? Action::KeepBoth : Action::KeepNewer;
        item.action = item.defaultAction;
        result.items << item;
    }

    // 2. Übrige über den Inhalt paaren: gleicher Hash, anderer Name
    QHash<QString, QList<int>> remoteRestByHash;
    for (int i = 0; i < remote.size(); ++i)
        if (!remoteUsed.at(i))
            remoteRestByHash[remote.at(i).hash] << i;
    QList<int> localOnly;
    for (const int i : std::as_const(localRest)) {
        const DocEntry &l = local.at(i);
        QList<int> &candidates = remoteRestByHash[l.hash];
        if (candidates.isEmpty()) {
            localOnly << i;
            continue;
        }
        const int ri = candidates.takeFirst();
        remoteUsed[ri] = true;
        const DocEntry &r = remote.at(ri);
        Item item;
        item.category = Category::Renamed;
        item.hasLocal = item.hasRemote = true;
        item.local = l;
        item.remote = r;
        // Vorgabe: der Name der Seite, auf der umbenannt wurde.
        Action preset = Action::Skip;
        if (const SnapEntry *snap = snapByHash.value(l.hash)) {
            const bool localChanged = snap->name != l.name, remoteChanged = snap->peerName != r.name;
            if (localChanged != remoteChanged)
                preset = localChanged ? Action::UseLocalName : Action::UseRemoteName;
        } else if (l.mtime != r.mtime) {
            preset = l.mtime > r.mtime ? Action::UseLocalName : Action::UseRemoteName;
        }
        item.defaultAction = item.action = preset;
        result.items << item;
        if (!companionEqual(l, r))
            result.items << companionItem(l, r, int(result.items.size()) - 1);
    }

    // 3. Nur auf einer Seite
    for (const int i : std::as_const(localOnly)) {
        Item item;
        item.hasLocal = true;
        item.local = local.at(i);
        // Nur wenn genau diese Datei (Name und Inhalt) beim letzten Abgleich auf beiden Seiten lag –
        // eine zweite Kopie mit anderem Namen gilt als neu.
        const bool deletedThere = snapshot.valid && snapHashByLocalName.value(item.local.name) == item.local.hash;
        item.category = deletedThere ? Category::DeletedRemote : Category::OnlyLocal;
        item.defaultAction = item.action = deletedThere ? Action::TrashLocal : Action::CopyToRemote;
        result.items << item;
    }
    for (int i = 0; i < remote.size(); ++i) {
        if (remoteUsed.at(i))
            continue;
        Item item;
        item.hasRemote = true;
        item.remote = remote.at(i);
        const bool deletedHere = snapshot.valid && snapHashByRemoteName.value(item.remote.name) == item.remote.hash;
        item.category = deletedHere ? Category::DeletedLocal : Category::OnlyRemote;
        item.defaultAction = item.action = deletedHere ? Action::TrashRemote : Action::CopyToLocal;
        result.items << item;
    }
    return result;
}

QList<Action> actionsFor(Category category)
{
    switch (category) {
    case Category::OnlyLocal:
        return {Action::CopyToRemote, Action::Skip, Action::TrashLocal};
    case Category::DeletedRemote:
        return {Action::TrashLocal, Action::CopyToRemote, Action::Skip};
    case Category::OnlyRemote:
        return {Action::CopyToLocal, Action::Skip, Action::TrashRemote};
    case Category::DeletedLocal:
        return {Action::TrashRemote, Action::CopyToLocal, Action::Skip};
    case Category::Renamed:
        return {Action::UseLocalName, Action::UseRemoteName, Action::Skip};
    case Category::Conflict:
        return {Action::KeepNewer, Action::KeepLocal, Action::KeepRemote, Action::KeepBoth, Action::Skip};
    case Category::Companion:
        return {Action::TakeNewer, Action::TakeLocal, Action::TakeRemote, Action::Skip};
    case Category::Count:
        break;
    }
    return {};
}

QString actionLabel(Action action, Category category)
{
    switch (action) {
    case Action::Skip:
        return category == Category::Renamed ? QStringLiteral("Keep both names") : QStringLiteral("Skip");
    case Action::CopyToRemote:
        return category == Category::DeletedRemote ? QStringLiteral("Copy to other computer again")
                                                   : QStringLiteral("Copy to other computer");
    case Action::CopyToLocal:
        return category == Category::DeletedLocal ? QStringLiteral("Copy to this computer again")
                                                  : QStringLiteral("Copy to this computer");
    case Action::TrashLocal:
        return QStringLiteral("Move to trash here");
    case Action::TrashRemote:
        return QStringLiteral("Move to trash there");
    case Action::UseLocalName:
        return QStringLiteral("Use the name from here");
    case Action::UseRemoteName:
        return QStringLiteral("Use the name from there");
    case Action::KeepNewer:
        return QStringLiteral("Keep newer");
    case Action::KeepLocal:
        return QStringLiteral("Keep mine");
    case Action::KeepRemote:
        return QStringLiteral("Keep theirs");
    case Action::KeepBoth:
        return QStringLiteral("Keep both");
    case Action::TakeNewer:
        return QStringLiteral("Take newer");
    case Action::TakeLocal:
        return QStringLiteral("Take mine");
    case Action::TakeRemote:
        return QStringLiteral("Take theirs");
    }
    return {};
}

QString categoryTitle(Category category, const QString &remoteHost)
{
    switch (category) {
    case Category::OnlyLocal:
        return QStringLiteral("New on this computer");
    case Category::DeletedRemote:
        return QStringLiteral("Deleted on %1").arg(remoteHost);
    case Category::OnlyRemote:
        return QStringLiteral("New on %1").arg(remoteHost);
    case Category::DeletedLocal:
        return QStringLiteral("Deleted on this computer");
    case Category::Renamed:
        return QStringLiteral("Same document, different file name");
    case Category::Conflict:
        return QStringLiteral("Same file name, different content");
    case Category::Companion:
        return QStringLiteral("Text or tags differ");
    case Category::Count:
        break;
    }
    return {};
}

QString categoryHint(Category category, const QString &remoteHost)
{
    switch (category) {
    case Category::OnlyLocal:
        return QStringLiteral("not yet on %1").arg(remoteHost);
    case Category::DeletedRemote:
        return QStringLiteral("still on this computer");
    case Category::OnlyRemote:
        return QStringLiteral("not yet on this computer");
    case Category::DeletedLocal:
        return QStringLiteral("still on %1").arg(remoteHost);
    case Category::Renamed:
    case Category::Conflict:
    case Category::Companion:
    case Category::Count:
        break;
    }
    return {};
}

Action resolvedAction(const Item &item)
{
    if (item.action == Action::KeepNewer) {
        if (item.newer == Side::Unknown)
            return Action::KeepBoth;
        return item.newer == Side::Local ? Action::KeepLocal : Action::KeepRemote;
    }
    if (item.action == Action::TakeNewer) {
        if (item.newer == Side::Unknown)
            return Action::Skip;
        return item.newer == Side::Local ? Action::TakeLocal : Action::TakeRemote;
    }
    return item.action;
}

bool isDestructive(Action action) { return action == Action::TrashLocal || action == Action::TrashRemote; }

Summary summarize(const QList<Item> &items)
{
    Summary s;
    for (const Item &item : items) {
        switch (resolvedAction(item)) {
        case Action::Skip:
            ++s.skipped;
            break;
        case Action::CopyToRemote:
        case Action::KeepLocal:
            ++s.copyToRemote;
            break;
        case Action::CopyToLocal:
        case Action::KeepRemote:
            ++s.copyToLocal;
            break;
        case Action::TrashLocal:
            ++s.trashLocal;
            break;
        case Action::TrashRemote:
            ++s.trashRemote;
            break;
        case Action::UseLocalName:
        case Action::UseRemoteName:
            ++s.renames;
            break;
        case Action::KeepBoth:
            ++s.keepBoth;
            break;
        case Action::TakeLocal:
        case Action::TakeRemote:
            ++s.textUpdates;
            break;
        case Action::KeepNewer:
        case Action::TakeNewer:
            break;
        }
    }
    return s;
}

QString summaryText(const Summary &s, int identical)
{
    QStringList parts;
    auto add = [&parts](int n, const QString &text) {
        if (n > 0)
            parts << text.arg(n);
    };
    add(s.copyToRemote, QStringLiteral("%1 to copy there"));
    add(s.copyToLocal, QStringLiteral("%1 to copy here"));
    add(s.trashLocal, QStringLiteral("%1 to trash here"));
    add(s.trashRemote, QStringLiteral("%1 to trash there"));
    add(s.renames, QStringLiteral("%1 to rename"));
    add(s.textUpdates, QStringLiteral("%1 text/tag updates"));
    add(s.keepBoth, QStringLiteral("%1 to keep in both versions"));
    add(s.skipped, QStringLiteral("%1 skipped"));
    if (parts.isEmpty())
        parts << QStringLiteral("Nothing to do");
    add(identical, QStringLiteral("%1 identical"));
    return parts.join(QStringLiteral("  ·  "));
}

} // namespace jv::sync
