#include "coreclient.h"
#include "rmanki_core.h"
#include "timing.h"
#include <QElapsedTimer>
#include <cstring>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QMetaObject>
#include <QSet>
#include <QJsonArray>
#include <QRegularExpression>
#include <QFile>
#include <QJsonArray>

static QJsonObject callJson(char *raw)
{
    QJsonObject o = QJsonDocument::fromJson(QByteArray(raw)).object();
    rmanki_free(raw);
    return o;
}

static QString envOr(const char *k, const char *def)
{
    const QByteArray v = qgetenv(k);
    return v.isEmpty() ? QString::fromUtf8(def) : QString::fromUtf8(v);
}

CoreClient::CoreClient(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(1); // serializes core calls, keeps them off the UI thread
    m_syncPool.setMaxThreadCount(1);
    m_pollTimer.setInterval(600);
    connect(&m_pollTimer, &QTimer::timeout, this, &CoreClient::pollProgress);
    m_dataDir = envOr("RMANKI_DATA", "/home/root/.local/share/rmanki");
    m_importDir = envOr("RMANKI_IMPORT_DIR", "/home/root/anki-import");
    loadConfig(); loadUi();
    m_autoSync = syncOnOpen && loggedIn(); // only when an account exists
    setState(QStringLiteral("DECKS")); // shell (header + empty list "Loading decks...") at once; nothing waits for the tree
    const QString dir = m_dataDir;
    work([dir] { QElapsedTimer t; t.start(); auto r = callJson(rmanki_open(dir.toUtf8().constData())); TLOG("core open: %lld ms", (long long)t.elapsed()); return r; },
         [this](const QJsonObject &r) {
             if (r.contains("error")) { setError(r["error"].toString()); return; }
             m_open = true; requestTree();
         });
}

bool CoreClient::busyNotice()
{
    if (!m_busy) return false;
    if (QDateTime::currentMSecsSinceEpoch() - m_busySince > 400) notice(QStringLiteral("Working..."));
    return true;
}

void CoreClient::work(std::function<QJsonObject()> job, std::function<void(const QJsonObject &)> done)
{
    m_busy = true; m_busySince = QDateTime::currentMSecsSinceEpoch();
    m_pool.start([this, job, done] {
        QJsonObject r = job();
        QMetaObject::invokeMethod(this, [this, r, done] { m_busy = false; done(r); }, Qt::QueuedConnection);
    });
}

void CoreClient::closeSync()
{
    if (m_syncing) rmanki_free(rmanki_sync_abort());
    m_syncPool.waitForDone();
    m_pool.waitForDone();
    if (m_open && syncOnClose && loggedIn() && !m_syncing) { // blocking by design: the app is closing; only when something changed locally
        const QJsonObject st = callJson(rmanki_sync_status());
        if (st["pending_changes"].toInt() > 0) {
            const QJsonObject r = callJson(rmanki_sync(authJson().toUtf8().constData()));
            fprintf(stderr, "sync-on-close: %s\n", r.contains("error") ? qPrintable(r["error"].toString()) : r["ok"].toBool() ? "ok" : "needs full sync (skipped)");
        } else fprintf(stderr, "sync-on-close: nothing pending\n");
    }
    if (m_open) { m_open = false; rmanki_free(rmanki_close()); }
}

void CoreClient::setState(const QString &s, const QString &status)
{
    if (!status.isEmpty()) { m_status = status; emit statusMessageChanged(); }
    m_state = s; emit currentStateChanged();
}

void CoreClient::setError(const QString &e)
{
    m_error = e; emit errorMessageChanged();
    setState(QStringLiteral("ERROR"));
}

// Back to the list. Instant; the tree is refetched in the background only if a mutation, a sync or the date changed it.
void CoreClient::showDecks()
{
    setState(QStringLiteral("DECKS"));
    if (m_open && (!m_decksLoaded || m_dirty || m_loadedDay != QDate::currentDate())) requestTree();
}

// Forced refresh. The old rows stay on screen (counts update in place, no blank "Loading" screen).
void CoreClient::loadDecks()
{
    m_dirty = true;
    showDecks();
}

void CoreClient::requestTree()
{
    if (m_treeInflight) { m_treeAgain = true; return; }
    m_treeInflight = true; m_dirty = false;
    // background job on the core thread: serialised with other core calls but never marks the client busy, so taps keep working
    m_pool.start([this] {
        QElapsedTimer q; q.start(); char *raw = rmanki_deck_tree(); TLOG("core deck_tree: %lld ms, %d bytes", (long long)q.elapsed(), (int)strlen(raw));
        QJsonObject t = callJson(raw); t["sync"] = callJson(rmanki_sync_status()); TLOG("tree+status+parse: %lld ms", (long long)q.elapsed());
        QMetaObject::invokeMethod(this, [this, t] { applyTree(t); }, Qt::QueuedConnection);
    });
}

void CoreClient::applyTree(const QJsonObject &t)
{
    m_treeInflight = false;
    QElapsedTimer bt; bt.start();
    if (t.contains("error")) { if (m_state == "DECKS") setError(t["error"].toString()); return; }
    { const QJsonObject sy = t["sync"].toObject(); lastSync = sy["last_sync"].isNull() ? 0 : qint64(sy["last_sync"].toDouble()); pendingChanges = sy["pending_changes"].toInt(); }
    m_decks.clear();
    m_studied = t["studied_today"].toInt();
    std::function<void(const QJsonArray &, int)> walk = [&](const QJsonArray &kids, int indent) {
        for (const auto &v : kids) {
            const QJsonObject n = v.toObject();
            const QJsonArray ch = n["children"].toArray();
            if (indent == 0 && n["name"].toString() == "Default" && n["total_with_children"].toInt(n["total"].toInt()) == 0 && ch.isEmpty())
                continue; // like Anki: hide the empty built-in deck
            m_decks.append({n["name"].toString(), n["full_name"].toString(), n["id"].toVariant().toLongLong(), n["new"].toInt(),
                            n["learn"].toInt(), n["review"].toInt(), indent, !ch.isEmpty(),
                            n["filtered"].toBool(), n["total_with_children"].toInt(n["total"].toInt()),
                            n["progress"].toDouble(), n["cards_total"].toInt()});
            walk(ch, indent + 1);
        }
    };
    walk(t["children"].toArray(), 0);
    if (!m_decksLoaded && !m_hadCollapsedKey && m_decks.size() > 300) { // large collection, first run: start with every parent collapsed
        for (const Deck &d : m_decks) if (d.hasChildren) m_collapsed.insert(d.fullName);
        saveUi();
    }
    m_decksLoaded = true; m_loadedDay = QDate::currentDate();
    rebuildVisible();
    TLOG("applyTree: %d decks, %d visible rows: %lld ms", (int)m_decks.size(), (int)m_vis.size(), (long long)bt.elapsed());
    if (m_state == "DECKS") emit deckDataChanged();
    if (m_autoSync) { m_autoSync = false; if (loggedIn()) startSync(); }
    if (m_treeAgain) { m_treeAgain = false; requestTree(); }
}

// One pass: a collapsed deck hides every following row that is deeper than it.
void CoreClient::rebuildVisible()
{
    m_vis.clear(); m_anyKids = false;
    int hide = -1;
    for (int i = 0; i < m_decks.size(); ++i) {
        const Deck &d = m_decks[i];
        m_anyKids |= d.hasChildren;
        if (hide >= 0 && d.indent > hide) continue;
        hide = -1; m_vis.append(i);
        if (d.hasChildren && m_collapsed.contains(d.fullName)) hide = d.indent;
    }
}

void CoreClient::toggleDeck(int i)
{
    if (i < 0 || i >= m_decks.size() || !m_decks[i].hasChildren) return;
    if (!m_collapsed.remove(m_decks[i].fullName)) m_collapsed.insert(m_decks[i].fullName);
    saveUi(); rebuildVisible(); emit deckDataChanged();
}

void CoreClient::setCardHtml(const QJsonObject &c)
{
    m_flag = c["flag"].toInt(); m_susp = c["suspended"].toBool(); m_bury = c["buried"].toBool(); m_leech = c["leech"].toBool();
    m_hasTyped = c["typed_answer"].isString(); m_typedExpected = c["typed_answer"].toString(); m_typed.clear(); m_typedDone = false;
    m_css = c["css"].toString();
    m_tags.clear(); for (const auto &t : c["tags"].toArray()) m_tags << t.toString();
    if (m_hasTyped) // Anki's reviewer styles for the diff; B/W mode uses underline/strike instead of colours
        m_css += m_color ? QStringLiteral("code#typeans{font-size:70%} .typeGood{background:#afa} .typeBad{background:#faa} .typeMissed{background:#ddd}")
                         : QStringLiteral("code#typeans{font-size:70%} .typeGood{text-decoration:underline} .typeBad{text-decoration:line-through;font-weight:bold} .typeMissed{border:2px solid #000}");
    emit currentCssChanged();
    m_front = c["question_html"].toString(); emit currentFrontChanged();
    // answer_html = question + <hr id=answer> + back
    const QString a = c["answer_html"].toString();
    static const QRegularExpression re("<hr[^>]+id\\s*=\\s*[\"']?answer[\"']?[^>]*>", QRegularExpression::CaseInsensitiveOption);
    const auto mt = re.match(a);
    m_back = mt.hasMatch() ? a.mid(mt.capturedEnd()) : a; emit currentBackChanged();
}

void CoreClient::showCard(const QJsonObject &c)
{
    const QJsonObject k = c["counts"].toObject();
    m_remaining = k["new"].toInt() + k["learn"].toInt() + k["review"].toInt();
    emit currentRemainingChanged();
    if (c["done"].toBool()) { setState(QStringLiteral("DONE")); return; }
    m_cardId = c["card_id"].toVariant().toLongLong();
    setCardHtml(c);
    m_labels.clear();
    for (const auto &b : c["buttons"].toArray()) m_labels << b.toString();
    emit currentButtonLabelsChanged();
    m_shownAt = QDateTime::currentMSecsSinceEpoch();
    applyCanUndo(c);
    setState(QStringLiteral("STUDY"));
}

// Undo arrow follows rmanki_undo_status, but only for operations made on this study screen (m_ops): an earlier rename must not show it.
void CoreClient::applyCanUndo(const QJsonObject &c) { m_canUndo = c["can_undo"].toBool() && m_ops > 0; }

static QJsonObject withUndo(QJsonObject r)
{
    if (!r.contains("error")) r["can_undo"] = callJson(rmanki_undo_status())["can_undo"];
    return r;
}

void CoreClient::refreshStudy()
{
    const qint64 id = m_deckId; const int inc = m_includeChildren;
    work([id, inc] { return withUndo(callJson(rmanki_next_card_ex(id, inc))); }, [this](const QJsonObject &c) {
        if (c.contains("error")) { setError(c["error"].toString()); return; }
        showCard(c);
    });
}

void CoreClient::startStudy(int i, bool children)
{
    if (busyNotice() || i < 0 || i >= m_decks.size()) return;
    m_deckId = m_decks[i].id;
    m_deckName = m_decks[i].fullName; emit currentDeckNameChanged();
    m_includeChildren = children; m_canUndo = false; m_ops = 0;
    m_reviewed = 0; emit cardsReviewedChanged();
    setState(QStringLiteral("LOADING"), QStringLiteral("Loading cards..."));
    const qint64 id = m_deckId; const int inc = children;
    work([id, inc] { return callJson(rmanki_next_card_ex(id, inc)); }, [this](const QJsonObject &c) {
        if (c.contains("error")) { setError(c["error"].toString()); return; }
        const QJsonObject k = c["counts"].toObject();
        m_total = k["new"].toInt() + k["learn"].toInt() + k["review"].toInt(); emit currentTotalChanged();
        showCard(c);
    });
}

void CoreClient::answerCard(int button)
{
    if (m_busy || m_state != QStringLiteral("STUDY")) return;
    const qint64 cid = m_cardId, did = m_deckId; const int inc = m_includeChildren;
    const quint32 ms = (quint32)qBound<qint64>(0, QDateTime::currentMSecsSinceEpoch() - m_shownAt, qint64(600000));
    work([=] {
        QJsonObject r = callJson(rmanki_answer(cid, button, ms));
        return r.contains("error") ? r : withUndo(callJson(rmanki_next_card_ex(did, inc)));
    }, [this](const QJsonObject &c) {
        if (c.contains("error")) { setError(c["error"].toString()); return; }
        m_reviewed++; m_ops++; markDirty(); emit cardsReviewedChanged();
        showCard(c);
    });
}

void CoreClient::showImport()
{
    m_importNames = QDir(m_importDir).entryList({"*.apkg", "*.colpkg"}, QDir::Files, QDir::Name);
    m_importConfirm = -1;
    emit importFilesChanged();
    setState(QStringLiteral("IMPORT"));
}

void CoreClient::importFile(int i)
{
    if (busyNotice() || m_syncing || i < 0 || i >= m_importNames.size()) return;
    if (m_importNames[i].endsWith(".colpkg", Qt::CaseInsensitive) && m_importConfirm != i) {
        m_importConfirm = i; emit importFilesChanged(); // a .colpkg replaces everything: ask for a second tap
        return;
    }
    const QString path = QDir(m_importDir).filePath(m_importNames[i]);
    setState(QStringLiteral("LOADING"), QStringLiteral("Importing ") + m_importNames[i] + QStringLiteral("..."));
    m_pollTimer.start();
    work([path] { return callJson(rmanki_import(path.toUtf8().constData())); }, [this](const QJsonObject &r) {
        m_pollTimer.stop();
        if (r.contains("error")) { setError(r["error"].toString()); return; }
        loadDecks();
    });
}

// ---- progress, config, sync ----

static QString clean(QString s) { return s.remove(QRegularExpression("[\\x{2066}-\\x{2069}]")); }

void CoreClient::pollProgress()
{
    const QJsonObject p = callJson(rmanki_sync_progress()); // returns immediately, never waits on a running call
    const QString k = p["kind"].toString();
    QString t;
    if (k == "import") t = p["text"].toString();
    else if (k == "sync") t = p["stage"].toString() + "\n" + p["added"].toString() + "  " + p["removed"].toString();
    else if (k == "media") t = QStringLiteral("Media\n") + p["checked"].toString() + "\n" + p["added"].toString() + "  " + p["removed"].toString();
    else if (k == "full") t = QStringLiteral("Transferring collection: %1 of %2 KB").arg(p["transferred"].toInt() / 1024).arg(p["total"].toInt() / 1024);
    t = clean(t);
    if (t.isEmpty()) return;
    if (m_state == "SYNC" && m_syncMode == "running") { m_syncText = t; emit syncChanged(); }
    else if (m_state == "LOADING") { m_status = clean(m_status.section('\n', 0, 0)) + "\n" + t; emit statusMessageChanged(); }
}

void CoreClient::loadConfig()
{
    QFile f(QDir(m_dataDir).filePath("sync.json"));
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_hkey = o["hkey"].toString(); m_user = o["user"].toString(); m_endpoint = o["endpoint"].toString();
    m_fields[2] = m_endpoint;
}

void CoreClient::saveConfig()
{ // only the auth key (never the password); file is 0600 before any content is written
    QDir().mkpath(m_dataDir);
    QFile f(QDir(m_dataDir).filePath("sync.json"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    f.write(QJsonDocument(QJsonObject{{"hkey", m_hkey}, {"user", m_user}, {"endpoint", m_endpoint}}).toJson());
}

QString CoreClient::authJson() const
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"hkey", m_hkey}, {"endpoint", m_endpoint}}).toJson(QJsonDocument::Compact));
}

void CoreClient::showAccount()
{
    if (busyNotice() || m_syncing) return;
    m_focus = loggedIn() ? 2 : 0;
    if (!loggedIn()) m_fields[2] = m_endpoint;
    emit settingsChanged();
    setState(QStringLiteral("ACCOUNT"));
}

void CoreClient::fillCards(const QJsonObject &r)
{
    m_cards.clear();
    for (const auto &v : r["cards"].toArray()) {
        const QJsonObject o = v.toObject();
        m_cards.append(QVariantMap{{"id", o["card_id"].toVariant()}, {"text", o["text"].toString()}, {"flag", o["flag"].toInt()},
                                   {"suspended", o["suspended"].toBool()}, {"buried", o["buried"].toBool()}, {"leech", o["leech"].toBool()}});
    }
    m_cardsTotal = r["total"].toInt(m_cards.size());
}

void CoreClient::typeText(const QString &s) { if (QString *f = cur()) { *f += s; emit settingsChanged(); } }
void CoreClient::backspace() { if (QString *f = cur()) { f->chop(1); emit settingsChanged(); } }

void CoreClient::logout()
{
    m_hkey.clear(); m_user.clear(); m_fields[0].clear(); m_fields[1].clear();
    saveConfig(); emit settingsChanged();
}

void CoreClient::runSync(std::function<QJsonObject()> job)
{
    m_syncing = true; m_syncMode = "running"; m_syncText = QStringLiteral("Working..."); emit syncChanged();
    setState(QStringLiteral("SYNC"));
    m_pollTimer.start();
    m_syncPool.start([this, job] {
        QJsonObject r = job();
        QMetaObject::invokeMethod(this, [this, r] { onSyncDone(r); }, Qt::QueuedConnection);
    });
}

void CoreClient::login()
{
    if (m_syncing || loggedIn() || m_fields[0].isEmpty() || m_fields[1].isEmpty()) return;
    const QString u = m_fields[0], p = m_fields[1], e = m_fields[2].trimmed();
    m_fields[1].clear(); emit settingsChanged(); // password is only kept in the worker's copy for the request
    runSync([u, p, e] {
        QJsonObject r = callJson(rmanki_sync_login(u.toUtf8().constData(), p.toUtf8().constData(), e.toUtf8().constData()));
        if (!r.contains("error")) { r["user"] = u; r["login"] = true; }
        return r;
    });
}

void CoreClient::startSync()
{
    if (busyNotice() || m_syncing || !m_open) return;
    if (!loggedIn()) { showAccount(); return; }
    const QByteArray a = authJson().toUtf8();
    runSync([a] { return callJson(rmanki_sync(a.constData())); });
}

void CoreClient::syncFull(bool upload)
{
    if (m_syncing) return;
    const QByteArray a = authJson().toUtf8();
    runSync([a, upload] { return callJson(rmanki_sync_full(a.constData(), upload ? 1 : 0)); });
}

void CoreClient::abortSync() { m_syncText = QStringLiteral("Aborting..."); emit syncChanged(); rmanki_free(rmanki_sync_abort()); }

void CoreClient::onSyncDone(const QJsonObject &r)
{
    m_pollTimer.stop(); m_syncing = false; markDirty(); // a sync may have replaced the collection
    m_canUpload = m_canDownload = false;
    if (r.contains("error")) {
        const QString e = r["error"].toString();
        m_syncMode = "failed";
        if (e.contains("nterrupt", Qt::CaseInsensitive)) { // Abort: straight back to a usable deck list
            m_syncMode = "done"; emit syncChanged(); showDecks(); notice(QStringLiteral("Sync cancelled")); return;
        }
        m_syncText = clean(e);
    } else if (r["login"].toBool()) {
        m_hkey = r["hkey"].toString(); m_endpoint = r["endpoint"].toString(); m_user = r["user"].toString();
        saveConfig(); emit settingsChanged();
        m_syncMode = "done"; m_syncText = QStringLiteral("Logged in as ") + m_user;
    } else if (!r["ok"].toBool()) {
        const QString q = r["required"].toString(); // full_upload | full_choice: nothing was changed yet
        m_canUpload = true; m_canDownload = q == "full_choice";
        m_syncMode = "choice";
        m_syncText = q == "full_upload" ? QStringLiteral("The server has no collection.\nUpload this device's collection to it?")
                                        : QStringLiteral("This device and the server have diverged.\nChoose which side to keep.");
    } else {
        const QString ne = r["new_endpoint"].toString();
        if (!ne.isEmpty() && ne != m_endpoint) { m_endpoint = ne; saveConfig(); }
        const QJsonObject m = r["media"].toObject();
        m_syncMode = "done";
        m_syncText = QStringLiteral("Sync complete.") + (r["server_message"].toString().isEmpty() ? QString() : "\n" + r["server_message"].toString())
                     + "\n" + clean(m["added"].toString());
    }
    emit syncChanged();
}

// ---- WP9: settings, undo, card list, preview, filtered decks ----

void CoreClient::loadUi()
{
    QFile f(QDir(m_dataDir).filePath("ui.json"));
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_color = o["color"].toBool(true); m_hadCollapsedKey = o.contains("collapsed");
    for (const auto &v : o["collapsed"].toArray()) m_collapsed.insert(v.toString());
    syncOnOpen = o["syncOpen"].toBool(); syncOnClose = o["syncClose"].toBool(); penReveal = o["penReveal"].toBool();
    swipeGrade = o["swipe"].toBool(); tapZones = o["tapZones"].toBool();
    simplifyCards = o["simplify"].toBool(true); refreshEvery = qBound(0, o["refreshEvery"].toInt(10), 100);
}

void CoreClient::saveUi()
{
    QDir().mkpath(m_dataDir);
    QFile f(QDir(m_dataDir).filePath("ui.json"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    QJsonArray a; for (const QString &s : m_collapsed) a.append(s);
    f.write(QJsonDocument(QJsonObject{{"color", m_color}, {"collapsed", a}, {"syncOpen", syncOnOpen}, {"syncClose", syncOnClose},
                                      {"penReveal", penReveal}, {"swipe", swipeGrade}, {"tapZones", tapZones},
                                      {"simplify", simplifyCards}, {"refreshEvery", refreshEvery}}).toJson());
}

void CoreClient::showSettings()
{
    if (busyNotice() || m_syncing) return;
    m_schedDeck = m_deckId ? m_deckId : (m_decks.isEmpty() ? 0 : m_decks[0].id);
    setState(QStringLiteral("SETTINGS"));
    const qint64 id = m_schedDeck;
    work([id] { QJsonObject r = callJson(rmanki_sched_get(id)); r["bk"] = callJson(rmanki_backup_list()); r["sy"] = callJson(rmanki_sync_status()); return r; }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        backupKeep = r["bk"].toObject()["keep"].toInt(5);
        { const QJsonObject sy = r["sy"].toObject(); lastSync = sy["last_sync"].isNull() ? 0 : qint64(sy["last_sync"].toDouble()); pendingChanges = sy["pending_changes"].toInt(); }
        m_fsrs = r["fsrs"].toBool(); m_retention = r["desired_retention"].toDouble(0.9); emit settingsChanged();
    });
}

void CoreClient::toggleFsrs()
{
    if (busyNotice()) return;
    const qint64 id = m_schedDeck; const int on = !m_fsrs;
    work([id, on] { return callJson(rmanki_sched_set(id, on, 0)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        m_fsrs = r["fsrs"].toBool(); m_retention = r["desired_retention"].toDouble(m_retention); emit settingsChanged();
    });
}

void CoreClient::stepRetention(int dir)
{
    if (busyNotice() || !m_fsrs) return;
    const qint64 id = m_schedDeck; const double v = qBound(0.7, qRound((m_retention + dir * 0.01) * 100) / 100.0, 0.99);
    work([id, v] { return callJson(rmanki_sched_set(id, 1, v)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        m_retention = r["desired_retention"].toDouble(m_retention); emit settingsChanged();
    });
}

void CoreClient::undoAnswer()
{
    if (busyNotice() || !m_canUndo) return;
    m_canUndo = false;
    const qint64 did = m_deckId; const int inc = m_includeChildren;
    work([did, inc] {
        QJsonObject r = callJson(rmanki_undo());
        return r.contains("error") ? r : withUndo(callJson(rmanki_next_card_ex(did, inc)));
    }, [this](const QJsonObject &c) {
        if (c.contains("error")) { notice(c["error"].toString()); emit currentStateChanged(); return; }
        markDirty(); if (m_ops > 0) m_ops--;
        if (m_reviewed > 0) m_reviewed--;
        emit cardsReviewedChanged();
        showCard(c); // same card again
    });
}

bool CoreClient::deckEmpty() const
{
    for (const Deck &d : m_decks) if (d.id == m_deckId) return d.total == 0;
    return false;
}

void CoreClient::browseCurrent()
{
    for (int i = 0; i < m_decks.size(); ++i) if (m_decks[i].id == m_deckId) { showCards(i); return; }
}

void CoreClient::showCards(int i)
{
    if (busyNotice() || i < 0 || i >= m_decks.size()) return;
    m_cardsTitle = m_decks[i].fullName; cardsDeckId = m_decks[i].id; listState = "CARDS"; selectMode = false; sel.clear();
    QString n = m_cardsTitle; n.replace('\\', "\\\\").replace('"', "\\\"");
    m_search = QStringLiteral("deck:\"%1\"").arg(n); // shortcut: * and _ in deck names act as wildcards
    setState(QStringLiteral("LOADING"), QStringLiteral("Loading cards..."));
    const QByteArray q = m_search.toUtf8();
    work([q] { return callJson(rmanki_search(q.constData(), 500)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { setError(r["error"].toString()); return; }
        fillCards(r);
        setState(QStringLiteral("CARDS"));
    });
}

void CoreClient::previewCard(qint64 id, int delta)
{
    if (busyNotice()) return;
    const QByteArray q = m_search.toUtf8();
    work([q, id, delta] { return callJson(rmanki_card_preview_step(q.constData(), id, delta)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        m_pvCard = r["card_id"].toVariant().toLongLong(); m_pvIndex = r["index"].toInt(); m_pvTotal = r["total"].toInt();
        setCardHtml(r);
        setState(QStringLiteral("PREVIEW"));
    });
}

QString CoreClient::orderName(int o)
{
    static const char *n[] = {"Oldest reviewed first", "Random", "Increasing intervals", "Decreasing intervals", "Most lapses",
                              "Order added", "Order due", "Latest added first", "Lowest retrievability", "Highest retrievability",
                              "Relative overdueness"};
    return QString::fromLatin1(n[qBound(0, o, 10)]);
}

void CoreClient::showFiltered(int i)
{
    if (i < 0 || i >= m_decks.size()) return;
    QString n = m_decks[i].fullName; n.replace('"', "\\\"");
    m_ff[0] = QStringLiteral("Filtered ") + m_decks[i].title; m_ff[1] = QStringLiteral("deck:\"%1\"").arg(n);
    m_ffLimit = 100; m_ffOrder = 1; m_focus = 1;
    emit settingsChanged();
    setState(QStringLiteral("FILTERED"));
}

void CoreClient::createFiltered()
{
    if (busyNotice() || m_ff[0].trimmed().isEmpty() || m_ff[1].trimmed().isEmpty()) { notice(QStringLiteral("Name and search are required")); return; }
    const QByteArray nm = m_ff[0].trimmed().toUtf8(), q = m_ff[1].toUtf8(); const int lim = m_ffLimit, ord = m_ffOrder;
    work([=] { return callJson(rmanki_filtered_create(nm.constData(), q.constData(), lim, ord)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(QStringLiteral("Created filtered deck with %1 cards").arg(r["count"].toInt()));
        loadDecks();
    });
}

void CoreClient::filteredOp(int i, int op)
{
    if (busyNotice() || i < 0 || i >= m_decks.size()) return;
    const qint64 id = m_decks[i].id;
    work([id, op] {
        return callJson(op == 0 ? rmanki_filtered_rebuild(id) : op == 1 ? rmanki_filtered_empty(id) : rmanki_filtered_delete(id));
    }, [this, op](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(op == 0 ? QStringLiteral("Rebuilt: %1 cards").arg(r["count"].toInt()) : op == 1 ? QStringLiteral("Deck emptied") : QStringLiteral("Deck deleted"));
        loadDecks();
    });
}

// ================= Phase 3 (steps A-C) =================

static QByteArray idsJson(qint64 id) { return "[" + QByteArray::number(id) + "]"; }
static QByteArray jsonStrings(const QStringList &l) { QJsonArray a; for (const QString &s : l) a.append(s); return QJsonDocument(a).toJson(QJsonDocument::Compact); }

QList<QPair<qint64, QString>> CoreClient::deckChoices() const
{
    QList<QPair<qint64, QString>> r;
    for (const Deck &d : m_decks) if (!d.filtered) r.append({d.id, d.fullName});
    return r;
}

// ---- forms ----
void CoreClient::openForm(const QString &kind, const QString &title, const QStringList &labels, const QStringList &vals, const QString &ret)
{
    formKind = kind; formTitle = title; formLabels = labels; form = vals; formFocus = 0; formInfo.clear(); formReturn = ret; formSaved = false;
    emit settingsChanged();
    setState(QStringLiteral("FORM"));
}

void CoreClient::newDeckForm() { openForm("newdeck", "New deck", {"Name"}, {QString()}, "DECKS"); }

void CoreClient::renameDeckForm(int i)
{
    if (i < 0 || i >= m_decks.size()) return;
    formDeck = m_decks[i].id;
    openForm("rename", "Rename deck", {"Name"}, {m_decks[i].fullName}, "DECKS"); // "A::B" form: renaming with :: moves it
}

void CoreClient::addCardsForm(qint64 deckId, const QString &ret)
{
    if (busyNotice()) return;
    formDeck = deckId;
    work([] { return callJson(rmanki_notetypes()); }, [this, ret](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notetypes = r["notetypes"].toArray().toVariantList();
        ntIndex = 0;
        for (int i = 0; i < notetypes.size(); ++i) if (notetypes[i].toMap()["name"].toString() == "Basic") ntIndex = i;
        if (notetypes.isEmpty()) { notice(QStringLiteral("No note types")); return; }
        const QStringList f = notetypes[ntIndex].toMap()["fields"].toStringList();
        formNotetype = notetypes[ntIndex].toMap()["name"].toString();
        openForm("add", "Add cards", f, QStringList(f.size()), ret);
    });
}

void CoreClient::cycleNotetype()
{
    if (formKind != "add" || notetypes.isEmpty()) return;
    ntIndex = (ntIndex + 1) % notetypes.size();
    const QVariantMap n = notetypes[ntIndex].toMap();
    formNotetype = n["name"].toString(); formLabels = n["fields"].toStringList(); form = QStringList(formLabels.size()); formFocus = 0; formInfo.clear();
    emit settingsChanged();
}

void CoreClient::openEdit(qint64 id, const QString &ret)
{
    if (busyNotice()) return;
    work([id] { return callJson(rmanki_note_get(id)); }, [this, id, ret](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        QStringList names, vals;
        for (const auto &v : r["fields"].toArray()) { names << v.toObject()["name"].toString(); vals << v.toObject()["value"].toString(); }
        formCard = id;
        openForm("edit", "Edit card", names, vals, ret);
    });
}

void CoreClient::formSubmit()
{
    if (busyNotice()) return;
    if (formKind == "newdeck" || formKind == "rename") {
        const QByteArray nm = form.value(0).trimmed().toUtf8(); const qint64 id = formDeck; const bool ren = formKind == "rename";
        if (nm.isEmpty()) { notice(QStringLiteral("Name is empty")); return; }
        work([=] { return callJson(ren ? rmanki_deck_rename(id, nm.constData()) : rmanki_deck_create(nm.constData())); }, [this, ren](const QJsonObject &r) {
            if (r.contains("error")) { notice(r["error"].toString()); return; }
            notice(ren ? QStringLiteral("Deck renamed") : QStringLiteral("Deck created"));
            loadDecks();
        });
    } else if (formKind == "add") {
        bool any = false; for (const QString &s : form) any |= !s.trimmed().isEmpty();
        if (!any) { notice(QStringLiteral("Fill in at least one field")); return; }
        const qint64 d = formDeck; const QByteArray nt = formNotetype.toUtf8(), fj = jsonStrings(form);
        work([=] { return callJson(rmanki_note_add(d, nt.constData(), fj.constData())); }, [this](const QJsonObject &r) {
            if (r.contains("error")) { notice(r["error"].toString()); return; }
            markDirty();
            formInfo = QStringLiteral("Added (%1 card%2). Add another or tap Done.").arg(r["card_ids"].toArray().size()).arg(r["card_ids"].toArray().size() == 1 ? "" : "s");
            form = QStringList(form.size()); formFocus = 0; emit settingsChanged();
        });
    } else if (formKind == "edit") {
        const qint64 id = formCard; const QByteArray fj = jsonStrings(form);
        work([=] { return callJson(rmanki_note_update(id, fj.constData())); }, [this](const QJsonObject &r) {
            if (r.contains("error")) { notice(r["error"].toString()); return; }
            formInfo = QStringLiteral("Saved."); formSaved = true; emit settingsChanged();
        });
    }
}

void CoreClient::formUndo()
{
    if (busyNotice() || formKind != "edit" || !formSaved) return;
    const qint64 id = formCard;
    work([id] { QJsonObject r = callJson(rmanki_undo()); return r.contains("error") ? r : callJson(rmanki_note_get(id)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        QStringList vals; for (const auto &v : r["fields"].toArray()) vals << v.toObject()["value"].toString();
        form = vals; formInfo = QStringLiteral("Edit undone."); formSaved = false; emit settingsChanged();
    });
}

// Leaving a form: go back to where it was opened and refresh that screen (edit/add changed the data).
void CoreClient::formClose()
{
    const QString ret = formReturn; const bool changed = formSaved || formKind == "add";
    if (ret == "DECKS") { showDecks(); return; }
    if (ret == "STUDY" || ret == "DONE") { refreshStudy(); return; }
    if (ret == "PREVIEW") { if (changed) previewCard(m_pvCard, 0); else setState(ret); return; }
    setState(ret); // CARDS / SEARCH
    if (changed) reloadList();
}

// ---- deck and card operations ----
void CoreClient::deleteDeck(int i)
{
    if (busyNotice() || i < 0 || i >= m_decks.size()) return;
    const qint64 id = m_decks[i].id;
    work([id] { return callJson(rmanki_deck_delete(id)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(QStringLiteral("Deck deleted (%1 cards)").arg(r["cards_removed"].toInt()));
        loadDecks();
    });
}

void CoreClient::cardAction(qint64 id, const QString &op, int arg)
{
    if (busyNotice()) return;
    const QByteArray ids = idsJson(id);
    work([=] {
        QJsonObject r = op == "suspend" ? callJson(rmanki_card_suspend(ids.constData(), arg)) : op == "bury" ? callJson(rmanki_card_bury(ids.constData()))
                      : op == "flag" ? callJson(rmanki_card_flag(ids.constData(), arg)) : callJson(rmanki_cards_delete(ids.constData()));
        return r; }, [this, op, arg](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(op == "suspend" ? (arg ? QStringLiteral("Suspended") : QStringLiteral("Unsuspended / unburied")) : op == "bury" ? QStringLiteral("Buried until tomorrow")
               : op == "flag" ? (arg ? QStringLiteral("Flag %1").arg(arg) : QStringLiteral("Flag cleared")) : QStringLiteral("Card deleted"));
        markDirty(); afterAction(op, arg);
    });
}

void CoreClient::afterAction(const QString &op, int arg)
{
    if (m_state == "STUDY") {
        m_ops++;
        if (op == "flag") { m_flag = arg; m_canUndo = true; emit settingsChanged(); } // keep the revealed answer: no re-fetch
        else refreshStudy();
    } else if (m_state == "PREVIEW") {
        if (op == "delete") { setState(listState); reloadList(); } else previewCard(m_pvCard, 0);
    } else if (m_state == "CARDS" || m_state == "SEARCH") reloadList();
}

void CoreClient::reloadList()
{
    if (busyNotice()) return;
    const QByteArray q = m_search.toUtf8();
    work([q] { return callJson(rmanki_search(q.constData(), 500)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        fillCards(r); emit settingsChanged(); // no state change: the scroll position stays
    });
}

// ---- typed answers ----
void CoreClient::compareTyped()
{
    if (busyNotice()) return;
    if (m_typedDone) { emit revealRequested(); return; }
    const QByteArray ex = m_typedExpected.toUtf8(), pr = m_typed.toUtf8();
    work([ex, pr] { return callJson(rmanki_compare_answer(ex.constData(), pr.constData())); }, [this](const QJsonObject &r) {
        if (!r.contains("error")) {
            // put the diff where the template's {{type:..}} result placeholder is; fall back to appending
            static const QRegularExpression re("<span class=\"rmanki-type-result\"[^>]*></span>");
            const QString h = r["html"].toString();
            if (re.match(m_back).hasMatch()) m_back.replace(re, h); else m_back += "<div>" + h + "</div>";
            m_typedDone = true; emit currentBackChanged();
        }
        emit revealRequested();
    });
}

// ---- search, move ----
void CoreClient::showSearch()
{
    listState = "SEARCH"; selectMode = false; sel.clear(); m_cardsTitle = QStringLiteral("Search");
    searchKb = true; focus(0);
    setState(QStringLiteral("SEARCH"));
}

void CoreClient::runSearch()
{
    if (busyNotice() || searchQuery.trimmed().isEmpty()) return;
    m_search = searchQuery.trimmed(); listState = "SEARCH"; cardsDeckId = 0;
    const QByteArray q = m_search.toUtf8();
    work([q] { return callJson(rmanki_search(q.constData(), 500)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); m_cards.clear(); m_cardsTotal = 0; searchDone = false; emit settingsChanged(); return; }
        fillCards(r); searchDone = true; searchKb = false; emit settingsChanged();
    });
}

void CoreClient::startMove()
{
    if (sel.isEmpty()) { notice(QStringLiteral("Select cards first")); return; }
    setState(QStringLiteral("MOVE"));
}

void CoreClient::moveTo(int di)
{
    const auto ch = deckChoices();
    if (busyNotice() || di < 0 || di >= ch.size()) return;
    QJsonArray a; for (qint64 id : sel) a.append(id);
    const QByteArray ids = QJsonDocument(a).toJson(QJsonDocument::Compact); const qint64 d = ch[di].first;
    work([ids, d] { return callJson(rmanki_cards_move(ids.constData(), d)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(QStringLiteral("Moved %1 cards").arg(r["moved"].toInt()));
        markDirty(); selectMode = false; sel.clear();
        setState(listState); reloadList();
    });
}

// ---- stats, options, backups ----
void CoreClient::showStats(qint64 deckId, const QString &title)
{
    if (busyNotice()) return;
    statsTitle = title;
    setState(QStringLiteral("LOADING"), QStringLiteral("Loading statistics..."));
    work([deckId] { return callJson(rmanki_stats(deckId, 84)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { setError(r["error"].toString()); return; }
        stats = r; setState(QStringLiteral("STATS"));
    });
}

void CoreClient::showOptions(int i)
{
    if (busyNotice() || i < 0 || i >= m_decks.size()) return;
    optDeck = m_decks[i].id; optTitle = m_decks[i].fullName; optThisDeck = false;
    work([id = optDeck] { return callJson(rmanki_deck_options_get(id)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        opt = r; setState(QStringLiteral("OPTIONS"));
    });
}

void CoreClient::optStep(const QString &key, int d)
{
    const int hi = key == "learn_ahead_minutes" ? 1440 : 9999;
    opt[key] = qBound(0, opt[key].toInt() + d, hi); emit settingsChanged();
}
void CoreClient::optToggleOrder() { opt["new_order"] = opt["new_order"].toInt() ? 0 : 1; emit settingsChanged(); }

void CoreClient::optSave()
{
    if (busyNotice()) return;
    QJsonObject o{{"new_per_day", opt["new_per_day"]}, {"reviews_per_day", opt["reviews_per_day"]}, {"new_order", opt["new_order"]},
                  {"learn_ahead_minutes", opt["learn_ahead_minutes"]}, {"this_deck_only", optThisDeck}};
    const QByteArray j = QJsonDocument(o).toJson(QJsonDocument::Compact); const qint64 id = optDeck;
    work([id, j] { return callJson(rmanki_deck_options_set(id, j.constData())); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(r["cloned"].toBool() ? QStringLiteral("Saved for this deck only (new preset)") : QStringLiteral("Options saved"));
        loadDecks();
    });
}

void CoreClient::showBackups()
{
    if (busyNotice()) return;
    restoreConfirm.clear();
    work([] { return callJson(rmanki_backup_list()); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        backups = r["backups"].toArray().toVariantList(); backupKeep = r["keep"].toInt(5);
        setState(QStringLiteral("BACKUPS"));
    });
}

void CoreClient::backupNow()
{
    if (busyNotice()) return;
    work([] { return callJson(rmanki_backup_create()); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        notice(QStringLiteral("Backup created: %1 KB").arg(r["size"].toInt() / 1024));
        showBackups();
    });
}

void CoreClient::backupKeepStep(int d)
{
    if (busyNotice()) return;
    const int k = qBound(1, backupKeep + d, 100);
    work([k] { return callJson(rmanki_backup_set_keep(k)); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { notice(r["error"].toString()); return; }
        backupKeep = r["keep"].toInt(backupKeep); emit settingsChanged();
    });
}

void CoreClient::backupRestore(const QString &name)
{
    if (busyNotice()) return;
    if (restoreConfirm != name) { restoreConfirm = name; emit settingsChanged(); return; }
    restoreConfirm.clear();
    setState(QStringLiteral("LOADING"), QStringLiteral("Restoring backup..."));
    const QByteArray n = name.toUtf8();
    work([n] { return callJson(rmanki_backup_restore(n.constData())); }, [this](const QJsonObject &r) {
        if (r.contains("error")) { setError(r["error"].toString()); return; }
        notice(QStringLiteral("Backup restored"));
        loadDecks();
    });
}

void CoreClient::setPref(const QString &w, int v)
{
    if (w == "syncOpen") syncOnOpen = v; else if (w == "syncClose") syncOnClose = v; else if (w == "penReveal") penReveal = v;
    else if (w == "swipe") swipeGrade = v; else if (w == "tapZones") tapZones = v;
    else if (w == "simplify") simplifyCards = v; else if (w == "refreshEvery") refreshEvery = qBound(0, v, 100);
    saveUi(); emit settingsChanged();
}
