// SPDX-License-Identifier: LGPL-2.1-or-later
#include "events.h"
#include "text.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTimeZone>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>
#include <cerrno>
#include <list>
#include <memory>
#include <vector>
#include <sys/xattr.h>

namespace NgRecent
{
static QString attribute(const QString &path, const char *name)
{
    const QByteArray file = QFile::encodeName(path);
    char value[1024];
    ssize_t size = getxattr(file.constData(), name, value, sizeof(value));
    if (size < 0 && errno == ERANGE) {
        // (a longer one: the signed address of a download easily is)
        QByteArray longer(64 * 1024, Qt::Uninitialized);
        size = getxattr(file.constData(), name, longer.data(), longer.size());
        return size > 0 ? QString::fromUtf8(longer.constData(), size) : QString();
    }
    return size > 0 ? QString::fromUtf8(value, int(size)) : QString();
}

QString journalPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/ng-recent/journal.tsv");
}

// What one does to one's files is nobody else's: a journal others can read, from before that was looked after, is put right.
// (Where that cannot be done, a disk that knows no owners, the journal is used all the same: who reads there is up to the disk)
static void ownerOnly(QFile &journal)
{
    if (journal.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther)) {
        journal.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    }
}

bool note(const QString &path, Kind kind, const QString &detail, const QString &source, const QString &by)
{
    const QString file = journalPath();
    QDir().mkpath(QFileInfo(file).absolutePath());
    // (Dolphin NG and ng-recentd write here, each when it has something to say: one at a time, or what one adds while the
    // other shortens the file is lost)
    QLockFile lock(file + QStringLiteral(".lock"));
    lock.setStaleLockTime(5000);
    lock.tryLock(1000); // (not had: written all the same)
    QFile journal(file);
    ownerOnly(journal);
    // (kept short: past 400 KiB the older half goes)
    if (journal.size() > 400 * 1024 && journal.open(QIODevice::ReadOnly)) {
        const QByteArray all = journal.readAll();
        journal.close();
        const int cut = all.indexOf('\n', all.size() / 2);
        if (cut > 0 && journal.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            journal.write(all.mid(cut + 1));
            journal.close();
        }
    }
    if (!journal.open(QIODevice::WriteOnly | QIODevice::Append, QFile::ReadOwner | QFile::WriteOwner)) { // (a new one is made so)
        return false;
    }
    // (a tab or a new line in a name is written as \t or \n, a backslash doubled: the reader gets the same name back)
    auto clean = [](QString text) {
        return text.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('\t'), QLatin1String("\\t")).replace(QLatin1Char('\n'), QLatin1String("\\n"));
    };
    const QStringList fields{QString::number(QDateTime::currentMSecsSinceEpoch()), QString::number(int(kind)), clean(path), clean(detail), clean(source), clean(by),
                              QStringLiteral("e")}; // ("e": the fields of this line are escaped; older lines have no seventh field)
    const QByteArray line = fields.join(QLatin1Char('\t')).toUtf8() + '\n';
    return journal.write(line) == line.size() && journal.flush();
}

namespace
{
// The applications of the desktop, to give a program its name ("gimp-3.0" is "GIMP") and to tell a browser:
// by the id of the desktop entry and by the program it starts
struct Application {
    QString name;
    bool browser = false;
    bool hidden = false; // not shown in the menus
    bool own = false; // the entry named after the program
    QString tool; // no application: the bare name of the program
};
struct Applications {
    QHash<QString, Application> byId;
    QHash<QString, Application> byProgram;

    Applications()
    {
        const QString language = QLocale().name(); // it_IT
        const QStringList wanted{QStringLiteral("Name[") + language + QLatin1Char(']'), QStringLiteral("Name[") + language.section(QLatin1Char('_'), 0, 0) + QLatin1Char(']'),
                                 QStringLiteral("Name")};
        const QStringList folders = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
        for (const QString &folder : folders) {
            QDirIterator it(folder, {QStringLiteral("*.desktop")}, QDir::Files);
            while (it.hasNext()) {
                QFile file(it.next());
                if (!file.open(QIODevice::ReadOnly)) {
                    continue;
                }
                QHash<QString, QString> keys;
                bool inEntry = false;
                while (!file.atEnd()) {
                    const QString line = QString::fromUtf8(file.readLine()).trimmed();
                    if (line.startsWith(QLatin1Char('['))) {
                        inEntry = line == QLatin1String("[Desktop Entry]");
                        continue;
                    }
                    const int equals = line.indexOf(QLatin1Char('='));
                    if (inEntry && equals > 0) {
                        keys.insert(line.left(equals).trimmed(), line.mid(equals + 1).trimmed());
                    }
                }
                Application application;
                for (const QString &key : wanted) {
                    if (application.name.isEmpty()) {
                        application.name = keys.value(key);
                    }
                }
                if (application.name.isEmpty() || keys.value(QStringLiteral("Type"), QStringLiteral("Application")) != QLatin1String("Application")) {
                    continue;
                }
                application.browser = keys.value(QStringLiteral("Categories")).split(QLatin1Char(';')).contains(QLatin1String("WebBrowser"));
                const QString id = it.fileInfo().completeBaseName().toLower();
                if (!byId.contains(id)) {
                    byId.insert(id, application); // (the user's own entries come first in the list of folders)
                }
                // the program: the first word of Exec that is not "env" or a variable
                const QStringList words = keys.value(QStringLiteral("Exec")).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                for (const QString &word : words) {
                    if (word == QLatin1String("env") || (word.contains(QLatin1Char('=')) && !word.startsWith(QLatin1Char('/')))) {
                        continue;
                    }
                    const QString program = word.section(QLatin1Char('/'), -1);
                    // (several entries may start one program: the program's own entry is preferred, "org.kde.ark" for
                    // "ark", then one that is shown in the menus; "Quick Extract" also starts ark)
                    application.hidden = keys.value(QStringLiteral("NoDisplay")) == QLatin1String("true");
                    application.own = id == program.toLower() || id.endsWith(QLatin1Char('.') + program.toLower());
                    const auto known = byProgram.constFind(program);
                    const bool better = known == byProgram.cend() || (application.own && !known->own) || (!known->own && known->hidden && !application.hidden);
                    if (!program.isEmpty() && !program.startsWith(QLatin1Char('%')) && better) {
                        byProgram.insert(program, application);
                    }
                    break;
                }
            }
        }
    }

    Application find(const QString &id, const QString &program) const
    {
        if (!id.isEmpty()) {
            const auto it = byId.constFind(id.toLower());
            if (it != byId.cend()) {
                return *it;
            }
            // (a Snap names its entries <snap>_<application>)
            const auto snap = byId.constFind(id.toLower() + QLatin1Char('_') + id.toLower());
            if (snap != byId.cend()) {
                return *snap;
            }
        }
        // tools that move files about for someone else say nothing about who did it; file managers say it better
        // themselves (Dolphin NG's own notes)
        static const QSet<QString> nobody{QStringLiteral("sh"),    QStringLiteral("bash"),  QStringLiteral("zsh"),   QStringLiteral("fish"),    QStringLiteral("dash"),
                                          QStringLiteral("cp"),    QStringLiteral("mv"),    QStringLiteral("touch"), QStringLiteral("mkdir"),   QStringLiteral("cat"),
                                          QStringLiteral("tee"),   QStringLiteral("dd"),    QStringLiteral("ln"),    QStringLiteral("install"), QStringLiteral("kioworker"),
                                          QStringLiteral("dolphin"), QStringLiteral("dolphin-ng"), QStringLiteral("ng-job")};
        if (program.isEmpty() || nobody.contains(program)) {
            return {};
        }
        // (a program that is no application of the desktop, a compiler or a tool: its name is kept apart, for the
        // one line of a bulk change; "modified with cc1plus" under a file tells nobody anything)
        const auto it = byProgram.constFind(program);
        return it != byProgram.cend() ? *it : Application{QString(), false, false, false, program};
    }
};

const Applications &desktopApplications()
{
    static const Applications applications;
    return applications;
}

struct Operation {
    QString folder;
    qint64 first = 0;
    qint64 last = 0;
    int count = 0;
    uint kinds = 0;
    QString by;
    QString tool; // the bare name of the program, when it is no application
};

// What this user asked never to see again (Dolphin NG's "Always leave this folder out" and "...these files out"): the
// file change service's own list, ~/.config/ng-fsevents/exclude, written as it reads it. The service leaves those out
// by itself; the dates of the files, the journal and the desktop's recent documents brought them back
struct LeftOut {
    QStringList folders;
    QList<QRegularExpression> folderNames, names;
    const QString realHome = QFileInfo(QDir::homePath()).canonicalFilePath();
    mutable QHash<QString, QString> realFolders; // folder -> its real path: asked of the disk once, not for each file in it

    LeftOut()
    {
        QFile file(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/ng-fsevents/exclude"));
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        const QStringList lines = QString::fromUtf8(file.read(64 * 1024)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
                continue;
            }
            const QString single = line.endsWith(QLatin1Char('/')) ? line.chopped(1) : QString();
            if (!single.isEmpty() && !single.contains(QLatin1Char('/')) && (single.contains(QLatin1Char('*')) || single.contains(QLatin1Char('?')))) {
                addValid(folderNames, single);
            } else if (line.contains(QLatin1Char('/'))) {
                if (line.startsWith(QLatin1String("~/"))) {
                    line.remove(0, 2);
                }
                const QString folder = QDir::cleanPath(line.startsWith(QLatin1Char('/')) ? line : QDir::homePath() + QLatin1Char('/') + line);
                if (folder != QDir::homePath()) {
                    folders.append(folder);
                    // (by its other names too: reached through a link, or with the home's real path written)
                    const QString real = QFileInfo(folder).canonicalFilePath();
                    for (const QString &other : {real, !real.isEmpty() && real.startsWith(realHome + QLatin1Char('/')) ? QDir::homePath() + real.mid(realHome.size()) : QString()}) {
                        if (!other.isEmpty() && other != QDir::homePath() && other != realHome && !folders.contains(other)) {
                            folders.append(other);
                        }
                    }
                }
            } else {
                addValid(names, line);
            }
        }
    }

    // by the name it is reached by and by its real paths: a link outside them may lead into the folders left out
    bool has(const QFileInfo &info) const
    {
        if (folders.isEmpty() && folderNames.isEmpty() && names.isEmpty()) {
            return false;
        }
        const QString path = info.absoluteFilePath();
        const bool isFolder = !folderNames.isEmpty() && info.isDir();
        if (matches(path, isFolder)) {
            return true;
        }
        // (a link has two: where it lies itself, and what it leads to)
        const QString place = realPlace(path);
        if (place != path && matches(place, isFolder)) {
            return true;
        }
        const QString target = info.isSymLink() ? info.canonicalFilePath() : QString();
        return !target.isEmpty() && matches(target, isFolder);
    }

private:
    // (a line that is no pattern, as "[", is passed over as the service does: it would write a warning for each file)
    static void addValid(QList<QRegularExpression> &patterns, const QString &wildcard)
    {
        const QRegularExpression pattern = QRegularExpression::fromWildcard(wildcard, Qt::CaseInsensitive);
        if (pattern.isValid()) {
            patterns.append(pattern);
        }
    }

    // with the real path of the folder it is in
    QString realPlace(const QString &path) const
    {
        const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
        const QString folder = path.left(slash);
        auto it = realFolders.constFind(folder);
        if (it == realFolders.cend()) {
            it = realFolders.insert(folder, QFileInfo(folder).canonicalFilePath());
        }
        return it->isEmpty() || *it == folder ? path : QDir(*it).filePath(path.mid(slash + 1));
    }

    bool matches(const QString &path, bool isFolder) const
    {
        const auto anyOf = [](const QList<QRegularExpression> &patterns, QStringView name) {
            return std::any_of(patterns.cbegin(), patterns.cend(), [name](const QRegularExpression &pattern) {
                return pattern.matchView(name).hasMatch();
            });
        };
        for (const QString &folder : folders) {
            if (path.startsWith(folder) && (path.size() == folder.size() || path.at(folder.size()) == QLatin1Char('/'))) {
                return true;
            }
        }
        const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
        if (!names.isEmpty() && anyOf(names, QStringView(path).mid(slash + 1))) {
            return true;
        }
        if (!folderNames.isEmpty()) {
            QStringView folder = isFolder ? QStringView(path) : QStringView(path).left(slash); // (a folder's own name counts, a file's does not)
            for (const QString &home : {QDir::homePath(), realHome}) {
                if (folder.startsWith(home) && (folder.size() == home.size() || folder.at(home.size()) == QLatin1Char('/'))) {
                    folder = folder.mid(home.size()); // (the folders in the home, not those on the way to it)
                    break;
                }
            }
            for (const QStringView part : folder.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
                if (anyOf(folderNames, part)) {
                    return true;
                }
            }
        }
        return false;
    }
};

struct Collector {
    qint64 since = 0;
    qint64 until = 0; // now, or a moment later: a date past it is not when something happened (a clock that was wrong)
    const LeftOut left;
    QHash<QString, Event> newest;
    QHash<QString, qint64> toldAt; // when the action a line shows was said, where the line has a later time
    QHash<quint64, Operation> operations;
    bool showOpened = false;
    bool serviceAnswered = false; // the ng-fsevents service said what it knows (it tells which files were changed in one go)

    // Without the service nobody says what was done in one go: it is guessed from the dates. Files of one folder
    // made or changed one right after the other (an archive unpacked there, a batch of pictures saved, a folder
    // copied) are one operation, when they are \a atLeast or more. Downloads stay lines of their own: each one was
    // asked for. The number of a guessed operation has its top bit set (the service counts from 1) and comes from
    // the folder and the first moment, so that a view asking again for "its files" finds the same one
    void guessOperations(int atLeast)
    {
        const qint64 gap = 20000; // (milliseconds between one file and the next of the same go)
        QHash<QString, QList<Event *>> byFolder;
        for (auto it = newest.begin(); it != newest.end(); ++it) {
            if (it->folder || it->operation != 0 || !(it->kind == Created || it->kind == Modified || it->kind == Added)) {
                continue;
            }
            byFolder[it->path.left(it->path.lastIndexOf(QLatin1Char('/')))].append(&*it);
        }
        for (auto it = byFolder.begin(); it != byFolder.end(); ++it) {
            QList<Event *> &files = it.value();
            if (files.size() < atLeast) {
                continue;
            }
            std::sort(files.begin(), files.end(), [](const Event *a, const Event *b) {
                return a->when < b->when;
            });
            int from = 0;
            for (int i = 1; i <= files.size(); ++i) {
                if (i < files.size() && files.at(i)->when - files.at(i - 1)->when <= gap) {
                    continue;
                }
                if (i - from >= atLeast) {
                    Operation operation;
                    operation.folder = it.key();
                    operation.first = files.at(from)->when;
                    operation.last = files.at(i - 1)->when;
                    operation.count = i - from;
                    const quint64 id = (quint64(1) << 63) | ((quint64(qHash(it.key(), size_t(0))) ^ quint64(operation.first)) & ~(quint64(1) << 63));
                    for (int k = from; k < i; ++k) {
                        Event *file = files.at(k);
                        operation.kinds |= file->kind == Created ? 1 : file->kind == Added ? 4 : 2;
                        file->operation = id;
                    }
                    operations.insert(id, operation);
                }
                from = i;
            }
        }
    }

    // hidden files and unfinished downloads are not in the list, whichever source knows of them
    static bool leftOut(const QString &path)
    {
        const QString name = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
        return name.startsWith(QLatin1Char('.')) || name.endsWith(QLatin1String(".part")) || name.endsWith(QLatin1String(".crdownload"))
            || name.endsWith(QLatin1Char('~'));
    }

    void add(const Event &event)
    {
        if (event.when < since || event.when > until || event.path.isEmpty() || leftOut(event.path)) {
            return;
        }
        auto it = newest.find(event.path);
        if (it == newest.end()) {
            newest.insert(event.path, event);
            return;
        }
        // one line for each file: its latest event. But "opened" or "modified" a moment after it arrived says less
        // than how it arrived (a download is opened at once; a new file is written to for a while), and what a
        // program said it did (a journal line, a quick action) says more than what the dates of the file suggest
        const bool plain = event.kind == Opened || event.kind == Modified || event.kind == Created;
        const bool told = it->kind == Downloaded || it->kind == Made || it->kind == Added;
        // (two sources about one moment: who did it, and where a download came from, are kept from either)
        const bool together = qAbs(event.when - it->when) < 180000;
        const Event before = *it;
        // what the service knows of the same moment stays with the line that is kept, whichever it is: who did it,
        // whether it was done on its own, which operation it was part of. Only of the same moment: a note made a
        // day later is not part of that operation
        const auto keep = [together](Event &kept, const Event &other) {
            if (!together) {
                return;
            }
            if (kept.by.isEmpty()) {
                kept.by = other.by;
            }
            if (kept.operation == 0) {
                kept.operation = other.operation;
            }
            kept.automatic = kept.automatic || other.automatic;
        };
        if (event.when >= it->when) {
            if (plain && (told || it->kind == Created) && together) {
                keep(*it, event);
                return;
            }
            *it = event;
            if (!plain) {
                toldAt.insert(event.path, event.when); // (the action shown now, and when it was said)
            }
            if (it->folder != before.folder) {
                it->folder = before.folder || event.folder;
            }
        } else if (!plain && together
                   && (it->kind == Opened || it->kind == Modified || it->kind == Created
                       || (toldAt.contains(event.path) && event.when > toldAt.value(event.path)))) {
            // (the line keeps the time of the file's latest change and takes what a program said it did; of two
            // things said, the later one, by the time each was said and not by the time the line shows)
            const qint64 when = it->when;
            *it = event;
            it->when = when;
            toldAt.insert(event.path, event.when);
        } else {
            keep(*it, event);
            return;
        }
        keep(*it, before);
        if (together && it->kind == before.kind && it->detail.isEmpty()) {
            it->detail = before.detail;
        }
    }

    // a folder being gone through, one entry at a time, never its whole list
    struct Folder {
        QString path;
        int depth = 1; // how deep to go from there
        std::unique_ptr<QDirIterator> entries; // (opened at its first turn)
    };
    using Folders = std::list<Folder>;

    // a folder people keep their things in, and those found inside it
    struct Walk {
        Folders own, inside;
    };

    // The folders people keep their things in, two levels deep: what is new in them, by the dates of the files. At most
    // budget entries are looked at, a few of each folder in turn, and as many of a folder's own as of those of the folders
    // in it: one with a hundred thousand files leaves out neither the others nor what is inside it, and many folders
    // inside do not leave out its own files
    void scan(std::vector<Walk> walks, int budget)
    {
        bool more = true;
        while (more && budget > 0) {
            more = false;
            for (Walk &walk : walks) {
                turn(walk.own, walk, budget);
                turn(walk.inside, walk, budget);
                more = more || !walk.own.empty() || !walk.inside.empty();
            }
        }
    }

    // 200 entries of the first of these folders, and of the next ones where it has fewer. One that has more goes behind the
    // others (so few are open at a time: only those that had a whole turn, a hundred at most with 20000 entries to look at)
    void turn(Folders &folders, Walk &walk, int &budget)
    {
        for (int looked = 0; looked < 200 && budget > 0 && !folders.empty();) {
            Folder &folder = folders.front();
            if (!folder.entries) {
                folder.entries = std::make_unique<QDirIterator>(folder.path, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
            }
            if (!folder.entries->hasNext()) {
                folders.pop_front();
                continue;
            }
            --budget;
            ++looked;
            look(folder.entries->nextFileInfo(), folder.depth, walk);
        }
        if (folders.size() > 1 && folders.front().entries) {
            folders.splice(folders.end(), folders, folders.begin());
        }
    }

    void look(const QFileInfo &info, int depth, Walk &walk)
    {
        const QString name = info.fileName();
        if (name.endsWith(QLatin1String(".part")) || name.endsWith(QLatin1String(".crdownload")) || name.endsWith(QLatin1Char('~'))) {
            return;
        }
        // (asked for in UTC: a moment is the same number in any zone, and each local time costs a look at /etc/localtime)
        const QDateTime birth = info.birthTime(QTimeZone::UTC);
        const qint64 born = birth.isValid() ? birth.toMSecsSinceEpoch() : 0;
        qint64 changed = info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
        if (changed > until) {
            changed = born; // (a date still to come, a camera's or a program's: it kept the file first in the list for years)
        }
        Event event;
        event.path = info.absoluteFilePath();
        event.folder = info.isDir();
        if (event.folder) {
            if (left.has(info)) {
                return;
            }
            // (a folder's own date moves with every file put in it: only its making counts)
            if (born >= since) {
                event.kind = Created;
                event.when = born;
                add(event);
            }
            if (depth > 1 && !info.isSymLink()) {
                walk.inside.push_back({event.path, depth - 1, nullptr});
            }
            return;
        }
        event.when = qMax(born, changed);
        if (event.when < since || left.has(info)) {
            return;
        }
        event.kind = born > changed + 5000 ? Added : (born > 0 && changed > born + 5000) ? Modified : Created;
        const QString action = attribute(event.path, "user.dolphin-ng.made-by");
        const QString origin = attribute(event.path, "user.xdg.origin.url");
        if (!action.isEmpty() && event.kind != Modified) {
            event.kind = Made;
            event.detail = action;
            event.source = attribute(event.path, "user.dolphin-ng.made-from");
        } else if (!origin.isEmpty() && event.kind != Modified) {
            QString host = QUrl(origin).host();
            if (host.startsWith(QLatin1String("www."))) {
                host = host.mid(4);
            }
            if (!host.isEmpty()) {
                event.kind = Downloaded;
                event.detail = host;
            }
        }
        add(event);
    }

    // the desktop's recent documents: what applications opened
    void opened()
    {
        QFile file(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/recently-used.xbel"));
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        QXmlStreamReader xml(&file);
        QUrl url;
        QDateTime when;
        while (!xml.atEnd()) {
            const QXmlStreamReader::TokenType token = xml.readNext();
            if (token == QXmlStreamReader::StartElement && xml.name() == QLatin1String("bookmark")) {
                url = QUrl(xml.attributes().value(QLatin1String("href")).toString());
                when = QDateTime();
                for (const QLatin1String date : {QLatin1String("visited"), QLatin1String("modified")}) {
                    if (!when.isValid() || when.toMSecsSinceEpoch() > until) {
                        when = QDateTime::fromString(xml.attributes().value(date).toString(), Qt::ISODate);
                    }
                }
                continue;
            }
            if (token == QXmlStreamReader::StartElement && xml.name() == QLatin1String("private")) {
                url.clear(); // (the application that opened it asked that others do not show it)
                continue;
            }
            // (at its end: whether it is private is said inside it)
            if (token != QXmlStreamReader::EndElement || xml.name() != QLatin1String("bookmark")) {
                continue;
            }
            if (!url.isLocalFile() || !when.isValid() || when.toMSecsSinceEpoch() < since) {
                continue;
            }
            const QFileInfo info(url.toLocalFile());
            if (left.has(info) || !info.exists() || info.fileName().startsWith(QLatin1Char('.'))) {
                continue;
            }
            Event event;
            event.path = info.absoluteFilePath();
            event.folder = info.isDir();
            event.kind = Opened;
            event.when = when.toMSecsSinceEpoch();
            add(event);
        }
    }

    // the ng-fsevents service, where it runs: the latest that happened to each file of the home, anywhere in it,
    // and which program did it. (path, when, kinds, program, application, count); kinds: 1 created, 2 modified,
    // 4 renamed or moved to where it is, 8 a folder, 16 a folder standing for many files changed at once
    void service()
    {
        QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.ng.FsEvents1"), QStringLiteral("/org/ng/FsEvents1"), QStringLiteral("org.ng.FsEvents1"),
                                                           QStringLiteral("Events"));
        call << qlonglong(since) << uint(2000);
        const QDBusMessage reply = QDBusConnection::systemBus().call(call, QDBus::Block, 800);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
            return; // (not installed, or not running: the list is made without it)
        }
        const QDBusArgument list = reply.arguments().constFirst().value<QDBusArgument>();
        // (the last field was a count in the service's first version, and is the operation now)
        const bool withOperations = reply.signature() == QLatin1String("a(sxusst)");
        if (list.currentType() != QDBusArgument::ArrayType || (!withOperations && reply.signature() != QLatin1String("a(sxussu)"))) {
            return;
        }
        serviceAnswered = true;
        const Applications &applications = desktopApplications();
        list.beginArray();
        while (!list.atEnd()) {
            QString path, program, application;
            qlonglong when = 0;
            uint kinds = 0, count = 0;
            qulonglong operation = 0;
            list.beginStructure();
            list >> path >> when >> kinds >> program >> application;
            if (withOperations) {
                list >> operation;
            } else {
                list >> count;
            }
            list.endStructure();
            const QFileInfo info(path);
            // (a folder standing for many files: the service's first version says it so, and that line is kept;
            // the later ones give the operations apart, below)
            if (!info.exists() || ((kinds & 16) && withOperations)) {
                continue;
            }
            const Application app = applications.find(application, program);
            Event event;
            event.path = info.absoluteFilePath();
            event.when = when;
            event.folder = info.isDir();
            // (it goes by the folder something is in: a folder left out, made in one that is not, is told by it)
            if (event.folder && left.has(info) && !left.has(QFileInfo(info.absolutePath()))) {
                continue;
            }
            event.by = app.name;
            event.operation = operation;
            event.automatic = kinds & 32;
            if (event.automatic && event.by.isEmpty()) {
                event.by = app.tool; // (what works on its own is named, application or not: "onedrive")
            }
            if (kinds & 16) {
                event.kind = ManyChanged;
                event.count = int(count);
                event.detail = QString::number(count);
                if (event.by.isEmpty()) {
                    event.by = app.tool;
                }
            } else if (kinds & 1) {
                // a new file made by a browser is a download (where from, when the browser wrote it on the file)
                event.kind = app.browser && !event.folder ? Downloaded : Created;
                if (event.kind == Downloaded) {
                    QString host = QUrl(attribute(event.path, "user.xdg.origin.url")).host();
                    event.detail = host.startsWith(QLatin1String("www.")) ? host.mid(4) : host;
                }
            } else if (kinds & 4) {
                event.kind = Added;
            } else {
                event.kind = Modified;
            }
            add(event);
        }
        list.endArray();
        if (!withOperations) {
            return;
        }
        // the things done in one go: (id, folder, first, last, how many files, kinds, program, application)
        QDBusMessage ask = QDBusMessage::createMethodCall(QStringLiteral("org.ng.FsEvents1"), QStringLiteral("/org/ng/FsEvents1"), QStringLiteral("org.ng.FsEvents1"),
                                                          QStringLiteral("Operations"));
        ask << qlonglong(since) << uint(2) << uint(2000);
        const QDBusMessage answer = QDBusConnection::systemBus().call(ask, QDBus::Block, 800);
        if (answer.type() != QDBusMessage::ReplyMessage || answer.signature() != QLatin1String("a(tsxxuuss)")) {
            return;
        }
        const QDBusArgument all = answer.arguments().constFirst().value<QDBusArgument>();
        all.beginArray();
        while (!all.atEnd()) {
            qulonglong id = 0;
            qlonglong first = 0, last = 0;
            uint count = 0, kinds = 0;
            QString folder, program, application;
            all.beginStructure();
            all >> id >> folder >> first >> last >> count >> kinds >> program >> application;
            all.endStructure();
            const Application app = applications.find(application, program);
            operations.insert(id, {folder, first, last, int(count), kinds, app.name.isEmpty() ? app.tool : app.name, app.tool});
        }
        all.endArray();
    }

    // what programs wrote down themselves: time, kind, path, detail, source
    void journal()
    {
        QFile file(journalPath());
        ownerOnly(file); // (here too: it may be long before something is written again)
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            QStringList f = line.split(QLatin1Char('\t'));
            if (f.size() < 3) {
                continue;
            }
            const bool escaped = f.value(6) == QLatin1String("e"); // (older lines were written as they were: read as they are)
            for (QString &field : f) { // (what note() wrote in place of tabs, new lines and backslashes)
                if (!escaped || !field.contains(QLatin1Char('\\'))) {
                    continue;
                }
                QString plainText;
                plainText.reserve(field.size());
                for (int i = 0; i < field.size(); ++i) {
                    if (field.at(i) == QLatin1Char('\\') && i + 1 < field.size()) {
                        const QChar next = field.at(++i);
                        plainText += next == QLatin1Char('t') ? QLatin1Char('\t') : next == QLatin1Char('n') ? QLatin1Char('\n') : next;
                    } else {
                        plainText += field.at(i);
                    }
                }
                field = plainText;
            }
            const QFileInfo info(f.at(2));
            const int kind = f.at(1).toInt();
            if (left.has(info) || !info.exists() || kind < Created || kind > ManyChanged) {
                continue;
            }
            Event event;
            event.when = f.at(0).toLongLong();
            event.kind = Kind(kind);
            event.path = info.absoluteFilePath();
            event.folder = info.isDir();
            if (event.kind == Opened && !showOpened) {
                continue;
            }
            event.detail = f.value(3);
            event.source = f.value(4);
            event.by = f.value(5);
            add(event);
        }
    }
};
}

QString applicationOf(qint64 pid)
{
    // the program: the first argument the process was started with, without its folder
    QString program;
    QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (cmdline.open(QIODevice::ReadOnly)) {
        QByteArray first = cmdline.read(4096);
        first.truncate(qMax<qsizetype>(0, first.indexOf('\0')));
        program = QFile::decodeName(first).section(QLatin1Char(' '), 0, 0).section(QLatin1Char('/'), -1);
    }
    // the application: from the name of its systemd scope or service (app-org.kde.kate-1a2b.scope,
    // app-org.kde.kate@1a2b.service, app-flatpak-org.gimp.GIMP-123.scope, snap.firefox.firefox-<uuid>.scope)
    QString id;
    QFile cgroup(QStringLiteral("/proc/%1/cgroup").arg(pid));
    if (cgroup.open(QIODevice::ReadOnly)) {
        const QString unit = QString::fromUtf8(cgroup.read(4096)).trimmed().section(QLatin1Char('/'), -1);
        static const QRegularExpression app(QStringLiteral("^app-(?:flatpak-|gnome-)?(.+?)(?:-[0-9a-f]+|@[^.]*)?\\.(?:scope|service)$"));
        static const QRegularExpression snap(QStringLiteral("^snap\\.([^.]+)\\."));
        if (const auto match = app.match(unit); match.hasMatch()) {
            id = match.captured(1);
        } else if (const auto snapMatch = snap.match(unit); snapMatch.hasMatch()) {
            id = snapMatch.captured(1);
        }
    }
    return desktopApplications().find(id, program).name;
}

static void collect(Collector &collector, int days, bool withOpened = false)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    collector.since = now - qint64(days) * 86400000;
    collector.until = now + 60000;
    // (the home itself first: its own files and new folders, not what is in them)
    std::vector<Collector::Walk> walks(1);
    walks.front().own.push_back({QDir::homePath(), 1, nullptr});
    QStringList roots;
    for (const QStandardPaths::StandardLocation place : {QStandardPaths::DownloadLocation, QStandardPaths::DesktopLocation, QStandardPaths::DocumentsLocation,
                                                         QStandardPaths::PicturesLocation, QStandardPaths::MoviesLocation, QStandardPaths::MusicLocation}) {
        const QString folder = QStandardPaths::writableLocation(place);
        if (!folder.isEmpty() && QDir(folder).exists() && folder != QDir::homePath()) {
            const QString root = QDir(folder).absolutePath();
            if (!roots.contains(root)) {
                roots.append(root);
                walks.emplace_back();
                walks.back().own.push_back({root, 2, nullptr});
            }
        }
    }
    collector.scan(std::move(walks), 20000); // (entries looked at: a list for a dialog must come at once)
    collector.service();
    // (what was only opened is left out unless asked for: the list is about what was made and what changed, and
    // every picture looked at would be a line. ~/.config/ng-recent/list.conf, ShowOpened=true)
    collector.showOpened = withOpened || QSettings(QStringLiteral("ng-recent"), QStringLiteral("list")).value(QStringLiteral("ShowOpened"), false).toBool();
    if (collector.showOpened) {
        collector.opened();
    }
    collector.journal();
}

static void latestFirst(QList<Event> &list)
{
    std::sort(list.begin(), list.end(), [](const Event &a, const Event &b) {
        return a.when > b.when;
    });
}

QList<Event> events(int days, int limit)
{
    Collector collector;
    collect(collector, days);
    QList<Event> all = collector.newest.values();
    latestFirst(all);
    return all.mid(0, limit);
}

Listing listing(int days, int limit, int groupFrom, bool withOpened)
{
    Collector collector;
    collect(collector, days, withOpened);
    if (!collector.serviceAnswered && !qEnvironmentVariableIsSet("NG_RECENT_NO_GUESS")) {
        collector.guessOperations(groupFrom);
    }
    Listing result;
    // the operations worth one line: of several files
    QHash<quint64, Operation> grouped;
    for (auto it = collector.operations.cbegin(); it != collector.operations.cend(); ++it) {
        if (it->count >= groupFrom && QFileInfo(it->folder).isDir()) {
            grouped.insert(it.key(), *it);
        }
    }
    // the operations the user asked not to see again (a view's "Hide this operation"): ~/.config/ng-recent/list.conf
    QSet<quint64> hidden;
    const QStringList hiddenIds = QSettings(QStringLiteral("ng-recent"), QStringLiteral("list")).value(QStringLiteral("HiddenOperations")).toStringList();
    for (const QString &id : hiddenIds) {
        hidden.insert(id.toULongLong());
    }
    for (const Event &event : std::as_const(collector.newest)) {
        quint64 operation = grouped.contains(event.operation) ? event.operation : 0;
        if (operation == 0 && event.operation == 0 && (event.kind == Created || event.kind == Modified || event.kind == Added)) {
            // known from the dates only (the service keeps the first files of a long operation, or was not asked
            // about this one): part of an operation when it lies in its folder and changed while it went on
            for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
                // (thousands of files by thousands of operations: the moment first, which leaves few, and no text made to compare)
                if (event.when < it->first - 2000 || event.when > it->last + 2000) {
                    continue;
                }
                const QString &folder = it->folder;
                if (event.path.startsWith(folder) && (event.path.size() == folder.size() || event.path.at(folder.size()) == QLatin1Char('/'))) {
                    operation = it.key();
                    break;
                }
            }
        }
        if (operation != 0) {
            result.members[operation].append(event);
        } else {
            result.top.append(event);
        }
    }
    for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
        if (!result.members.contains(it.key())) {
            continue; // (every file of it was changed again since, or is gone: nothing to open it on)
        }
        if (hidden.contains(it.key())) {
            result.members.remove(it.key()); // (with its files)
            continue;
        }
        // One line when the files belong together: all in one folder, or in a folder the operation itself made
        // (an archive unpacked, a folder copied), or so many that nothing else can be meant (a synchronisation).
        // A few files changed at the same time in different folders have only the moment in common: they stay
        // lines of their own
        const QList<Event> members = result.members.value(it.key());
        QSet<QString> folders;
        bool madeTheFolder = false;
        for (const Event &member : members) {
            if (member.folder) {
                madeTheFolder |= member.path == it->folder && member.kind == Created;
            } else {
                folders.insert(member.path.left(member.path.lastIndexOf(QLatin1Char('/'))));
            }
        }
        // (what works on its own is one line from the start: nobody did those files one by one)
        if (folders.size() > 1 && !madeTheFolder && it->count < 20 && !(it->kinds & 32)) {
            result.top += result.members.take(it.key());
            continue;
        }
        Event group;
        group.kind = ManyChanged;
        group.path = it->folder;
        group.folder = true;
        group.when = it->last;
        group.operation = it.key();
        group.count = it->count;
        if (it.key() >> 63) {
            // (a guessed operation: what lies in its folder and changed meanwhile came in too, a subfolder's files
            // among them: the number is of the files behind the line)
            group.count = int(std::count_if(members.cbegin(), members.cend(), [](const Event &member) {
                return !member.folder;
            }));
        }
        group.made = (it->kinds & 1) ? 1 : (it->kinds & 4) ? 2 : 0;
        group.by = it->by;
        group.automatic = it->kinds & 32;
        group.detail = QString::number(it->count);
        result.top.append(group);
        latestFirst(result.members[it.key()]);
    }
    // at most that many of what the user did and as many of what was done on its own: the two are lists apart,
    // and a busy synchronisation is not to push everything else out
    latestFirst(result.top);
    QList<Event> kept;
    int byHand = 0, onItsOwn = 0;
    for (const Event &event : std::as_const(result.top)) {
        int &count = event.automatic ? onItsOwn : byHand;
        if (count < limit) {
            ++count;
            kept.append(event);
        }
    }
    result.top = kept;
    return result;
}

QString describe(const Event &event)
{
    const QString from = event.source.isEmpty() ? QString() : QFileInfo(event.source).fileName();
    // (done on its own: "by" the program, and said so; done by hand: "with" the application)
    const QString with = event.by.isEmpty() ? (event.automatic ? tr2(", automatic", ", automatico") : QString())
        : event.automatic                   ? tr2(", automatic (%1)", ", automatico (%1)").arg(event.by)
                                            : tr2(" with %1", " con %1").arg(event.by);
    switch (event.kind) {
    case Created:
        if (!event.automatic && !event.by.isEmpty()) {
            return event.folder ? tr2("New folder, made with %1", "Nuova cartella, creata con %1").arg(event.by)
                                : tr2c("a file", "New, made with %1", "Nuovo, creato con %1").arg(event.by);
        }
        return (event.folder ? tr2("New folder", "Nuova cartella") : tr2c("a file", "New", "Nuovo")) + with;
    case Added:
        return (from.isEmpty() ? tr2("Added", "Aggiunto") : tr2("Added, from %1", "Aggiunto, da %1").arg(from)) + with;
    case Modified:
        return tr2("Modified", "Modificato") + with;
    case Downloaded:
        return (event.detail.isEmpty() ? tr2("Downloaded", "Scaricato") : tr2("Downloaded from %1", "Scaricato da %1").arg(event.detail)) + with;
    case Made:
        return (event.detail.isEmpty() ? tr2("Made", "Prodotto") : event.detail) + (from.isEmpty() ? QString() : tr2(", from %1", ", da %1").arg(from));
    case Opened:
        return tr2("Opened", "Aperto");
    case ManyChanged: {
        const int count = event.count > 0 ? event.count : event.detail.toInt();
        const QString files = event.made == 1 ? tr2n(count, "%1 new file", "%1 new files", "%1 nuovo file", "%1 nuovi file")
            : event.made == 2                 ? tr2n(count, "%1 file added", "%1 files added", "%1 file aggiunto", "%1 file aggiunti")
                                              : tr2n(count, "%1 file changed", "%1 files changed", "%1 file modificato", "%1 file modificati");
        return files.arg(QLocale().toString(count)) + with;
    }
    }
    return QString();
}
}
