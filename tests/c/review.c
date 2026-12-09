/* Links librmanki_core.so, imports the fixture and reviews one card.
   Usage: review <fixture.apkg> <empty-col-dir> ; prints the JSON. Returns 0 on success. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
uint32_t rmanki_abi_version(void);
char *rmanki_open(const char *), *rmanki_close(void), *rmanki_deck_tree(void), *rmanki_next_card(int64_t),
     *rmanki_answer(int64_t, int, uint32_t), *rmanki_import(const char *);
void rmanki_free(char *);
static int bad(char *s) { int e = strstr(s, "\"error\"") != NULL; printf("%s\n", s); if (e) fprintf(stderr, "FAIL\n"); rmanki_free(s); return e; }
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    printf("abi=%u\n", rmanki_abi_version());
    if (bad(rmanki_open(argv[2])) || bad(rmanki_import(argv[1]))) return 1;
    char *t = rmanki_deck_tree();
    char *p = strstr(t, "\"name\":\"Sky\"");   /* find Sky deck id: "id":N precedes name in key order? serde sorts keys */
    long long id = 0;
    if (p) { char *q = p; while (q > t && strncmp(q, "\"id\":", 5)) q--; id = atoll(q + 5); }
    rmanki_free(t);
    if (!id) { fprintf(stderr, "no Sky deck\n"); return 1; }
    char *c = rmanki_next_card(id);
    char *k = strstr(c, "\"card_id\":");
    if (!k) { bad(c); return 1; }
    long long cid = atoll(k + 10);
    printf("%s\n", c); rmanki_free(c);
    if (bad(rmanki_answer(cid, 3, 1200))) return 1;
    return bad(rmanki_close());
}
