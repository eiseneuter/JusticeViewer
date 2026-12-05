#include "SyncDialog.h"

#include "SyncSettings.h"
#include "SyncWizard.h"
#include "ui/Dialogs.h"
#include "ui/Theme.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace jv::sync {

namespace {

enum Roles {
    KindRole = Qt::UserRole + 1,   // 0 Gruppe, 1 Eintrag
    IndexRole,                     // Eintrag: Index in m_items; Gruppe: Category
    StyleRole,                     // Eintrag, Spalte Aktion: 0 normal, 1 übersprungen, 2 Papierkorb
    PeerHostRole,
    PeerAddressRole,
    PeerStatusRole,
    PeerGoodRole
};
enum Columns { NameColumn, DetailColumn, ActionColumn };

QString sizeText(qint64 bytes) { return QLocale(QLocale::English).formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat); }

QString dateText(qint64 ms, bool withTime)
{
    const QDateTime t = QDateTime::fromMSecsSinceEpoch(ms);
    return t.toString(withTime ? QStringLiteral("yy-MM-dd HH:mm") : QStringLiteral("yy-MM-dd"));   // wie die Datumsspalten der Liste
}

// "#3; Court; Lawyers" -> "Court; Lawyers"
QString tagsOnly(const QString &header)
{
    const qsizetype semi = header.indexOf(QLatin1Char(';'));
    const QString tags = semi < 0 ? QString() : header.mid(semi + 1).trimmed();
    return tags.isEmpty() ? QStringLiteral("none") : tags;
}

QString detailText(const Item &item, const QString &remoteHost)
{
    switch (item.category) {
    case Category::OnlyLocal:
    case Category::DeletedRemote:
    case Category::OnlyRemote:
    case Category::DeletedLocal: {
        const DocEntry &e = item.hasLocal ? item.local : item.remote;
        return QStringLiteral("%1  ·  modified %2%3").arg(sizeText(e.size), dateText(e.mtime, false),
                                                        e.hasTxt() ? QStringLiteral("  ·  with text") : QString());
    }
    case Category::Renamed:
        return QStringLiteral("on %1: %2").arg(remoteHost, item.remote.name);
    case Category::Conflict: {
        // Das Wichtigste zuerst – bei wenig Platz wird hinten gekürzt.
        const QString newer = item.newer == Side::Local ? QStringLiteral("newer here  ·  ")
                              : item.newer == Side::Remote ? QStringLiteral("newer there  ·  ") : QStringLiteral("same age  ·  ");
        return newer + QStringLiteral("here: %1, %2  ·  there: %3, %4")
                           .arg(dateText(item.local.mtime, true), sizeText(item.local.size),
                                dateText(item.remote.mtime, true), sizeText(item.remote.size));
    }
    case Category::Companion: {
        if (!item.local.hasTxt())
            return QStringLiteral("text and tags exist only on %1").arg(remoteHost);
        if (!item.remote.hasTxt())
            return QStringLiteral("text and tags exist only here");
        const QString newer = item.newer == Side::Local ? QStringLiteral("  ·  newer here")
                              : item.newer == Side::Remote ? QStringLiteral("  ·  newer there") : QString();
        if (item.local.tags != item.remote.tags)
            return QStringLiteral("tags here: %1  ·  there: %2%3").arg(tagsOnly(item.local.tags), tagsOnly(item.remote.tags), newer);
        return QStringLiteral("recognised text differs%1").arg(newer);
    }
    case Category::Count:
        break;
    }
    return {};
}

int actionStyle(const Item &item)
{
    const Action action = resolvedAction(item);
    if (action == Action::Skip)
        return 1;
    return isDestructive(action) ? 2 : 0;
}

// Auswahlknopf-Optik der Aktionsspalte: style 0 normal, 1 übersprungen, 2 Papierkorb.
void paintPill(QPainter *p, const QRectF &pill, const QString &text, int style, bool hover, const QFont &font)
{
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    QColor fill, border, ink;
    if (style == 2) {
        fill = QColor(hover ? theme::kRedHover : theme::kDanger);
        border = fill;
        ink = QColor(theme::kOnColor);
    } else if (style == 1) {
        fill = hover ? QColor(theme::kRowHover) : QColor(Qt::transparent);
        border = QColor(theme::kBorder);
        ink = QColor(theme::kMuted);
    } else {
        fill = QColor(hover ? theme::kRaisedHover : theme::kRaised);
        border = QColor(theme::kBorder);
        ink = QColor(theme::kText);
    }
    p->setPen(border);
    p->setBrush(fill);
    p->drawRoundedRect(pill, 5, 5);
    p->setRenderHint(QPainter::Antialiasing, false);
    p->setPen(ink);
    p->setFont(font);
    const QRect textRect = pill.toRect().adjusted(10, 0, -22, 0);
    p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(font).elidedText(text, Qt::ElideRight, textRect.width()));
    p->drawPixmap(int(pill.right()) - 17, int(pill.center().y()) - 2, theme::trianglePixmap(QStringLiteral("down"), ink, 8, 6));
    p->restore();
}

// "All: …"-Knopf einer Gruppe, gezeichnet wie die Auswahlknöpfe der Einträge.
class GroupButton : public QPushButton
{
public:
    explicit GroupButton(QWidget *parent) : QPushButton(parent)
    {
        setAttribute(Qt::WA_Hover, true);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        paintPill(&p, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), text(), 0, underMouse() || isDown(), font());
    }
};

// Zeichnet Gruppenzeilen und Einträge der Vergleichsliste; die Aktion erscheint als Auswahlknopf.
class CompareDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        return QSize(100, index.data(KindRole).toInt() == 0 ? 42 : 34);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        const QRect r = option.rect;
        const bool group = index.data(KindRole).toInt() == 0;
        const bool hover = option.state & QStyle::State_MouseOver;
        p->fillRect(r, QColor(group ? theme::kHeaderBg : theme::kSurface));
        p->setPen(QColor(theme::kGrid));
        p->drawLine(r.bottomLeft(), r.bottomRight());
        QFont font = option.font;
        const QString text = index.data(Qt::DisplayRole).toString();
        if (group) {
            if (index.column() == NameColumn) {
                font.setBold(true);
                p->setFont(font);
                p->setPen(QColor(theme::kText));
                const QRect textRect = r.adjusted(12, 0, -8, 0);
                const QFontMetrics fm(font);
                p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideRight, textRect.width()));
            } else if (index.column() == DetailColumn) {
                p->setFont(font);
                p->setPen(QColor(theme::kHeaderText));
                const QRect textRect = r.adjusted(8, 0, -8, 0);
                p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                            QFontMetrics(font).elidedText(text, Qt::ElideRight, textRect.width()));
            }
            p->restore();
            return;
        }
        p->setFont(font);
        const QFontMetrics fm(font);
        if (index.column() == NameColumn) {
            p->setPen(QColor(theme::kText));
            const QRect textRect = r.adjusted(22, 0, -8, 0);
            p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideMiddle, textRect.width()));
        } else if (index.column() == DetailColumn) {
            p->setPen(QColor(theme::kMuted));
            const QRect textRect = r.adjusted(8, 0, -8, 0);
            p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideRight, textRect.width()));
        } else {
            paintPill(p, QRectF(r).adjusted(6.5, 4.5, -10.5, -5.5), text, index.data(StyleRole).toInt(), hover, font);
        }
        p->restore();
    }
};

// Zwei Zeilen je Rechner: Name und Adresse, darunter ob die Datenbank dort vorhanden ist.
class PeerDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(100, 58); }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        const QRect r = option.rect;
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        p->fillRect(r, QColor(selected ? theme::kSelection : hover ? theme::kRowHover : theme::kSurface));
        p->setPen(QColor(theme::kGrid));
        p->drawLine(r.bottomLeft(), r.bottomRight());
        const QColor ink(selected ? theme::kSelectionText : theme::kText);
        const QColor soft = selected ? ink : QColor(theme::kMuted);
        QFont bold = option.font;
        bold.setBold(true);
        const QFontMetrics fmBold(bold), fm(option.font);
        const QString host = index.data(PeerHostRole).toString();
        const QRect top = r.adjusted(14, 8, -12, -r.height() / 2);
        p->setFont(bold);
        p->setPen(ink);
        p->drawText(top, Qt::AlignLeft | Qt::AlignVCenter, fmBold.elidedText(host, Qt::ElideRight, top.width() - 160));
        p->setFont(option.font);
        p->setPen(soft);
        p->drawText(top.adjusted(qMin(fmBold.horizontalAdvance(host), top.width() - 160) + 12, 0, 0, 0),
                    Qt::AlignLeft | Qt::AlignVCenter, index.data(PeerAddressRole).toString());
        const QRect bottom = r.adjusted(14, r.height() / 2 - 2, -12, -8);
        const bool good = index.data(PeerGoodRole).toBool();
        p->setPen(selected ? ink : QColor(good ? theme::kGreen : theme::kYellow));
        p->drawText(bottom, Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(index.data(PeerStatusRole).toString(), Qt::ElideRight, bottom.width()));
        p->restore();
    }
};

QString listStyle()
{
    return QStringLiteral("QAbstractItemView { background-color: %1; border: 1px solid %2; border-radius: %3px; outline: none; }"
                          "QAbstractItemView::item { border: none; }")
        .arg(theme::kSurface, theme::kBorder)
        .arg(theme::kRadius);
}

QLabel *wrapLabel(const QString &text, QWidget *parent, const QString &style = QString())
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    if (!style.isEmpty())
        label->setStyleSheet(style);
    return label;
}

QString quotedList(const QStringList &names)
{
    QStringList out;
    for (const QString &name : names)
        out << QStringLiteral("“%1”").arg(name);
    return out.join(QStringLiteral(", "));
}

} // namespace

SyncDialog::SyncDialog(QWidget *parent, const QString &docDir, Discovery *discovery)
    : QDialog(parent), m_docDir(docDir), m_dbName(QFileInfo(QDir::cleanPath(docDir)).fileName()), m_discovery(discovery),
      m_thread(new QThread(this)), m_worker(new SyncWorker)
{
    setWindowTitle(QStringLiteral("Sync"));
    setModal(true);

    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread->setObjectName(QStringLiteral("jv-sync-client"));
    m_thread->start();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("Synchronize with another computer"), this);
    title->setStyleSheet(QStringLiteral("font-size: 19px; font-weight: 600;"));
    layout->addWidget(title);
    m_subtitle = new QLabel(QStringLiteral("Database “%1” on this computer (%2)").arg(m_dbName, localHostName()), this);
    m_subtitle->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kMuted));
    layout->addWidget(m_subtitle);
    layout->addSpacing(2);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(buildPeersPage());
    m_stack->addWidget(buildProgressPage());
    m_stack->addWidget(buildComparePage());
    m_stack->addWidget(buildResultPage());
    layout->addWidget(m_stack, 1);

    connect(m_worker, &SyncWorker::connected, this, [this](const QString &host, const QString &device) {
        m_remoteHost = host;
        setLastPeer({device, host, m_lastPort == tcpPort() ? m_lastHost : QStringLiteral("%1:%2").arg(m_lastHost).arg(m_lastPort)});
        onProgress(QStringLiteral("Connected to %1. Comparing the documents…").arg(host), 0, 0);
        QMetaObject::invokeMethod(m_worker, [worker = m_worker, dir = m_docDir] { worker->prepare(dir); });
    });
    connect(m_worker, &SyncWorker::connectFailed, this, [this](int failure, const QString &message) {
        m_stack->setCurrentIndex(PeersPage);
        if (SyncClient::Failure(failure) == SyncClient::Failure::Cancelled)
            setPeerState(QString());
        else
            setPeerState(message, true, SyncClient::Failure(failure) == SyncClient::Failure::WrongPassword);
    });
    connect(m_worker, &SyncWorker::prepareFailed, this, [this](int error, const QString &message) {
        QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->disconnectPeer(); });
        m_stack->setCurrentIndex(PeersPage);
        if (message == QLatin1String("Cancelled.")) {
            setPeerState(QString());
        } else if (error == SyncWorker::NoDatabase) {
            setPeerState(QStringLiteral("The other computer has no database folder with the same name."), true);
            dialogs::warning(this, QStringLiteral("Sync"), message);
        } else {
            setPeerState(message, true);
        }
    });
    connect(m_worker, &SyncWorker::progress, this, &SyncDialog::onProgress);
    connect(m_worker, &SyncWorker::compared, this, &SyncDialog::onCompared);
    connect(m_worker, &SyncWorker::executed, this, &SyncDialog::onExecuted);

    setMinimumSize(820, 540);
    resize(1060, 700);
    if (m_discovery)
        connect(m_discovery, &Discovery::peerFound, this, &SyncDialog::addPeer);
    QTimer::singleShot(0, this, [this] {
        if (m_stack->currentIndex() == PeersPage && m_peers.isEmpty())
            startSearch();
    });
}

SyncDialog::~SyncDialog()
{
    m_worker->cancel();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker] { worker->disconnectPeer(); });
    m_thread->quit();
    m_thread->wait();
}

void SyncDialog::reject()
{
    if (m_executing) {
        // Mitten in der Ausführung nicht einfach verschwinden: abbrechen und das Ergebnis zeigen.
        m_worker->cancel();
        m_progressText->setText(QStringLiteral("Cancelling…"));
        return;
    }
    m_worker->cancel();
    QDialog::reject();
}

// --- Seite 1: Gegenstelle --------------------------------------------------------------------

QWidget *SyncDialog::buildPeersPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto *head = new QLabel(QStringLiteral("Find the other computer"), page);
    head->setStyleSheet(QStringLiteral("font-weight: 600;"));
    layout->addWidget(head);

    m_peerList = new QListWidget(page);
    m_peerList->setObjectName(QStringLiteral("syncPeerList"));
    m_peerList->setItemDelegate(new PeerDelegate(m_peerList));
    m_peerList->setStyleSheet(listStyle());
    m_peerList->setMouseTracking(true);
    m_peerList->viewport()->setAttribute(Qt::WA_Hover, true);
    m_peerList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    layout->addWidget(m_peerList, 1);

    auto *stateRow = new QHBoxLayout;
    m_peerState = wrapLabel(QString(), page);
    m_peerState->setMinimumHeight(40);
    m_peerState->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_passwordButton = new QPushButton(QStringLiteral("Re-enter password…"), page);
    m_passwordButton->setVisible(false);
    m_passwordButton->setAutoDefault(false);
    stateRow->addWidget(m_peerState, 1);
    stateRow->addWidget(m_passwordButton, 0, Qt::AlignTop);
    layout->addLayout(stateRow);

    auto *manualRow = new QHBoxLayout;
    manualRow->setSpacing(8);
    manualRow->addWidget(new QLabel(QStringLiteral("Or enter its name or IP address:"), page));
    m_manual = new QLineEdit(page);
    m_manual->setObjectName(QStringLiteral("syncManualHost"));
    m_manual->setStyleSheet(theme::lineEditStyle());
    m_manual->setPlaceholderText(QStringLiteral("for example 192.168.1.20"));
    m_manual->setMinimumHeight(32);
    manualRow->addWidget(m_manual, 1);
    layout->addLayout(manualRow);
    layout->addSpacing(4);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    auto *settings = new QPushButton(QStringLiteral("Settings…"), page);
    m_refresh = new QPushButton(QStringLiteral("Search again"), page);
    auto *close = new QPushButton(QStringLiteral("Close"), page);
    m_connect = new QPushButton(QStringLiteral("Compare"), page);
    m_connect->setObjectName(QStringLiteral("syncConnect"));
    m_connect->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Green));
    m_connect->setDefault(true);
    for (QPushButton *button : {settings, m_refresh, close, m_connect}) {
        button->setMinimumWidth(110);
        if (button != m_connect)
            button->setAutoDefault(false);
    }
    buttons->addWidget(settings);
    buttons->addWidget(m_refresh);
    buttons->addStretch(1);
    buttons->addWidget(close);
    buttons->addWidget(m_connect);
    layout->addLayout(buttons);

    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(1800);
    connect(m_searchTimer, &QTimer::timeout, this, [this] { finishSearch(); });
    connect(m_refresh, &QPushButton::clicked, this, [this] { startSearch(); });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(settings, &QPushButton::clicked, this, [this] { openSettings(false); });
    connect(m_passwordButton, &QPushButton::clicked, this, [this] { openSettings(true); });
    connect(m_connect, &QPushButton::clicked, this, [this] { connectToSelection(); });
    connect(m_peerList, &QListWidget::itemSelectionChanged, this, [this] {
        if (m_peerList->currentItem() && m_peerList->currentItem()->isSelected())
            m_manual->clear();
        updateConnectButton();
    });
    connect(m_peerList, &QListWidget::itemDoubleClicked, this, [this] { connectToSelection(); });
    connect(m_manual, &QLineEdit::textEdited, this, [this] {
        if (!m_manual->text().trimmed().isEmpty())
            m_peerList->clearSelection();
        updateConnectButton();
    });
    updateConnectButton();
    return page;
}

void SyncDialog::setPeerState(const QString &text, bool error, bool offerPassword)
{
    m_peerState->setStyleSheet(QStringLiteral("color: %1;").arg(error ? theme::kDanger : theme::kMuted));
    m_peerState->setText(text);
    m_passwordButton->setVisible(offerPassword);
}

void SyncDialog::updateConnectButton()
{
    m_connect->setEnabled(!m_manual->text().trimmed().isEmpty() || !m_peerList->selectedItems().isEmpty());
}

void SyncDialog::startSearch()
{
    m_peers.clear();
    m_peerList->clear();
    updateConnectButton();
    if (!m_discovery || !m_discovery->isActive()) {
        setPeerState(QStringLiteral("Searching automatically is not possible right now. "
                                    "Enter the name or IP address of the other computer below."));
        return;
    }
    setPeerState(QStringLiteral("Searching your network…"));
    m_refresh->setEnabled(false);
    m_discovery->search();
    m_searchTimer->start();
}

void SyncDialog::addPeer(const PeerInfo &peer)
{
    for (const PeerInfo &known : std::as_const(m_peers))
        if (known.deviceId == peer.deviceId)
            return;
    m_peers << peer;
    const bool hasDb = peer.databases.contains(m_dbName);
    const bool sameVersion = peer.proto == kProtocolVersion;
    QString status;
    if (!sameVersion)
        status = QStringLiteral("Runs a different JusticeViewer version (%1) – update both computers").arg(peer.app);
    else if (hasDb)
        status = QStringLiteral("✓ Has the database “%1”").arg(m_dbName);
    else
        status = QStringLiteral("No database folder named “%1” there%2")
                     .arg(m_dbName, peer.databases.isEmpty() ? QString()
                                                             : QStringLiteral(" – it has %1").arg(quotedList(peer.databases)));
    auto *row = new QListWidgetItem(m_peerList);
    row->setData(PeerHostRole, peer.host);
    row->setData(PeerAddressRole, peer.address);
    row->setData(PeerStatusRole, status);
    row->setData(PeerGoodRole, hasDb && sameVersion);
    row->setToolTip(status);
    // Vorauswahl: die Gegenstelle vom letzten Mal, sonst die einzige passende.
    const bool last = peer.deviceId == lastPeer().deviceId;
    if (m_manual->text().trimmed().isEmpty() && (last || (m_peerList->selectedItems().isEmpty() && hasDb && sameVersion)))
        m_peerList->setCurrentItem(row);
    if (!m_searchTimer->isActive() || m_peers.size() == 1)
        setPeerState(QStringLiteral("Select the computer and choose Compare. Nothing is changed before you confirm it."));
    updateConnectButton();
}

void SyncDialog::finishSearch()
{
    m_refresh->setEnabled(true);
    if (!m_peers.isEmpty())
        return;
    const LastPeer last = lastPeer();
    QString text = QStringLiteral("No computer found – is JusticeViewer running there, is sync set up there, and is the "
                                  "firewall opened on both computers (Settings…)? You can also enter the name or IP address below.");
    if (!last.address.isEmpty() && m_manual->text().isEmpty()) {
        m_manual->setText(last.address);
        text += QStringLiteral(" Last time you synchronized with %1.").arg(last.host);
    }
    setPeerState(text);
    updateConnectButton();
}

void SyncDialog::connectToSelection()
{
    QString manual = m_manual->text().trimmed();
    if (!manual.isEmpty()) {
        quint16 port = tcpPort();
        // "name:port" erlauben (nicht bei IPv6-Adressen mit mehreren Doppelpunkten)
        if (manual.count(QLatin1Char(':')) == 1) {
            bool ok = false;
            const int value = manual.section(QLatin1Char(':'), 1).toInt(&ok);
            if (ok && value > 0 && value < 65536) {
                port = quint16(value);
                manual = manual.section(QLatin1Char(':'), 0, 0);
            }
        }
        connectTo(manual, port, manual);
        return;
    }
    const int row = m_peerList->currentRow();
    if (row < 0 || row >= m_peers.size())
        return;
    const PeerInfo &peer = m_peers.at(row);
    connectTo(peer.address, peer.port, peer.host);
}

void SyncDialog::connectTo(const QString &host, quint16 port, const QString &label)
{
    m_lastHost = host;
    m_lastPort = port;
    m_lastLabel = label;
    m_searchTimer->stop();
    m_refresh->setEnabled(true);
    m_executing = false;
    onProgress(QStringLiteral("Connecting to %1…").arg(label), 0, 0);
    m_stack->setCurrentIndex(ProgressPage);
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, host, port] { worker->connectPeer(host, port); });
}

void SyncDialog::openSettings(bool passwordOnly)
{
    SyncWizard wizard(this, passwordOnly ? SyncWizard::Mode::PasswordOnly : SyncWizard::Mode::Settings);
    const bool accepted = wizard.exec() == QDialog::Accepted;
    if (wizard.passwordChanged() || accepted)
        emit settingsChanged();
    if (passwordOnly && accepted && !m_lastHost.isEmpty())
        connectTo(m_lastHost, m_lastPort, m_lastLabel);
    else if (accepted && m_stack->currentIndex() == PeersPage)
        startSearch();
}

// --- Seite 2: Fortschritt --------------------------------------------------------------------

QWidget *SyncDialog::buildProgressPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(60, 0, 60, 0);
    layout->setSpacing(14);
    layout->addStretch(2);
    m_progressText = wrapLabel(QString(), page);
    m_progressText->setAlignment(Qt::AlignHCenter);
    layout->addWidget(m_progressText);
    m_progressBar = new QProgressBar(page);
    m_progressBar->setTextVisible(false);
    layout->addWidget(m_progressBar);
    auto *cancel = new QPushButton(QStringLiteral("Cancel"), page);
    cancel->setMinimumWidth(110);
    cancel->setAutoDefault(false);
    layout->addSpacing(6);
    layout->addWidget(cancel, 0, Qt::AlignHCenter);
    layout->addStretch(3);
    connect(cancel, &QPushButton::clicked, this, [this] {
        m_worker->cancel();
        m_progressText->setText(QStringLiteral("Cancelling…"));
    });
    return page;
}

void SyncDialog::onProgress(const QString &text, int done, int total)
{
    m_progressText->setText(total > 0 ? QStringLiteral("%1\n%2 of %3").arg(text).arg(done).arg(total) : text);
    m_progressBar->setRange(0, qMax(total, 0));
    m_progressBar->setValue(qMin(done, total));
}

// --- Seite 3: Vergleich ----------------------------------------------------------------------

QWidget *SyncDialog::buildComparePage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    m_compareInfo = wrapLabel(QString(), page);
    layout->addWidget(m_compareInfo);

    m_tree = new QTreeWidget(page);
    m_tree->setObjectName(QStringLiteral("syncCompareTree"));
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({QStringLiteral("Document"), QStringLiteral("Details"), QStringLiteral("What to do")});
    m_tree->setItemDelegate(new CompareDelegate(m_tree));
    m_tree->setStyleSheet(listStyle());
    m_tree->setRootIsDecorated(false);
    m_tree->setIndentation(0);
    m_tree->setItemsExpandable(false);
    m_tree->setExpandsOnDoubleClick(false);
    m_tree->setSelectionMode(QAbstractItemView::NoSelection);
    m_tree->setFocusPolicy(Qt::NoFocus);
    m_tree->setMouseTracking(true);
    m_tree->viewport()->setAttribute(Qt::WA_Hover, true);
    m_tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionsMovable(false);
    m_tree->header()->setSectionsClickable(false);
    m_tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_tree->header()->setSectionResizeMode(NameColumn, QHeaderView::Interactive);
    m_tree->header()->resizeSection(NameColumn, 320);
    m_tree->header()->setSectionResizeMode(DetailColumn, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(ActionColumn, QHeaderView::Fixed);
    m_tree->header()->resizeSection(ActionColumn, 256);
    layout->addWidget(m_tree, 1);

    m_summary = wrapLabel(QString(), page);
    layout->addWidget(m_summary);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    auto *note = new QLabel(QStringLiteral("Nothing is deleted for good – “trash” means the system trash."), page);
    note->setStyleSheet(QStringLiteral("color: %1;").arg(theme::kMuted));
    auto *cancel = new QPushButton(QStringLiteral("Cancel"), page);
    m_syncButton = new QPushButton(QStringLiteral("Synchronize"), page);
    m_syncButton->setObjectName(QStringLiteral("syncStart"));
    m_syncButton->setStyleSheet(theme::buttonStyle(theme::ButtonRole::Green));
    cancel->setMinimumWidth(110);
    cancel->setAutoDefault(false);
    m_syncButton->setMinimumWidth(130);
    buttons->addWidget(note, 1);
    buttons->addWidget(cancel);
    buttons->addWidget(m_syncButton);
    layout->addLayout(buttons);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_syncButton, &QPushButton::clicked, this, [this] { synchronize(); });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *row, int column) {
        if (column != ActionColumn || row->data(0, KindRole).toInt() != 1)
            return;
        const QRect cell = m_tree->visualRect(m_tree->indexFromItem(row, ActionColumn));
        chooseAction(row, m_tree->viewport()->mapToGlobal(cell.bottomLeft() + QPoint(6, -3)));
    });
    return page;
}

void SyncDialog::onCompared(const Comparison &comparison)
{
    if (comparison.items.isEmpty()) {
        m_identical = comparison.identical;
        m_resultSummary = QStringLiteral("Sync with %1: everything is identical.").arg(m_remoteHost);
        showResult(QStringLiteral("Everything is identical"),
                   QStringLiteral("Both computers have the same %1 in “%2”. There is nothing to do.")
                       .arg(comparison.identical == 1 ? QStringLiteral("document") : QStringLiteral("%1 documents").arg(comparison.identical), m_dbName),
                   {}, true);
        return;
    }
    showComparison(comparison, m_remoteHost);
}

void SyncDialog::showComparison(const Comparison &comparison, const QString &remoteHost)
{
    m_remoteHost = remoteHost;
    m_items = comparison.items;
    m_identical = comparison.identical;
    m_compareInfo->setText(
        QStringLiteral("Compared %1 documents on this computer with %2 on %3. %4")
            .arg(comparison.localCount).arg(comparison.remoteCount).arg(remoteHost,
                 comparison.hadSnapshot
                     ? QStringLiteral("Check the suggestions below, change them where you like, then choose Synchronize.")
                     : QStringLiteral("This is the first sync with that computer, so nothing is treated as deleted. "
                                      "Check the suggestions, then choose Synchronize.")));
    fillTree();
    updateSummary();
    m_stack->setCurrentIndex(ComparePage);
}

void SyncDialog::fillTree()
{
    m_tree->clear();
    m_groupButtons.clear();
    m_rows.clear();
    static const Category order[] = {Category::Conflict,      Category::DeletedRemote, Category::DeletedLocal, Category::Renamed,
                                     Category::Companion,     Category::OnlyLocal,     Category::OnlyRemote};
    for (const Category category : order) {
        QList<int> members;
        for (int i = 0; i < m_items.size(); ++i)
            if (m_items.at(i).category == category)
                members << i;
        if (members.isEmpty())
            continue;
        auto *group = new QTreeWidgetItem(m_tree);
        group->setData(0, KindRole, 0);
        group->setData(1, KindRole, 0);
        group->setData(2, KindRole, 0);
        group->setData(0, IndexRole, int(category));
        group->setText(NameColumn, categoryTitle(category, m_remoteHost));
        const QString hint = categoryHint(category, m_remoteHost);
        group->setText(DetailColumn, (members.size() == 1 ? QStringLiteral("1 document") : QStringLiteral("%1 documents").arg(members.size()))
                                         + (hint.isEmpty() ? QString() : QStringLiteral("  ·  ") + hint));
        group->setFlags(Qt::ItemIsEnabled);

        // "All: …" setzt die Aktion für die ganze Gruppe.
        auto *holder = new QWidget(m_tree);
        // Mit Namen eingegrenzt, damit die Angabe nicht auf Kinder (Knopf, Menü) durchschlägt.
        holder->setObjectName(QStringLiteral("syncGroupHolder"));
        holder->setStyleSheet(QStringLiteral("#syncGroupHolder { background: transparent; }"));
        auto *holderLayout = new QHBoxLayout(holder);
        holderLayout->setContentsMargins(6, 7, 10, 8);
        auto *button = new GroupButton(holder);
        button->setObjectName(QStringLiteral("syncGroupAction%1").arg(int(category)));
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        auto *menu = new QMenu(button);
        theme::styleMenu(menu);
        const QList<Action> actions = actionsFor(category);
        for (const Action action : actions)
            connect(menu->addAction(QStringLiteral("All: %1").arg(actionLabel(action, category))), &QAction::triggered, this,
                    [this, category, action] { setGroupAction(category, action); });
        button->setMenu(menu);
        holderLayout->addWidget(button);
        m_tree->setItemWidget(group, ActionColumn, holder);
        m_groupButtons.insert(int(category), button);

        for (const int index : std::as_const(members)) {
            const Item &item = m_items.at(index);
            auto *row = new QTreeWidgetItem(group);
            for (int column = 0; column < 3; ++column)
                row->setData(column, KindRole, 1);
            row->setData(0, IndexRole, index);
            row->setText(NameColumn, item.displayName());
            const QString detail = detailText(item, m_remoteHost);
            row->setText(DetailColumn, detail);
            row->setToolTip(NameColumn, item.displayName());
            row->setToolTip(DetailColumn, detail);
            row->setFlags(Qt::ItemIsEnabled);
            m_rows.insert(index, row);
            setItemAction(index, item.action);
        }
        group->setExpanded(true);
    }
}

void SyncDialog::setItemAction(int index, Action action)
{
    Item &item = m_items[index];
    item.action = action;
    QTreeWidgetItem *row = m_rows.value(index);
    if (!row)
        return;
    QString label = actionLabel(action, item.category);
    // "Keep newer" sagt dazu, welche Seite gemeint ist.
    if (action == Action::KeepNewer || action == Action::TakeNewer) {
        const Action resolved = resolvedAction(item);
        if (resolved == Action::KeepLocal || resolved == Action::TakeLocal)
            label += QStringLiteral(" (from here)");
        else if (resolved == Action::KeepRemote || resolved == Action::TakeRemote)
            label += QStringLiteral(" (from there)");
        else if (resolved == Action::KeepBoth)
            label = QStringLiteral("Keep both (same age)");
    }
    row->setText(ActionColumn, label);
    row->setData(ActionColumn, StyleRole, actionStyle(item));
    row->setToolTip(ActionColumn, QStringLiteral("Click to choose what happens with this document"));
}

void SyncDialog::setGroupAction(Category category, Action action)
{
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).category == category)
            setItemAction(i, action);
    updateSummary();
}

void SyncDialog::chooseAction(QTreeWidgetItem *row, const QPoint &globalPos)
{
    const int index = row->data(0, IndexRole).toInt();
    if (index < 0 || index >= m_items.size())
        return;
    const Item &item = m_items.at(index);
    QMenu menu(this);
    theme::styleMenu(&menu);
    const QList<Action> actions = actionsFor(item.category);
    for (const Action action : actions) {
        QString label = actionLabel(action, item.category);
        if (action == item.defaultAction)
            label += QStringLiteral("   (suggested)");
        QAction *entry = menu.addAction(label);
        entry->setCheckable(true);
        entry->setChecked(action == item.action);
        entry->setData(int(action));
    }
    if (QAction *chosen = menu.exec(globalPos)) {
        setItemAction(index, Action(chosen->data().toInt()));
        updateSummary();
    }
}

void SyncDialog::updateSummary()
{
    const Summary summary = summarize(m_items);
    m_summary->setText(summaryText(summary, m_identical));
    m_syncButton->setEnabled(summary.actions() > 0);
    // Gruppenknöpfe: einheitliche Aktion nennen, sonst "mixed".
    for (auto it = m_groupButtons.constBegin(); it != m_groupButtons.constEnd(); ++it) {
        const Category category = Category(it.key());
        bool first = true, mixed = false;
        Action common = Action::Skip;
        for (const Item &item : std::as_const(m_items)) {
            if (item.category != category)
                continue;
            if (first) {
                common = item.action;
                first = false;
            } else if (item.action != common) {
                mixed = true;
                break;
            }
        }
        it.value()->setText(mixed ? QStringLiteral("All: (mixed)") : QStringLiteral("All: %1").arg(actionLabel(common, category)));
    }
    m_tree->viewport()->update();
}

void SyncDialog::synchronize()
{
    const Summary summary = summarize(m_items);
    if (summary.actions() == 0)
        return;
    if (summary.trashLocal + summary.trashRemote > 0) {
        QStringList parts;
        if (summary.trashLocal > 0)
            parts << QStringLiteral("%1 on this computer").arg(summary.trashLocal);
        if (summary.trashRemote > 0)
            parts << QStringLiteral("%1 on %2").arg(summary.trashRemote).arg(m_remoteHost);
        if (!dialogs::question(this, QStringLiteral("Sync"),
                               QStringLiteral("Documents will be moved to the system trash: %1.\n\nContinue?").arg(parts.join(QStringLiteral(", ")))))
            return;
    }
    m_executing = true;
    onProgress(QStringLiteral("Synchronizing…"), 0, 0);
    m_stack->setCurrentIndex(ProgressPage);
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, items = m_items] { worker->execute(items); });
}

// --- Seite 4: Ergebnis -----------------------------------------------------------------------

QWidget *SyncDialog::buildResultPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    layout->addSpacing(8);
    m_resultHead = new QLabel(page);
    layout->addWidget(m_resultHead);
    m_resultBody = wrapLabel(QString(), page);
    m_resultBody->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->addWidget(m_resultBody);
    m_resultErrors = new QPlainTextEdit(page);
    m_resultErrors->setReadOnly(true);
    m_resultErrors->setStyleSheet(QStringLiteral("QPlainTextEdit { background-color: %1; color: %2; border: 1px solid %3; border-radius: %4px; padding: 6px; }")
                                      .arg(theme::kSurface, theme::kText, theme::kBorder)
                                      .arg(theme::kRadius));
    layout->addWidget(m_resultErrors, 1);
    auto *spacer = new QWidget(page);
    spacer->setObjectName(QStringLiteral("syncResultSpacer"));
    layout->addWidget(spacer, 1);
    auto *buttons = new QHBoxLayout;
    auto *close = new QPushButton(QStringLiteral("Close"), page);
    close->setMinimumWidth(110);
    close->setDefault(true);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    return page;
}

void SyncDialog::showResult(const QString &headline, const QString &body, const QStringList &errors, bool good)
{
    m_executing = false;
    m_resultHead->setStyleSheet(QStringLiteral("font-size: 17px; font-weight: 600; color: %1;").arg(good ? theme::kGreen : theme::kYellow));
    m_resultHead->setText((good ? QStringLiteral("✓ ") : QString()) + headline);
    m_resultBody->setText(body);
    m_resultErrors->setVisible(!errors.isEmpty());
    if (QWidget *spacer = m_resultErrors->parentWidget()->findChild<QWidget *>(QStringLiteral("syncResultSpacer")))
        spacer->setVisible(errors.isEmpty());
    m_resultErrors->setPlainText(errors.join(QLatin1Char('\n')));
    m_stack->setCurrentIndex(ResultPage);
}

void SyncDialog::onExecuted(const ExecResult &result)
{
    m_localChanged = m_localChanged || result.localChanged;
    QString body = result.summary();
    if (result.remaining > 0 && !result.aborted)
        body += result.remaining == 1
                    ? QStringLiteral("\n\n1 difference was left as it is – you will see it again at the next sync.")
                    : QStringLiteral("\n\n%1 differences were left as they are – you will see them again at the next sync.").arg(result.remaining);
    if (!result.errors.isEmpty())
        body += QStringLiteral("\n\nThese problems occurred; everything else was carried out:");
    const QString headline = result.aborted ? QStringLiteral("Synchronization was interrupted")
                             : result.errors.isEmpty() ? QStringLiteral("Synchronization finished")
                             : result.errors.size() == 1 ? QStringLiteral("Finished with 1 problem")
                                                         : QStringLiteral("Finished with %1 problems").arg(result.errors.size());
    m_resultSummary = QStringLiteral("Sync with %1: %2").arg(m_remoteHost, result.summary());
    showResult(headline, body, result.errors, result.errors.isEmpty() && !result.aborted);
}

void SyncDialog::showPeersForTest(const QList<PeerInfo> &peers, const QString &stateText, bool error)
{
    m_searchTimer->stop();
    m_peers.clear();
    m_peerList->clear();
    for (const PeerInfo &peer : peers)
        addPeer(peer);
    if (!stateText.isEmpty())
        setPeerState(stateText, error, error);
    m_stack->setCurrentIndex(PeersPage);
}

} // namespace jv::sync
