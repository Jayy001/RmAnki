#pragma once
#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QDate>
#include <QVector>

// Same Q_PROPERTY surface as the prototype AnkiClient, backed by librmanki_core (C ABI).
// All core calls run on a single worker thread; results come back via queued invocations.
// States: LOADING, ERROR, DECKS, IMPORT, STUDY, DONE.
class CoreClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString currentState    READ currentState    NOTIFY currentStateChanged)
    Q_PROPERTY(QString currentDeckName READ currentDeckName NOTIFY currentDeckNameChanged)
    Q_PROPERTY(QString currentFront    READ currentFront    NOTIFY currentFrontChanged)
    Q_PROPERTY(QString currentBack     READ currentBack     NOTIFY currentBackChanged)
    Q_PROPERTY(QString currentCss      READ currentCss      NOTIFY currentCssChanged)
    Q_PROPERTY(QStringList currentButtonLabels READ currentButtonLabels NOTIFY currentButtonLabelsChanged)
    Q_PROPERTY(int currentRemaining    READ currentRemaining NOTIFY currentRemainingChanged)
    Q_PROPERTY(int currentTotal        READ currentTotal    NOTIFY currentTotalChanged)
    Q_PROPERTY(int cardsReviewed       READ cardsReviewed   NOTIFY cardsReviewedChanged)
    Q_PROPERTY(QString statusMessage   READ statusMessage   NOTIFY statusMessageChanged)
    Q_PROPERTY(QString errorMessage    READ errorMessage    NOTIFY errorMessageChanged)
    Q_PROPERTY(QStringList importFiles READ importFiles     NOTIFY importFilesChanged)
    Q_PROPERTY(int studiedToday        READ studiedToday    NOTIFY deckDataChanged)
public:
    explicit CoreClient(QObject *parent = nullptr);
    QString currentState() const { return m_state; }
    QString currentDeckName() const { return m_deckName; }
    QString currentFront() const { return m_front; }
    QString currentBack() const { return m_back; }
    QString currentCss() const { return m_css; }
    qint64 cardId() const { return m_cardId; } qint64 deckId() const { return m_deckId; }
    QString mediaDir() const { return m_dataDir + QStringLiteral("/collection.media"); }
    QStringList currentButtonLabels() const { return m_labels; }
    int currentRemaining() const { return m_remaining; }
    int currentTotal() const { return m_total; }
    int cardsReviewed() const { return m_reviewed; }
    QString statusMessage() const { return m_status; }
    QString errorMessage() const { return m_error; }
    QStringList importFiles() const { return m_importNames; }
    QString importDir() const { return m_importDir; }
    int studiedToday() const { return m_studied; }
    int importConfirm() const { return m_importConfirm; } // index of a .colpkg awaiting a second tap, or -1

    // Sync / account. States SETTINGS (account + on-screen keyboard input) and SYNC (progress, prompts, results).
    bool loggedIn() const { return !m_hkey.isEmpty(); }
    QString syncUser() const { return m_user; }
    QString syncEndpoint() const { return m_endpoint; }
    QString field(int i) const { return m_fields[i]; }        // 0 user, 1 password, 2 server
    int focusField() const { return m_focus; }
    QString syncMode() const { return m_syncMode; }          // running | choice | done | failed
    QString syncText() const { return m_syncText; }
    int localCardCount() const { int n = 0; for (const Deck &d : m_decks) if (d.indent == 0) n += d.total; return n; }
    bool syncChoiceCanUpload() const { return m_canUpload; }
    bool syncChoiceCanDownload() const { return m_canDownload; }
    Q_INVOKABLE void showAccount();   // login form + on-screen keyboard (state ACCOUNT)
    Q_INVOKABLE void showSettings();  // settings page (state SETTINGS)
    Q_INVOKABLE void focus(int i) { m_focus = i; emit settingsChanged(); }
    Q_INVOKABLE void typeText(const QString &s);
    Q_INVOKABLE void backspace();
    Q_INVOKABLE void login();
    Q_INVOKABLE void logout();
    Q_INVOKABLE void startSync();
    Q_INVOKABLE void syncFull(bool upload);
    Q_INVOKABLE void abortSync();

    // Deck list: plain structs + a precomputed list of visible rows (indices into decks()); the renderer draws only the rows on screen.
    struct Deck { QString title, fullName; qint64 id; int newC, learnC, dueC, indent; bool hasChildren, filtered; int total; double progress; int cardsTotal; };
    const QList<Deck> &decks() const { return m_decks; }
    const QVector<int> &visibleDecks() const { return m_vis; }
    bool anyChildren() const { return m_anyKids; }
    bool isCollapsed(int i) const { return m_collapsed.contains(m_decks[i].fullName); }
    bool decksLoaded() const { return m_decksLoaded; }
    void showDecks();                 // back to the list: instant, refreshes in the background only when something changed (dirty flag)
    Q_INVOKABLE void loadDecks();     // forced refresh in the background; stale rows stay on screen (no blank "Loading" screen)
    Q_INVOKABLE void startStudy(int index, bool children = true);
    Q_INVOKABLE void answerCard(int button);
    Q_INVOKABLE void toggleDeck(int index);
    Q_INVOKABLE void showImport();
    Q_INVOKABLE void importFile(int index);
    // ---- WP9 ----
    bool colorDisplay() const { return m_color; }
    void setColorDisplay(bool on) { m_color = on; saveUi(); emit settingsChanged(); }
    bool fsrs() const { return m_fsrs; }
    double retention() const { return m_retention; }
    void toggleFsrs();
    void stepRetention(int dir);
    bool canUndo() const { return m_canUndo; }
    void undoAnswer();
    bool deckEmpty() const; // current study deck has no cards
    void browseCurrent();
    void showCards(int deckIndex);
    QVariantList cards() const { return m_cards; }
    int cardsTotal() const { return m_cardsTotal; }
    QString cardsTitle() const { return m_cardsTitle; }
    void previewCard(qint64 cardId, int delta = 0); // delta 0 opens, +-1 steps
    qint64 previewCardId() const { return m_pvCard; }
    int previewIndex() const { return m_pvIndex; }
    int previewTotal() const { return m_pvTotal; }
    void showFiltered(int deckIndex);
    QString filteredLimitText() const { return QString::number(m_ffLimit); }
    int filteredLimit() const { return m_ffLimit; }
    int filteredOrder() const { return m_ffOrder; }
    static QString orderName(int o);
    void stepFilteredLimit(int dir) { m_ffLimit = qBound(10, m_ffLimit + dir * (m_ffLimit >= 200 ? 100 : 20), 9999); emit settingsChanged(); }
    void cycleFilteredOrder() { m_ffOrder = (m_ffOrder + 1) % 11; emit settingsChanged(); }
    void createFiltered();
    void backToCards() { setState(listState); }
    QString ffField(int i) const { return m_ff[i & 1]; }
    void filteredOp(int deckIndex, int op); // 0 rebuild, 1 empty, 2 delete
    void notice(const QString &s) { emit noticeRaised(s); }
    void closeSync(); // waits for the worker, closes the collection

    // ---- Phase 3 steps A-C. Screens read these directly (plain data); every core call goes through work(). ----
    // Forms (state FORM): kind newdeck | rename | add | edit. Text goes to m_form[m_formFocus] via typeText().
    QString formKind, formTitle, formInfo, formReturn, formNotetype; QStringList formLabels, form; int formFocus = 0;
    bool formSaved = false; qint64 formDeck = 0, formCard = 0; QVariantList notetypes; int ntIndex = 0;
    void openForm(const QString &kind, const QString &title, const QStringList &labels, const QStringList &vals, const QString &ret);
    void newDeckForm(); void renameDeckForm(int deckIndex); void addCardsForm(qint64 deckId, const QString &ret);
    void openEdit(qint64 cardId, const QString &ret);
    void cycleNotetype();
    void formSubmit(); void formUndo(); void formClose();
    // Deck / card operations
    void deleteDeck(int deckIndex);
    void cardAction(qint64 id, const QString &op, int arg = 0); // suspend(arg 1/0) | bury | flag(arg 0..7) | delete
    void refreshStudy();
    // Card state of the card on the study screen
    int cardFlag() const { return m_flag; } bool cardSuspended() const { return m_susp; } bool cardBuried() const { return m_bury; } bool cardLeech() const { return m_leech; }
    // Typed answers
    bool hasTyped() const { return m_hasTyped; } QString typed() const { return m_typed; }
    void compareTyped();
    // Lists: card list (CARDS) and search (SEARCH) share m_cards. Selection for Move cards.
    QString listState = QStringLiteral("CARDS"); qint64 cardsDeckId = 0; QSet<qint64> sel; bool selectMode = false;
    QString searchQuery; bool searchKb = true, searchDone = false;
    void showSearch(); void runSearch(); void reloadList();
    void startMove(); void moveTo(int deckIndex);
    // Stats, options, backups, sync info
    QJsonObject stats; QString statsTitle;
    void showStats(qint64 deckId, const QString &title);
    QJsonObject opt; bool optThisDeck = false; QString optTitle; qint64 optDeck = 0;
    void showOptions(int deckIndex); void optStep(const QString &key, int delta); void optToggleOrder(); void optSave();
    QVariantList backups; int backupKeep = 5; QString restoreConfirm;
    void showBackups(); void backupNow(); void backupKeepStep(int d); void backupRestore(const QString &name);
    qint64 lastSync = 0; int pendingChanges = 0;
    bool syncOnOpen = false, syncOnClose = false, penReveal = false, swipeGrade = false, tapZones = false;
    bool simplifyCards = true;            // ui.json "simplify": render-time card simplifier (ui/simplify.h), default on
    int  refreshEvery = 10;               // ui.json "refreshEvery": one full colour refresh after this many cards (0 = never)
    QStringList currentTags() const { return m_tags; }
    void setPref(const QString &which, int v);
    int listScrollKeep = 0;
    QList<QPair<qint64, QString>> deckChoices() const; // non-filtered decks (id, "A::B") for pickers

signals:
    void currentStateChanged(); void deckDataChanged(); void currentDeckNameChanged();
    void currentCssChanged(); void currentFrontChanged(); void currentBackChanged(); void revealRequested(); void currentButtonLabelsChanged();
    void currentRemainingChanged(); void currentTotalChanged(); void cardsReviewedChanged();
    void statusMessageChanged(); void errorMessageChanged(); void importFilesChanged(); void settingsChanged(); void syncChanged(); void noticeRaised(const QString &);

private:
    void loadUi(); void saveUi();
    QString *cur() { return m_state == "FILTERED" ? &m_ff[m_focus & 1] : (m_state == "ACCOUNT" && !loggedIn()) ? &m_fields[m_focus]
        : m_state == "FORM" ? &form[formFocus] : m_state == "SEARCH" ? &searchQuery : (m_state == "STUDY" && m_hasTyped) ? &m_typed : nullptr; }
    void work(std::function<QJsonObject()> job, std::function<void(const QJsonObject &)> done);
    void setState(const QString &s, const QString &status = QString());
    void setError(const QString &e);
    void showCard(const QJsonObject &c);
    void applyCanUndo(const QJsonObject &c);
    void afterAction(const QString &op, int arg);
    void setCardHtml(const QJsonObject &c);
    void fillCards(const QJsonObject &r);
    void rebuildVisible();
    bool busyNotice();            // true while a core call runs; toasts "Working..." only if it has been running a while
    void markDirty() { m_dirty = true; }
    void requestTree();
    void applyTree(const QJsonObject &t);
    void loadConfig();
    void saveConfig();
    void runSync(std::function<QJsonObject()> job);
    void onSyncDone(const QJsonObject &r);
    void pollProgress();
    QString authJson() const;

    QThreadPool m_pool;
    bool m_open = false, m_busy = false;
    QStringList m_tags;
    QString m_css, m_typed, m_typedExpected; bool m_hasTyped = false, m_typedDone = false, m_autoSync = false;
    int m_flag = 0, m_ops = 0; bool m_susp = false, m_bury = false, m_leech = false;
    QString m_state, m_deckName, m_front, m_back, m_status, m_error, m_dataDir, m_importDir;
    QStringList m_labels, m_importNames;
    QList<Deck> m_decks; QVector<int> m_vis;
    bool m_anyKids = false, m_decksLoaded = false, m_dirty = false, m_treeInflight = false, m_treeAgain = false, m_hadCollapsedKey = false;
    QDate m_loadedDay; qint64 m_busySince = 0;
    QSet<QString> m_collapsed;      // by full deck name, persisted in ui.json
    bool m_color = true, m_fsrs = false, m_canUndo = false, m_includeChildren = true;
    double m_retention = 0.9;
    qint64 m_schedDeck = 0;
    QVariantList m_cards; int m_cardsTotal = 0, m_pvIndex = 0, m_pvTotal = 0;
    QString m_cardsTitle, m_search, m_ff[2];
    int m_ffLimit = 100, m_ffOrder = 1;
    qint64 m_deckId = 0, m_cardId = 0, m_pvCard = 0;
    int m_remaining = 0, m_total = 0, m_reviewed = 0;
    qint64 m_shownAt = 0;
    int m_studied = 0, m_importConfirm = -1, m_focus = 0;
    QThreadPool m_syncPool;          // sync/login run here so they never queue behind (or block) normal core calls
    QTimer m_pollTimer;              // polls rmanki_*_progress on the UI thread (non-blocking call)
    bool m_syncing = false;
    QString m_hkey, m_user, m_endpoint, m_syncMode, m_syncText, m_fields[3];
    bool m_canUpload = false, m_canDownload = false;
};
