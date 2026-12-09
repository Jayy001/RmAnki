/* rmanki_core C ABI (ABI version 6; every addition since 4 is new functions or extra JSON keys). Every function returns a JSON string allocated by the
   library; free it with rmanki_free. Errors are {"error":"..."}. Calls are serialized by a
   global lock but may block on SQLite: call them from a worker thread, never the UI thread. */
#ifndef RMANKI_CORE_H
#define RMANKI_CORE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t rmanki_abi_version(void);
void rmanki_free(char *p);
char *rmanki_open(const char *col_dir);        /* {"ok":true}; creates collection.anki2 + collection.media/ */
char *rmanki_close(void);                      /* {"ok":true} */
char *rmanki_deck_tree(void);                  /* {id,name(leaf),full_name("A::B"),level,new,learn,review,total,filtered,children[]}; root id 0; root also has studied_today (distinct cards answered today) */
char *rmanki_next_card(int64_t deck_id);       /* {card_id,question_html,answer_html,css,buttons[],counts{new,learn,review}} or {done:true,counts} */
char *rmanki_answer(int64_t card_id, int rating /*1..4*/, uint32_t ms_taken); /* {"ok":true} */
char *rmanki_import(const char *path);         /* .apkg: {new,updated,duplicate,found,deck_id|null,deck_ids[]} (new decks only);
                                                  .colpkg: REPLACES the collection+media, {colpkg:true}. Long: poll rmanki_import_progress */
/* Progress/abort below never wait on other calls, so they are safe from any thread (even the UI thread). */
char *rmanki_import_progress(void);            /* {kind:"import",text} or {kind:"none"} */
char *rmanki_sync_progress(void);              /* {kind:"sync",stage,added,removed} | {kind:"media",checked,added,removed} | {kind:"full",transferred,total} | none */
char *rmanki_sync_abort(void);                 /* {"ok":true}; the running rmanki_sync/_full/_login returns an error */
/* endpoint: NULL or "" for AnkiWeb, else e.g. "http://host:8080/". Returns {hkey,endpoint}; the password is never stored or returned. */
char *rmanki_sync_login(const char *user, const char *pass, const char *endpoint);
/* auth_json = {"hkey":..,"endpoint":..|null}. Collection sync then media sync (blocking; use a worker thread).
   {ok,required,server_message,new_endpoint,media{checked,added,removed}}. required: none|full_download (done automatically,
   only when the local collection is empty)|full_upload|full_choice (ok=false, nothing changed: call rmanki_sync_full). */
char *rmanki_sync(const char *auth_json);
/* upload=1 replaces the server collection with the local one, 0 replaces the local one; refused if the server state forbids it. Then media sync. */
char *rmanki_sync_full(const char *auth_json, int upload);
/* ABI 6: rmanki_next_card / rmanki_card_preview rows gain "tags":[string] (the note's tags, used by the UI to drop a tag line from cards). */
/* ---- ABI 4 (WP7). All additive; the functions above are unchanged except deck_tree nodes gain total_with_children. ---- */
/* Study a deck: include_children=0 serves only cards whose own deck is deck_id (counts by search, daily limits not applied). Same JSON as rmanki_next_card. */
char *rmanki_next_card_ex(int64_t deck_id, int include_children);
/* Scheduler. {fsrs,desired_retention,preset_id,preset_name}. fsrs is collection-wide (rslib); retention is per preset (shared by all decks using it). */
char *rmanki_sched_get(int64_t deck_id);
/* fsrs 1/0 (SM-2); desired_retention 0.7..0.99, <=0 keeps it. {ok,fsrs,desired_retention}. No card is rescheduled or lost. */
char *rmanki_sched_set(int64_t deck_id, int fsrs, double desired_retention);
/* Filtered decks (flagged "filtered":true in rmanki_deck_tree). order: 0 oldest reviewed,1 random,2 ivl asc,3 ivl desc,4 lapses,5 added,6 due,
   7 reverse added,8/9 retrievability asc/desc,10 relative overdueness. create -> {deck_id,count}; rebuild -> {ok,count}; empty/delete -> {ok}.
   delete refuses normal decks. Study a filtered deck with rmanki_next_card(deck_id). */
char *rmanki_filtered_create(const char *name, const char *search, uint32_t limit, int order);
char *rmanki_filtered_rebuild(int64_t deck_id);
char *rmanki_filtered_empty(int64_t deck_id);
char *rmanki_filtered_delete(int64_t deck_id);
/* Preview without answering: {card_id,deck_id,note_id,question_html,answer_html,css}. */
char *rmanki_card_preview(int64_t card_id);
/* Neighbour of card_id (0 = start) by delta within the id-sorted results of an Anki search (e.g. "deck:\"A::B\""); clamps. Preview JSON + {index,total}. */
char *rmanki_card_preview_step(const char *search, int64_t card_id, int delta);
/* Edit: {card_id,note_id,notetype_id,tags[],fields:[{name,value}]} (raw HTML). */
char *rmanki_note_get(int64_t card_id);
/* fields_json: JSON array of strings, one per field in order. {ok}. */
char *rmanki_note_update(int64_t card_id, const char *fields_json);
/* Undo the last undoable op (note edit, answer, filtered change). {ok,undone:"name"}; error "nothing to undo". */
char *rmanki_undo(void);
/* {total,cards:[{card_id,deck_id,text}]}, id order, text = question plain line <=80 chars; limit<=0 -> 50, max 500. */
char *rmanki_search(const char *query, int limit);
/* ===== ABI 5 =====  Ids in *_json arguments are JSON arrays of integers, e.g. "[1,2]". Success objects carry "ok":true unless a payload is listed. */

/* Extra keys on existing JSON:
   rmanki_deck_tree nodes: cards_total (cards in the deck AND subdecks), cards_studied (not new), cards_mature (interval>=21d),
     progress = cards_studied/cards_total, progress_mature = cards_mature/cards_total (0..1, 4 decimals, 0 when empty). Root id 0 = whole collection.
   rmanki_next_card / rmanki_card_preview: css = the notetype CSS (always present, apply it to question_html/answer_html);
     {leech (note tagged "leech"), flag 0..7, suspended, buried, typed_answer}.
     typed_answer = expected text or null. If the template has {{type:Field}}, {{type:cloze:Field}} or {{type:nc:Field}}, the placeholder in
     question_html is <span class="rmanki-type" data-field="Field"></span> and in answer_html <span class="rmanki-type-result" data-field="Field"></span>;
     show an input in the first, put rmanki_compare_answer(typed_answer, typed).html into the second.
   rmanki_search rows: {card_id,deck_id,text,leech,flag,suspended,buried}. */

/* 1. Deck management */
char *rmanki_deck_create(const char *name);                         /* "A::B" makes parents. {deck_id,name} */
char *rmanki_deck_rename(int64_t deck_id, const char *name);        /* also moves with "A::B". {ok} */
char *rmanki_deck_delete(int64_t deck_id);                          /* normal decks only (+subdecks, cards). {ok,cards_removed}. Undoable */
char *rmanki_cards_delete(const char *ids_json);                    /* {ok,cards_removed}. Undoable */
char *rmanki_cards_move(const char *ids_json, int64_t deck_id);     /* {ok,moved} */
char *rmanki_notetypes(void);                                       /* {notetypes:[{id,name,fields:[name],templates:n,css}]} */
char *rmanki_note_add(int64_t deck_id, const char *notetype_name, const char *fields_json); /* fields_json = ["f1","f2"..] one per field. {note_id,card_ids[]} */

/* 10. Deck search escaping. Rule: inside deck:"..." backslash-escape \ " * _ (else * and _ are wildcards); ':' and spaces are literal.
   {search:"deck:\"A::B\"" (deck+subdecks), own_only:"deck:\"A::B\" -deck:\"A::B::*\""}. */
char *rmanki_deck_search_name(const char *name);

/* 2. Stats. deck_id 0 = whole collection; days (default 365, max 3650) sizes the reviews array. Returns
   {deck_id,days,
    reviews:[{offset (-days+1..0, 0=today),date "YYYY-MM-DD",count,time_secs}] oldest first (heatmap),
    forecast:[30 ints: cards due today, +1d .. +29d], overdue,
    streak:{current,longest} (days with >=1 review; an unfinished today does not break current),
    retention:{window:today|week|month|year|all_time (chosen by days),stats:R}, retention_all:{today,yesterday,week,month,year,all_time: R},
      R={passed,failed,pct (null when no reviews),young_pct,mature_pct} (true retention: review-card answers, pct 0..100),
    cards:{new,learning,young,mature,suspended,buried,total}} */
char *rmanki_stats(int64_t deck_id, int days);

/* 3. Undo. {can_undo,name} ("" when none). rmanki_undo after an answer restores card and counts. */
char *rmanki_undo_status(void);

/* 4. Card actions (all undoable, {ok}). suspend=0 unsuspends. Bury lasts to next day; unbury via rmanki_card_suspend(ids,0). flag 0 clears, 1..7 colours. */
char *rmanki_card_suspend(const char *ids_json, int suspend);
char *rmanki_card_bury(const char *ids_json);
char *rmanki_card_flag(const char *ids_json, int flag);

/* 5. Typed answers: {html (Anki typeGood/typeBad/typeMissed diff),correct}. Cloze variant: text = raw cloze field, ordinal = card ord+1; adds expected. */
char *rmanki_compare_answer(const char *expected, const char *provided);
char *rmanki_compare_answer_cloze(const char *text, uint32_t ordinal, const char *provided);

/* 6. Study options. get: {deck_id,preset_id,preset_name,preset_use_count,presets:[{id,name,use_count}],new_per_day,reviews_per_day,
   new_order (0 sequential,1 random),learn_ahead_minutes (collection-wide)}.
   set: options_json any of {new_per_day,reviews_per_day (0..9999),new_order,learn_ahead_minutes (0..1440),this_deck_only}. Without this_deck_only
   the deck's preset is edited in place (all decks using it change). With it and a shared preset (use_count>1) the preset is cloned as
   "<preset> - <deck>", edited and assigned to this deck only. Returns get's JSON + {ok,cloned}. */
char *rmanki_deck_options_get(int64_t deck_id);
char *rmanki_deck_options_set(int64_t deck_id, const char *options_json);

/* 7. Sync status, no network: {last_sync (epoch secs|null, persisted in <col>/rmanki_state.json),endpoint|null,pending_changes,full_sync_required,never_synced}.
   rmanki_sync / rmanki_sync_full record last_sync and endpoint on success. */
char *rmanki_sync_status(void);

/* 8. Backups: <col_dir>/backups/backup-YYYY-MM-DD-HH.MM.SS.colpkg (collection only, no media), newest kept N (default 5).
   An automatic backup is made before rmanki_sync_full, a .colpkg rmanki_import, a restore, and a sync that downloads/replaces the collection;
   if that backup fails the operation aborts with nothing changed.
   create: {ok,name,size,keep}. list: {keep,backups:[{name,size,time}]} newest first. set_keep (1..100): {ok,keep}.
   restore(name): closes, replaces and reopens the collection (a safety backup of the current state is taken first): {colpkg:true,...}. */
char *rmanki_backup_create(void);
char *rmanki_backup_list(void);
char *rmanki_backup_set_keep(int keep);
char *rmanki_backup_restore(const char *name);
#ifdef __cplusplus
}
#endif
#endif
