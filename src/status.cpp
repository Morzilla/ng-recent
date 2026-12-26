// SPDX-License-Identifier: LGPL-2.1-or-later
//
// ng-recent-status: an icon in the system tray that says whether everything behind the list of recent files
// works: the ng-fsevents system service (running? listening to this home? lost events lately?) and this
// component's own journal. The list works without the service too, from the dates of the files: that is said
// as a limitation, not as an error.

#include "events.h"
#include "text.h"

#include <KStatusNotifierItem>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QUrl>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDateTime>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QSettings>
#include <QTimer>

#include <functional>

namespace
{
using NgRecent::tr2;
using NgRecent::tr2n;

// The first lines of one of the service's lists: only comments, whatever a translation makes of them. A line that is not
// one would be an entry, and the service would follow it before the user has written anything.
QString commentsOnly(const QString &text)
{
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &line : lines) {
        if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
            line.prepend(QLatin1String("# "));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

struct State {
    enum Level { Fine, Limited, Problem } level = Fine;
    bool absent = false; // the service is not installed at all: a part one may well do without, nothing to call for
    QString headline;
    QStringList lines; // everything, as sentences: the tool tip and the notification
    QList<std::pair<QString, QString>> facts; // the same as "what: how much", for the options window
    QStringList notes; // ... and what there is to explain
    int exclusions = -1, inclusions = -1; // entries of this user's two lists as the service reads them (-1: unknown)
    QString service; // the version of the file change service, where it answers
    qint64 loss = 0; // what is wrong is only that changes were lost, then (seconds): over, and the user can clear it. 0: nothing to clear
};

// The service keeps the time of the last loss, for everyone and for good: that it was seen is kept here, as the time that
// was cleared. A later loss has another time and is told again. (Earlier than the one cleared: the service lost its last
// minute in a power cut. Not believed when the one cleared is in the future, from a clock that was wrong.)
bool wasCleared(qint64 loss, qint64 cleared)
{
    return loss == cleared || (loss < cleared && cleared <= QDateTime::currentSecsSinceEpoch());
}

State look(qint64 cleared)
{
    State state;
    const QLocale locale;
    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.ng.FsEvents1"), QStringLiteral("/org/ng/FsEvents1"), QStringLiteral("org.ng.FsEvents1"),
                                                       QStringLiteral("Status"));
    const QDBusMessage reply = QDBusConnection::systemBus().call(call, QDBus::Block, 1500);
    const bool running = QDBusConnection::systemBus().interface()->isServiceRegistered(QStringLiteral("org.ng.FsEvents1"));
    if (!running) {
        // (is it there at all? The service is a part of its own, and a command to start what is not installed helps
        // nobody: systemd's units of packages, of the installer, and of an administrator)
        bool installed = false;
        for (const char *dir : {"/etc/systemd/system", "/usr/local/lib/systemd/system", "/usr/lib/systemd/system", "/lib/systemd/system"}) {
            installed = installed || QFileInfo::exists(QLatin1String(dir) + QLatin1String("/ng-fsevents.service"));
        }
        state.level = State::Limited;
        state.absent = !installed;
        state.headline = installed ? tr2("The file change service is not running", "Il servizio delle modifiche ai file non è in esecuzione")
                                   : tr2("The file change service is not installed", "Il servizio delle modifiche ai file non è installato");
        state.lines << tr2("The list of recent files still works, from the dates of the files in your folders. It does not see "
                           "what programs change deeper in the home, nor which program did it.",
                           "La lista dei file recenti funziona lo stesso, dalle date dei file nelle tue cartelle. Non vede "
                           "ciò che i programmi modificano più in profondità nella home, né quale programma l'ha fatto.");
        if (installed) {
            state.lines << tr2("Service: ng-fsevents (system). Start it with: sudo systemctl enable --now ng-fsevents",
                               "Servizio: ng-fsevents (di sistema). Si avvia con: sudo systemctl enable --now ng-fsevents");
        } else {
            state.lines << tr2("It is an optional part of its own. To add it: sudo dnf install ng-fsevents (Fedora), sudo apt install "
                               "ng-fsevents (Ubuntu), or \"Recent Files in real time\" in the Breeze NG installer (--only fsevents), "
                               "which says at the end if it could not install it and why.",
                               "È una parte a sé, facoltativa. Per aggiungerla: sudo dnf install ng-fsevents (Fedora), sudo apt install "
                               "ng-fsevents (Ubuntu), oppure \"File recenti in tempo reale\" nell'installer di Breeze NG (--only fsevents), "
                               "che alla fine dice se non è riuscito a installarlo e perché.");
        }
        state.notes = state.lines;
        state.facts.append({tr2("File change service", "Servizio delle modifiche ai file"), installed ? tr2("not running", "non in esecuzione") : tr2("not installed", "non installato")});
    } else if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        state.level = State::Problem;
        state.headline = tr2("The file change service does not answer", "Il servizio delle modifiche ai file non risponde");
        state.lines << (reply.errorMessage().isEmpty() ? tr2("No answer in time.", "Nessuna risposta in tempo.") : reply.errorMessage());
        state.notes = state.lines;
        state.facts.append({tr2("File change service", "Servizio delle modifiche ai file"), tr2("does not answer", "non risponde")});
    } else {
        const QVariantMap status = qdbus_cast<QVariantMap>(reply.arguments().constFirst());
        const qint64 started = status.value(QStringLiteral("started")).toLongLong();
        const qint64 overflowed = status.value(QStringLiteral("overflowed")).toLongLong();
        state.exclusions = status.contains(QStringLiteral("exclusions")) ? status.value(QStringLiteral("exclusions")).toInt() : -1;
        state.inclusions = status.contains(QStringLiteral("inclusions")) ? status.value(QStringLiteral("inclusions")).toInt() : -1;
        state.service = status.value(QStringLiteral("version")).toString();
        if (!status.value(QStringLiteral("watched")).toBool()) {
            state.level = State::Problem;
            state.headline = tr2("The service cannot listen to your home", "Il servizio non riesce ad ascoltare la tua home");
            state.lines << tr2("The system says: %1", "Il sistema dice: %1").arg(status.value(QStringLiteral("reason")).toString())
                        << tr2("(Some file systems cannot be listened to: a live system, a network folder.) The list still works from the dates of the files.",
                               "(Alcuni file system non si possono ascoltare: un sistema live, una cartella di rete.) La lista funziona lo stesso dalle date dei file.");
            state.notes = state.lines;
            state.facts.append({tr2("File change service", "Servizio delle modifiche ai file"), tr2("running, not listening to this home", "attivo, non ascolta questa home")});
        } else {
            state.headline = tr2("Recent files: everything works", "File recenti: tutto funziona");
            state.lines << tr2("File change service: running since %1", "Servizio delle modifiche ai file: attivo dal %1")
                               .arg(locale.toString(QDateTime::fromSecsSinceEpoch(started), QLocale::ShortFormat));
            state.facts.append({tr2("File change service", "Servizio delle modifiche ai file"),
                                tr2("running since %1", "attivo dal %1").arg(locale.toString(QDateTime::fromSecsSinceEpoch(started), QLocale::ShortFormat))});
            const QString when = locale.toString(QDateTime::fromSecsSinceEpoch(overflowed), QLocale::ShortFormat);
            const qint64 ago = QDateTime::currentSecsSinceEpoch() - overflowed;
            if (overflowed > 0 && ago < 24 * 3600 && !wasCleared(overflowed, cleared)) {
                state.level = State::Limited;
                state.loss = overflowed;
                state.headline = tr2("Recent files: some changes were lost", "File recenti: alcune modifiche sono andate perse");
                // (the list always reads the dates of the files too, in those folders and in the ones just inside them, but only
                // so many of them: see scan() in events.cpp)
                state.lines << tr2("Too many changes at once on %1: the service lost some of them. Files placed directly in Documents, Downloads "
                                   "and the like, or in a folder just inside them, are usually listed all the same, by their dates; where there are "
                                   "thousands of files, and deeper down, some may be missing until they change again.",
                                   "Troppe modifiche insieme il %1: il servizio ne ha perse alcune. I file che stanno direttamente in Documenti, "
                                   "Scaricati e simili, o in una cartella subito dentro, di solito ci sono lo stesso, dalle loro date; dove i file sono "
                                   "migliaia, e più in profondità, qualcuno può mancare finché non cambia di nuovo.")
                                   .arg(when);
                state.notes << state.lines.constLast();
            } else if (overflowed > 0 && ago < 14 * 24 * 3600) { // (as long as the journal it is missing from)
                state.facts.append({tr2("Changes last lost", "Ultime modifiche perse"), when});
            }
        }
        const uint days = status.value(QStringLiteral("days")).toUInt();
        const QString kept = tr2n(days, "kept %1 day", "kept %1 days", "tenuti %1 giorno", "tenuti %1 giorni").arg(days);
        const QString files = locale.toString(status.value(QStringLiteral("files")).toUInt());
        state.lines << tr2("Files in the service's journal: %1 (%2)", "File nel diario del servizio: %1 (%2)").arg(files, kept);
        state.facts.append({tr2("Files in its journal", "File nel suo diario"),
                            files + QStringLiteral(", ") + kept});
    }
    const QFileInfo journal(NgRecent::journalPath());
    state.lines << (journal.exists() ? tr2("What programs told they did: %1 (at most 400 KiB)", "Dichiarazioni dei programmi: %1 (al massimo 400 KiB)").arg(locale.formattedDataSize(journal.size()))
                                     : tr2("What programs told they did: none yet", "Dichiarazioni dei programmi: ancora nessuna"));
    state.facts.append({tr2("What programs told they did", "Dichiarazioni dei programmi"),
                        journal.exists() ? tr2("%1 of at most 400 KiB", "%1 su 400 KiB al massimo").arg(locale.formattedDataSize(journal.size())) : tr2("none yet", "ancora nessuna")});
    if (state.level != State::Fine && state.loss == 0 && !state.absent) {
        state.notes << tr2("This is still going on, so it cannot be cleared: it goes away by itself once it is solved.",
                           "È un problema ancora in corso, quindi non si può pulire: sparisce da solo quando è risolto.");
    }
    return state;
}
}

// "Info": what this is, in plain words, what it keeps and what it does not, where its files are and where it comes
// from. One window for the list (ng-recent) and for the service behind it (ng-fsevents): to the user they are one thing
QDialog *showInfo(QWidget *parent, const State &state)
{
    auto *info = new QDialog(parent);
    info->setAttribute(Qt::WA_DeleteOnClose);
    info->setWindowTitle(tr2("Recent files: about", "File recenti: informazioni"));
    info->setWindowIcon(QIcon::fromTheme(QStringLiteral("ngfsevents"), QIcon::fromTheme(QStringLiteral("document-open-recent"))));
    auto *layout = new QVBoxLayout(info);
    layout->setContentsMargins(22, 20, 22, 16);
    layout->setSpacing(12);
    const QString service = state.service.isEmpty() ? tr2("not running", "non in esecuzione") : state.service;
    const QString home = QStringLiteral("~/.config/ng-fsevents/");
    const QString text = tr2(
        "<h3>Recent Files</h3>"
        "<p>The list of what happened lately to your files, shown by Dolphin NG and by the Open/Save window "
        "(Dialog NG): what was made, modified, downloaded, and with which application.</p>"
        "<p><b>Two parts work for it.</b><br>"
        "<b>ng-recent</b> (version %1) builds the list. It runs as you, only when the list is looked at, and by itself "
        "it reads the dates of the files in your folders.<br>"
        "<b>ng-fsevents</b> (version %2) is a system service, optional. It asks the kernel which files change anywhere "
        "in your home, also with every program closed, and tells which program changed them.</p>"
        "<p><b>What the service keeps.</b> The names of the files that changed, when, and the program: never what is "
        "in a file. Its journal lasts 14 days and each user gets only their own entries. Nothing leaves this "
        "computer.</p>"
        "<p><b>What it leaves out.</b> For everyone: <code>/etc/ng-fsevents/exclude</code> (hidden files and folders, "
        "the disks of virtual machines, as it comes). For you: <code>%3exclude</code>, and "
        "<code>%3include</code> to record only some things, <code>%3always</code> for hidden folders where programs keep "
        "files of yours (Telegram's downloads are there already, in <code>/etc/ng-fsevents/always</code>). All a button "
        "away in the options.</p>"
        "<p><b>Where it cannot work.</b> A home folder on a network share, on FUSE or on the overlay of a live "
        "system cannot be watched as a whole: the list then works from the dates of the files alone.</p>"
        "<p>Free software by Morzilla, written with Claude (Anthropic); LGPL-2.1-or-later.<br>"
        "<a href=\"https://github.com/Morzilla/ng-recent\">github.com/Morzilla/ng-recent</a> · "
        "<a href=\"https://github.com/Morzilla/ng-fsevents\">github.com/Morzilla/ng-fsevents</a></p>",
        "<h3>File recenti</h3>"
        "<p>La lista di ciò che è successo di recente ai tuoi file, mostrata da Dolphin NG e dalla finestra Apri/Salva "
        "(Dialog NG): cosa è stato creato, modificato, scaricato, e con quale applicazione.</p>"
        "<p><b>Ci lavorano due parti.</b><br>"
        "<b>ng-recent</b> (versione %1) costruisce la lista. Gira come te, solo quando la lista viene guardata, e da "
        "solo legge le date dei file nelle tue cartelle.<br>"
        "<b>ng-fsevents</b> (versione %2) è un servizio di sistema, facoltativo. Chiede al kernel quali file cambiano "
        "in tutta la tua home, anche a programmi chiusi, e dice quale programma li ha cambiati.</p>"
        "<p><b>Cosa tiene il servizio.</b> I nomi dei file cambiati, quando, e il programma: mai il contenuto di un "
        "file. Il suo diario dura 14 giorni e ogni utente riceve solo le proprie voci. Niente esce da questo "
        "computer.</p>"
        "<p><b>Cosa lascia fuori.</b> Per tutti: <code>/etc/ng-fsevents/exclude</code> (file e cartelle nascosti, "
        "dischi delle macchine virtuali, così come viene installato). Per te: <code>%3exclude</code>, e "
        "<code>%3include</code> per registrare solo alcune cose, <code>%3always</code> per le cartelle nascoste in cui i "
        "programmi tengono file tuoi (quelle dei download di Telegram ci sono già, in <code>/etc/ng-fsevents/always</code>). "
        "Si aprono tutti dai pulsanti delle opzioni.</p>"
        "<p><b>Dove non può funzionare.</b> Una home su una condivisione di rete, su FUSE o sull'overlay di un "
        "sistema live non si può osservare per intero: la lista allora funziona solo dalle date dei file.</p>"
        "<p>Software libero di Morzilla, scritto con Claude (Anthropic); LGPL-2.1-or-later.<br>"
        "<a href=\"https://github.com/Morzilla/ng-recent\">github.com/Morzilla/ng-recent</a> · "
        "<a href=\"https://github.com/Morzilla/ng-fsevents\">github.com/Morzilla/ng-fsevents</a></p>")
                             .arg(QStringLiteral(NG_RECENT_VERSION), service.toHtmlEscaped(), home);
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::RichText);
    label->setWordWrap(true);
    label->setOpenExternalLinks(true);
    label->setTextInteractionFlags(Qt::TextBrowserInteraction);
    label->setMinimumWidth(480);
    layout->addWidget(label);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, info, &QDialog::close);
    layout->addWidget(buttons);
    info->show();
    return info;
}

class Remote : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.ng.RecentStatus")
public Q_SLOTS:
    void ShowOptions()
    {
        Q_EMIT optionsWanted();
    }
Q_SIGNALS:
    void optionsWanted();
};

// The notification that says changes were lost, with a button to clear it. KStatusNotifierItem's own has no buttons; the
// desktop's notifications are asked for directly, as it does, rather than through one more library.
class LossMessage : public QObject
{
    Q_OBJECT
public:
    explicit LossMessage(QObject *parent)
        : QObject(parent)
    {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.connect(m_service, m_path, m_service, QStringLiteral("ActionInvoked"), this, SLOT(invoked(uint,QString)));
        bus.connect(m_service, m_path, m_service, QStringLiteral("NotificationClosed"), this, SLOT(closed(uint,uint)));
    }
    void show(const State &state)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(m_service, m_path, m_service, QStringLiteral("Notify"));
        call << tr2("Recent files", "File recenti") << m_id << QStringLiteral("ngfsevents") << state.headline << state.lines.join(QLatin1Char('\n'))
             << QStringList{QStringLiteral("clear"), tr2("Clear the errors", "Pulisci gli errori")} << QVariantMap() << 10000;
        auto *answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
        connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer, loss = state.loss] {
            const QDBusPendingReply<uint> id = *answer;
            m_id = id.isError() ? 0 : id.value();
            m_loss = loss; // (with its id, not before: until then the button on the screen is of the loss told earlier)
            answer->deleteLater();
        });
    }
    void close() // (cleared elsewhere: its button has nothing left to do)
    {
        if (m_id != 0) {
            QDBusMessage call = QDBusMessage::createMethodCall(m_service, m_path, m_service, QStringLiteral("CloseNotification"));
            call << m_id;
            QDBusConnection::sessionBus().asyncCall(call);
            m_id = 0;
        }
    }
Q_SIGNALS:
    void clearWanted(qint64 loss);
private Q_SLOTS:
    void invoked(uint id, const QString &action)
    {
        if (id != 0 && id == m_id && action == QLatin1String("clear")) {
            Q_EMIT clearWanted(m_loss);
        }
    }
    void closed(uint id, uint)
    {
        if (id == m_id) {
            m_id = 0;
        }
    }

private:
    const QString m_service = QStringLiteral("org.freedesktop.Notifications");
    const QString m_path = QStringLiteral("/org/freedesktop/Notifications");
    uint m_id = 0;
    qint64 m_loss = 0;
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("ng-recent-status"));
    QApplication::setQuitOnLastWindowClosed(false);
    // one per session
    if (!qEnvironmentVariableIsSet("NG_RECENT_STATUS_SHOT") && !QDBusConnection::sessionBus().registerService(QStringLiteral("org.ng.RecentStatus"))) {
        // (the icon is there already: asked to show its options, it is told so)
        if (QCoreApplication::arguments().contains(QStringLiteral("--options"))) {
            QDBusConnection::sessionBus().call(QDBusMessage::createMethodCall(QStringLiteral("org.ng.RecentStatus"), QStringLiteral("/Status"),
                                                                              QStringLiteral("org.ng.RecentStatus"), QStringLiteral("ShowOptions")),
                                               QDBus::Block, 2000);
        }
        return 0;
    }

    KStatusNotifierItem item(QStringLiteral("ng-recent-status"));
    item.setCategory(KStatusNotifierItem::SystemServices);
    item.setTitle(tr2("Recent files", "File recenti"));
    item.setIconByName(QStringLiteral("ngfsevents"));
    item.setStandardActionsEnabled(true);

    QSettings settings(QStringLiteral("ng-recent"), QStringLiteral("status"));
    QAction *refreshAction = item.contextMenu()->addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), tr2("Check again", "Controlla di nuovo"));
    QAction *clearAction = item.contextMenu()->addAction(QIcon::fromTheme(QStringLiteral("edit-clear-all")), tr2("Clear the errors", "Pulisci gli errori"));
    clearAction->setVisible(false); // (there only while there is something to clear)
    QAction *optionsAction = item.contextMenu()->addAction(QIcon::fromTheme(QStringLiteral("configure")), tr2("Options…", "Opzioni…"));
    QAction *infoAction = item.contextMenu()->addAction(QIcon::fromTheme(QStringLiteral("help-about")), tr2("About…", "Informazioni…"));
    State state; // as last looked at: what the icon, the menu and the options show
    QObject::connect(infoAction, &QAction::triggered, &app, [&state] {
        showInfo(nullptr, state);
    });
    bool quiet = settings.value(QStringLiteral("OnlyProblems"), false).toBool();

    State::Level shown = State::Fine;
    bool first = true;
    QPointer<QDialog> options;
    std::function<void()> showInOptions; // brings the options window, when open, up to the state
    const auto refresh = [&] {
        state = look(settings.value(QStringLiteral("ClearedLoss"), 0).toLongLong());
        // (the icon itself changes, to the same one with a red or an amber dot: the tray draws no overlay on small icons)
        item.setIconByName(state.level == State::Problem ? QStringLiteral("ngfseventserror") : state.level == State::Limited ? QStringLiteral("ngfseventswarning") : QStringLiteral("ngfsevents"));
        item.setToolTip(QStringLiteral("ngfsevents"), state.headline, state.lines.join(QStringLiteral("<br/>")));
        // (passive: the tray keeps it among the hidden icons)
        // (a service that was never installed is not something to call for at every login: the icon stays among the
        // hidden ones, with its amber dot and what to do in its tooltip. It stood in the tray after every restart,
        // telling to start a unit that was not there: two people asked how to get rid of it)
        item.setStatus(state.level == State::Problem ? KStatusNotifierItem::NeedsAttention
                           : state.absent ? KStatusNotifierItem::Passive
                           : (state.level == State::Limited || !quiet) ? KStatusNotifierItem::Active : KStatusNotifierItem::Passive);
        if (!first && state.level != shown && state.level == State::Problem) {
            item.showMessage(state.headline, state.lines.value(0), QStringLiteral("dialog-warning"), 8000);
        }
        clearAction->setVisible(state.loss != 0);
        if (options) {
            showInOptions();
        }
        shown = state.level;
        first = false;
    };
    // The loss that was told is cleared, not whatever the service says by now: one that came since is told again
    LossMessage lossMessage(&app);
    const auto clear = [&](qint64 loss) {
        if (loss == 0) {
            return;
        }
        settings.setValue(QStringLiteral("ClearedLoss"), loss);
        settings.sync();
        if (settings.status() != QSettings::NoError) { // (cleared until the program is started again: said where one looks for why)
            qWarning("ng-recent-status: cannot write %s, this loss will be told again at the next start", qPrintable(settings.fileName()));
        }
        lossMessage.close();
        refresh();
    };
    QObject::connect(clearAction, &QAction::triggered, &app, [&] {
        clear(state.loss);
    });
    QObject::connect(&lossMessage, &LossMessage::clearWanted, &app, clear);
    QObject::connect(refreshAction, &QAction::triggered, &app, refresh);
    // Options: a small window (one at a time), not entries of the menu, where a slip of the pointer hides the icon
    QObject::connect(optionsAction, &QAction::triggered, &app, [&] {
        if (options) {
            options->raise();
            options->activateWindow();
            return;
        }
        refresh();
        options = new QDialog;
        options->setAttribute(Qt::WA_DeleteOnClose);
        options->setWindowTitle(tr2("Recent files: options", "File recenti: opzioni"));
        options->setWindowIcon(QIcon::fromTheme(QStringLiteral("ngfsevents"), QIcon::fromTheme(QStringLiteral("document-open-recent"))));
        auto *layout = new QVBoxLayout(options);
        layout->setContentsMargins(20, 18, 20, 16);
        layout->setSpacing(0);
        const QPalette palette = options->palette();
        const auto dim = [palette](QLabel *label) { // (the quieter text: the window's text at two thirds)
            QColor colour = palette.color(QPalette::WindowText);
            colour.setAlphaF(0.66);
            QPalette quieter = label->palette();
            quieter.setColor(QPalette::WindowText, colour);
            label->setPalette(quieter);
            return label;
        };
        const auto section = [&](const QString &title) { // a small heading over a part of the window, a line beside it
            auto *row = new QHBoxLayout;
            row->setSpacing(10);
            auto *label = new QLabel(title);
            QFont font = label->font();
            font.setBold(true);
            font.setPointSizeF(font.pointSizeF() * 0.92);
            label->setFont(font);
            dim(label);
            auto *line = new QFrame;
            line->setFrameShape(QFrame::HLine);
            line->setFrameShadow(QFrame::Plain);
            QPalette faint = line->palette();
            QColor colour = palette.color(QPalette::WindowText);
            colour.setAlphaF(0.18);
            faint.setColor(QPalette::WindowText, colour);
            line->setPalette(faint);
            row->addWidget(label);
            row->addWidget(line, 1);
            layout->addSpacing(18);
            layout->addLayout(row);
            layout->addSpacing(8);
        };

        // the state at a glance: a mark in its colour, the sentence, then the figures
        auto *top = new QHBoxLayout;
        top->setSpacing(14);
        auto *mark = new QLabel;
        const auto drawMark = [&state, mark] {
            // (drawn here, not an icon of the theme: green, amber or red whatever the icons in use look like)
            const qreal ratio = mark->devicePixelRatioF();
            QPixmap disc(QSize(40, 40) * ratio);
            disc.setDevicePixelRatio(ratio);
            disc.fill(Qt::transparent);
            QPainter painter(&disc);
            painter.setRenderHint(QPainter::Antialiasing);
            const QColor colour = state.level == State::Problem ? QColor(0xda, 0x44, 0x53) : state.level == State::Limited ? QColor(0xf6, 0x74, 0x00) : QColor(0x27, 0xae, 0x60);
            painter.setPen(Qt::NoPen);
            painter.setBrush(colour);
            painter.drawEllipse(QRectF(2, 2, 36, 36));
            QPen pen(Qt::white, 3.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            QPainterPath sign;
            if (state.level == State::Fine) { // a tick
                sign.moveTo(12.5, 20.5);
                sign.lineTo(18, 26);
                sign.lineTo(28, 14.5);
            } else if (state.level == State::Limited) { // an exclamation mark
                sign.moveTo(20, 11.5);
                sign.lineTo(20, 22);
                sign.moveTo(20, 28);
                sign.lineTo(20, 28.1);
            } else { // a cross
                sign.moveTo(14, 14);
                sign.lineTo(26, 26);
                sign.moveTo(26, 14);
                sign.lineTo(14, 26);
            }
            painter.drawPath(sign);
            painter.end();
            mark->setPixmap(disc);
        };
        mark->setFixedSize(40, 40);
        auto *headline = new QLabel;
        QFont big = headline->font();
        big.setBold(true);
        big.setPointSizeF(big.pointSizeF() * 1.25);
        headline->setFont(big);
        headline->setWordWrap(true);
        auto *under = dim(new QLabel);
        under->setWordWrap(true);
        auto *titles = new QVBoxLayout;
        titles->setSpacing(2);
        titles->addWidget(headline);
        titles->addWidget(under);
        top->addWidget(mark, 0, Qt::AlignTop);
        top->addLayout(titles, 1);
        layout->addLayout(top);

        section(tr2("State", "Stato"));
        auto *facts = new QFormLayout;
        facts->setContentsMargins(0, 0, 0, 0);
        facts->setHorizontalSpacing(14);
        facts->setVerticalSpacing(5);
        facts->setLabelAlignment(Qt::AlignLeft);
        layout->addLayout(facts);
        auto *notes = new QVBoxLayout;
        notes->setSpacing(6);
        layout->addLayout(notes);
        auto *clearButton = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-all")), tr2("Clear the errors", "Pulisci gli errori"));
        QObject::connect(clearButton, &QPushButton::clicked, options, [&] {
            clear(state.loss);
        });
        auto *clearRow = new QHBoxLayout;
        clearRow->addStretch(1);
        clearRow->addWidget(clearButton);
        layout->addLayout(clearRow);
        // As tall as its texts, plus what the user made it taller than \a before. (Left to itself a window opens at two
        // thirds of the screen at most, and with something to tell in it the explanations below were cut.) On a low screen,
        // where they do not fit, wider: the texts take fewer lines
        const auto fit = [&options, layout](int before) {
            if (before > 0 && layout->heightForWidth(options->width()) == before) {
                return; // (nothing to make room for: the size the user gave it, or a maximised window, stays)
            }
            const QSize most = options->screen()->availableGeometry().size() - QSize(48, 48); // (its title bar)
            const int extra = before > 0 ? qMax(0, options->height() - before) : 0;
            int width = options->width();
            while (layout->heightForWidth(width) > most.height() && width + 20 <= qMin(most.width(), 900)) {
                width += 20;
            }
            options->resize(width, qMin(layout->heightForWidth(width) + extra, most.height()));
        };
        showInOptions = [&, layout, dim, drawMark, fit, headline, under, facts, notes, clearRow, clearButton] {
            const bool open = options->isVisible();
            const int before = open ? layout->heightForWidth(options->width()) : 0;
            drawMark();
            headline->setText(state.headline);
            under->setText(state.level == State::Fine ? tr2("The list also tells what programs changed, and which one did it.",
                                                            "La lista dice anche cosa hanno modificato i programmi, e quale.")
                               : state.loss != 0 ? tr2("It works again: only something of that moment may be missing.",
                                                       "Ora funziona di nuovo: può mancare solo qualcosa di quel momento.")
                               : state.level == State::Limited ? tr2("The list works, with less to tell.", "La lista funziona, con meno da dire.")
                                                               : tr2("The list works from the dates of the files only.", "La lista funziona solo dalle date dei file."));
            while (facts->rowCount() > 0) {
                facts->removeRow(0);
            }
            for (const auto &fact : std::as_const(state.facts)) {
                auto *value = new QLabel(fact.second);
                value->setTextInteractionFlags(Qt::TextSelectableByMouse);
                facts->addRow(dim(new QLabel(fact.first)), value);
            }
            while (QLayoutItem *old = notes->takeAt(0)) {
                delete old->widget();
                delete old;
            }
            notes->setContentsMargins(0, state.notes.isEmpty() ? 0 : 6, 0, 0);
            for (const QString &note : std::as_const(state.notes)) {
                auto *text = dim(new QLabel(note));
                text->setWordWrap(true);
                text->setTextInteractionFlags(Qt::TextSelectableByMouse);
                notes->addWidget(text);
            }
            if (state.loss == 0 && clearButton->hasFocus()) {
                // (hidden with the focus in it, it would pass it on to the check box below: the next Space ticked that)
                if (auto *buttons = options->findChild<QDialogButtonBox *>()) {
                    buttons->button(QDialogButtonBox::Ok)->setFocus();
                }
            }
            clearButton->setVisible(state.loss != 0);
            clearRow->setContentsMargins(0, state.loss != 0 ? 8 : 0, 0, 0);
            if (open) { // (as much taller or shorter as what it says, once the new lines are in)
                QTimer::singleShot(0, options, [fit, before] {
                    fit(before);
                });
            }
        };

        section(tr2("The list", "La lista"));
        QSettings listSettings(QStringLiteral("ng-recent"), QStringLiteral("list"));
        auto *showOpened = new QCheckBox(tr2("List the files that were only opened too", "Elenca anche i file soltanto aperti"));
        showOpened->setChecked(listSettings.value(QStringLiteral("ShowOpened"), false).toBool());
        layout->addWidget(showOpened);
        layout->addSpacing(4);
        auto *onlyProblems = new QCheckBox(tr2("Show the icon in the tray only when something is wrong", "Mostra l'icona nel vassoio solo se qualcosa non va"));
        onlyProblems->setChecked(quiet);
        layout->addWidget(onlyProblems);

        // what the file change service records for this user: two text files, opened in the editor
        section(tr2("What is recorded", "Cosa viene registrato"));
        const auto entries = [](int count) {
            return count < 0 ? QString() : count == 0 ? tr2("no entries", "nessuna voce") : tr2n(count, "%1 entry", "%1 entries", "%1 voce", "%1 voci").arg(count);
        };
        auto *lists = new QGridLayout;
        lists->setContentsMargins(0, 0, 0, 0);
        lists->setHorizontalSpacing(14);
        lists->setVerticalSpacing(12);
        lists->setColumnStretch(0, 1);
        const auto listRow = [&](int row, const QString &title, const QString &count, const QString &text) {
            auto *name = new QLabel(count.isEmpty() ? title : title + QStringLiteral("  ·  ") + count);
            auto *about = dim(new QLabel(text));
            about->setWordWrap(true);
            auto *words = new QVBoxLayout;
            words->setSpacing(2);
            words->addWidget(name);
            words->addWidget(about);
            auto *button = new QPushButton(QIcon::fromTheme(QStringLiteral("document-edit")), tr2("Edit…", "Modifica…"));
            button->setProperty("ngTitle", QVariant::fromValue<QObject *>(name)); // (the line with the count, to update it)
            lists->addLayout(words, row, 0);
            lists->addWidget(button, row, 1, Qt::AlignTop);
            return button;
        };
        // (the count is of the two files together, the one for everyone and this user's)
        auto *exclusions = listRow(0, tr2("Left out", "Esclusi"), entries(state.exclusions),
                                   tr2("One per line: a name with * (\"*.iso\") or a folder (\"KVM/\"). Hidden things and the disks of virtual "
                                       "machines are left out already, for everyone.",
                                       "Uno per riga: un nome con * (\"*.iso\") o una cartella (\"KVM/\"). Le cose nascoste e i dischi delle "
                                       "macchine virtuali sono già esclusi, per tutti."));
        auto *inclusions = listRow(1, tr2("Only these", "Solo questi"), state.inclusions == 0 ? tr2("everything", "tutto") : entries(state.inclusions),
                                   tr2("Empty: everything is recorded. With entries (\"*.docx\", \"Documents/\"), only those are.",
                                       "Vuoto: viene registrato tutto. Con delle voci (\"*.docx\", \"Documenti/\"), solo quelle."));
        // (the folders recorded all the same: counted here from the two files, the one for everyone and this user's)
        const auto keptCount = [] {
            int count = 0;
            const QStringList files = {QStringLiteral("/etc/ng-fsevents/always"),
                                       QDir::homePath() + QStringLiteral("/.config/ng-fsevents/always")};
            for (const QString &name : files) {
                QFile file(name);
                if (file.open(QIODevice::ReadOnly)) {
                    const QList<QByteArray> lines = file.readAll().split('\n');
                    for (const QByteArray &line : lines) {
                        const QByteArray entry = line.trimmed();
                        count += !entry.isEmpty() && !entry.startsWith('#');
                    }
                }
            }
            return count;
        };
        auto *always = listRow(2, tr2("Recorded all the same", "Registrati comunque"), entries(keptCount()),
                               tr2("Folders recorded even though hidden or left out, where programs keep files of yours (\"~/.var/app/*/Downloads/\"). "
                                   "Telegram's downloads are there already, for everyone.",
                                   "Cartelle registrate anche se nascoste o escluse, dove i programmi tengono file tuoi (\"~/.var/app/*/Downloads/\"). "
                                   "I download di Telegram ci sono già, per tutti."));
        // (the count follows the user's file: saved in the editor while this window is open, it said "no entries" still)
        {
            const QString folder = QDir::homePath() + QStringLiteral("/.config/ng-fsevents");
            QDir().mkpath(folder);
            auto *watcher = new QFileSystemWatcher(options);
            watcher->addPath(folder);
            if (QFileInfo::exists(folder + QStringLiteral("/always"))) {
                watcher->addPath(folder + QStringLiteral("/always"));
            }
            auto *title = qobject_cast<QLabel *>(always->property("ngTitle").value<QObject *>());
            const auto recount = [watcher, folder, title, keptCount, entries] {
                // (an editor saves by putting a new file in place of the old one: watched again each time)
                const QString file = folder + QStringLiteral("/always");
                if (QFileInfo::exists(file) && !watcher->files().contains(file)) {
                    watcher->addPath(file);
                }
                if (title) {
                    title->setText(tr2("Recorded all the same", "Registrati comunque") + QStringLiteral("  ·  ") + entries(keptCount()));
                }
            };
            QObject::connect(watcher, &QFileSystemWatcher::fileChanged, options, recount);
            QObject::connect(watcher, &QFileSystemWatcher::directoryChanged, options, recount);
        }
        layout->addLayout(lists);
        layout->addSpacing(4);
        auto *saved = dim(new QLabel(tr2("They are read again as soon as they are saved.", "Vengono riletti appena salvati.")));
        layout->addWidget(saved);
        layout->addStretch(1);
        layout->addSpacing(18);
        options->setMinimumWidth(470);
        QObject::connect(inclusions, &QPushButton::clicked, options, [] {
            const QString folder = QDir::homePath() + QStringLiteral("/.config/ng-fsevents");
            QFile file(folder + QStringLiteral("/include"));
            if (!file.exists() && QDir().mkpath(folder) && file.open(QIODevice::WriteOnly)) {
                file.write(commentsOnly(tr2("# The only things the file change service (ng-fsevents) records, one entry per line.\n"
                               "# While this file has no entries, everything is recorded. What the other file leaves out\n"
                               "# (exclude, beside this one) stays out all the same.\n#\n"
                               "# A file name, with * and ?:        *.docx\n"
                               "# A folder of the home:             Documents/\n"
                               "# With names and folders together, a file must match one of each.\n",
                               "# Le sole cose che il servizio delle modifiche ai file (ng-fsevents) registra, una voce per riga.\n"
                               "# Finché questo file non ha voci, viene registrato tutto. Ciò che l'altro file esclude\n"
                               "# (exclude, accanto a questo) resta comunque fuori.\n#\n"
                               "# Un nome di file, con * e ?:       *.docx\n"
                               "# Una cartella della home:          Documenti/\n"
                               "# Con nomi e cartelle insieme, un file deve corrispondere a uno di ciascuno.\n"))
                               .toUtf8());
                file.close();
            }
            QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()));
        });
        QObject::connect(always, &QPushButton::clicked, options, [] {
            const QString folder = QDir::homePath() + QStringLiteral("/.config/ng-fsevents");
            QFile file(folder + QStringLiteral("/always"));
            if (!file.exists() && QDir().mkpath(folder) && file.open(QIODevice::WriteOnly)) {
                file.write(commentsOnly(tr2("# Folders the file change service (ng-fsevents) records for you all the same, even though they\n"
                               "# are hidden or left out: places where programs keep files that are your own.\n"
                               "#\n"
                               "# Already recorded, for every user of this computer, by the system file\n"
                               "#     /etc/ng-fsevents/always\n"
                               "# as it comes: Telegram's downloads and the Downloads folder of any Flatpak application.\n"
                               "#\n"
                               "# Here you add your own, one folder a line (of the home, or absolute). A * or ? stands for\n"
                               "# any name within one part of the path:\n"
                               "#   ~/.var/app/com.example.App/data/files/\n"
                               "#   ~/.local/share/*/attachments/\n",
                               "# Cartelle che il servizio delle modifiche ai file (ng-fsevents) registra comunque per te, anche\n"
                               "# se sono nascoste o escluse: posti in cui i programmi tengono file che sono tuoi.\n"
                               "#\n"
                               "# Già registrate, per tutti gli utenti di questo computer, dal file di sistema\n"
                               "#     /etc/ng-fsevents/always\n"
                               "# così come viene installato: i download di Telegram e la cartella Downloads di ogni app Flatpak.\n"
                               "#\n"
                               "# Qui aggiungi le tue, una cartella per riga (della home, o assoluta). Un * o ? vale per\n"
                               "# qualsiasi nome dentro una parte del percorso:\n"
                               "#   ~/.var/app/com.example.App/data/files/\n"
                               "#   ~/.local/share/*/attachments/\n"))
                               .toUtf8());
                file.close();
            }
            QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()));
        });
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        // (what all of this is and what it keeps, a click away from where one decides about it)
        QPushButton *about = buttons->addButton(tr2("Info", "Info"), QDialogButtonBox::HelpRole);
        about->setIcon(QIcon::fromTheme(QStringLiteral("help-about")));
        QObject::connect(about, &QPushButton::clicked, options, [&options, &state] {
            showInfo(options, state);
        });
        layout->addWidget(buttons);
        QObject::connect(exclusions, &QPushButton::clicked, options, [] {
            const QString folder = QDir::homePath() + QStringLiteral("/.config/ng-fsevents");
            QFile file(folder + QStringLiteral("/exclude"));
            if (!file.exists() && QDir().mkpath(folder) && file.open(QIODevice::WriteOnly)) {
                file.write(commentsOnly(tr2("# What the file change service (ng-fsevents) leaves out for you, one entry per line.\n"
                               "#\n"
                               "# Already left out, for every user of this computer, by the system file\n"
                               "#     /etc/ng-fsevents/exclude\n"
                               "# as it comes: hidden folders and hidden files, and the disks of virtual machines.\n"
                               "# There is no need to repeat them here. To have one of them recorded, that file is the\n"
                               "# one to change (as administrator).\n"
                               "#\n"
                               "# Here you add your own:\n"
                               "#   a file name, with * and ?:          *.iso\n"
                               "#   a folder of the home:               KVM/\n"
                               "#   a folder's name, wherever it is:    temp-*/\n",
                               "# Cosa il servizio delle modifiche ai file (ng-fsevents) esclude per te, una voce per riga.\n"
                               "#\n"
                               "# Già esclusi, per tutti gli utenti di questo computer, dal file di sistema\n"
                               "#     /etc/ng-fsevents/exclude\n"
                               "# così come viene installato: cartelle e file nascosti, e i dischi delle macchine virtuali.\n"
                               "# Non serve ripeterli qui. Per farne registrare uno va modificato quel file\n"
                               "# (come amministratore).\n"
                               "#\n"
                               "# Qui aggiungi le tue:\n"
                               "#   un nome di file, con * e ?:         *.iso\n"
                               "#   una cartella della home:            KVM/\n"
                               "#   un nome di cartella, ovunque sia:   temp-*/\n"))
                               .toUtf8());
                file.close();
            }
            QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()));
        });
        QObject::connect(buttons, &QDialogButtonBox::rejected, options, &QDialog::reject);
        QObject::connect(buttons, &QDialogButtonBox::accepted, options, [&, onlyProblems, showOpened] {
            QSettings(QStringLiteral("ng-recent"), QStringLiteral("list")).setValue(QStringLiteral("ShowOpened"), showOpened->isChecked());
            quiet = onlyProblems->isChecked();
            settings.setValue(QStringLiteral("OnlyProblems"), quiet);
            options->accept();
            refresh();
        });
        showInOptions();
        options->adjustSize();
        fit(0);
        options->show();
        // (a picture of the window, to look at it without a desktop: NG_RECENT_STATUS_SHOT=file)
        const QString shot = qEnvironmentVariable("NG_RECENT_STATUS_SHOT");
        if (!shot.isEmpty()) {
            // (a file name with "info" in it: the picture is of the Info window; with "cleared": after the button)
            if (shot.contains(QLatin1String("cleared"))) {
                QTimer::singleShot(200, clearButton, &QPushButton::click);
            }
            QWidget *pictured = shot.contains(QLatin1String("info")) ? static_cast<QWidget *>(showInfo(options, state)) : options.data();
            QTimer::singleShot(600, options, [pictured, shot] {
                pictured->grab().save(shot);
                QCoreApplication::quit();
            });
        }
    });
    // a click: the state said in a notification (there is no window to show)
    QObject::connect(&item, &KStatusNotifierItem::activateRequested, &app, [&] {
        refresh();
        if (state.loss != 0) {
            lossMessage.show(state);
            return;
        }
        item.showMessage(state.headline, state.lines.join(QLatin1Char('\n')), QStringLiteral("ngfsevents"), 10000);
    });

    // at once when the service comes or goes, and every few minutes for the rest
    QDBusServiceWatcher watcher(QStringLiteral("org.ng.FsEvents1"), QDBusConnection::systemBus(), QDBusServiceWatcher::WatchForOwnerChange);
    QObject::connect(&watcher, &QDBusServiceWatcher::serviceOwnerChanged, &app, [&] {
        QTimer::singleShot(1500, &app, refresh);
    });
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, refresh);
    timer.start(5 * 60 * 1000);
    refresh();
    // "ng-recent-status --options" started again reaches the icon that is there through this
    Remote remote;
    QObject::connect(&remote, &Remote::optionsWanted, optionsAction, &QAction::trigger);
    QDBusConnection::sessionBus().registerObject(QStringLiteral("/Status"), &remote, QDBusConnection::ExportAllSlots);
    if (app.arguments().contains(QStringLiteral("--options"))) {
        QTimer::singleShot(0, optionsAction, &QAction::trigger); // (the options at once: for a settings page to call)
    }
    return app.exec();
}

#include "status.moc"
