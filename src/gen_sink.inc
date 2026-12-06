/* t3_gen_sink_statements (gen_program.h), included by gen_program.c.
 *
 * r187's generated fragment programs compute what a part of the program needs where the node that makes it is first
 * built, not where it is used: the lighting model's indirect terms (the dielectric single and multiple scattering,
 * the ambient and hemisphere irradiance) are computed before the direct lights' loop and only read after it, so a
 * GPU holds them in registers across the loop. This pass moves such statements: a statement before a block (a loop,
 * an if) moves to just after that block when nothing in between, the block included, reads what it writes or writes
 * what it reads, and the move holds nothing else longer: every variable it reads is either written by a statement that
 * moves with it or is read by the block or after it anyway. Within each block's bodies the same, at every depth.
 *
 * The program computes the same values: a statement moves only past statements it does not depend on and that do not
 * depend on it, never into or out of a block, never across a discard, return, break, continue or case label, and a
 * statement that takes derivatives (textureSample, dpdx, fwidth, texture, dFdx, ...) or calls a function that does
 * never moves. Every operation keeps its operands, so a compiler that takes the program as a graph of operations (WGSL
 * through Tint) computes the same bits; one that grafts expressions by statement position may round differently
 * (gen_program.h: why GLES keeps r187's order).
 *
 * The text is r187's: one statement per line, blocks opened by a line ending in '{' and closed by a line starting with
 * '}' (a '} else {' line both), // comments only. Module-scope variables are the lines at column 0 declaring them
 * (WGSL `var<...> name`, GLSL `[qualifiers] type name;`); a function's effects on them follow its calls. Anything the
 * pass does not recognise it leaves where it is. */
#include <ctype.h>
#include <stdint.h>

typedef struct { const char *p; int n; } sk_str;
typedef struct sk_stmt {
  int *ln, nln;            /* the statement's lines (indices into the program's lines), in order */
  int *cuts, ncuts;        /* a block: its lines (offsets into ln) after which a body opens */
  bool trivia, block, loop, simple, pinned, exit, jump;
  uint64_t *rd, *wr;       /* variables read and written (bitsets over the variable ids) */
} sk_stmt;
typedef struct { const char *p; int n, id; bool var, fn; } sk_name;
typedef struct { uint64_t *rd, *wr; sk_str *calls; int ncalls; bool deriv, exit; } sk_fn;
typedef struct sk_block { char *mem; size_t used, cap; struct sk_block *next; } sk_block;
typedef struct { uint64_t *rd, *wr, *rds; bool deriv, exit, jump, done; } sk_li;   /* a line's effects (rds: as a statement alone) */
typedef struct {
  sk_str *line; int *code;  /* each line, and the length of its code (before a // comment) */
  sk_li *li;
  int nline;
  bool wgsl, wrong;
  sk_name *slot; int cap, count, nvar, nglob, nfn;
  sk_fn *fns; int fcap;
  int W;                    /* bitset words */
  sk_block *mem;
  bool oom;
  int moved;
} sk_ctx;

static void *sk_alloc(sk_ctx *c, size_t n) {
  n = (n + 15) & ~(size_t)15;
  if (!c->mem || c->mem->used + n > c->mem->cap) {
    size_t cap = n > (1u << 20) ? n : (1u << 20);
    sk_block *b = malloc(sizeof *b);
    char *m = b ? calloc(1, cap) : NULL;
    if (!m) { free(b); c->oom = true; return NULL; }
    b->mem = m; b->used = 0; b->cap = cap; b->next = c->mem; c->mem = b;
  }
  void *p = c->mem->mem + c->mem->used;
  c->mem->used += n;
  return p;
}
static bool sk_wordc(char ch) { return isalnum((unsigned char)ch) || ch == '_'; }
static bool sk_startc(char ch) { return isalpha((unsigned char)ch) || ch == '_'; }
static bool sk_eq(const char *p, int n, const char *s) { return (int)strlen(s) == n && !memcmp(p, s, (size_t)n); }

static uint32_t sk_hash(const char *p, int n) { uint32_t h = 2166136261u; for (int i = 0; i < n; i++) { h ^= (uint8_t)p[i]; h *= 16777619u; } return h; }
static sk_name *sk_lookup(sk_ctx *c, const char *p, int n) {
  if (!c->cap) return NULL;
  for (uint32_t i = sk_hash(p, n) & (uint32_t)(c->cap - 1);; i = (i + 1) & (uint32_t)(c->cap - 1)) {
    sk_name *s = &c->slot[i];
    if (!s->p) return NULL;
    if (s->n == n && !memcmp(s->p, p, (size_t)n)) return s;
  }
}
static sk_name *sk_add(sk_ctx *c, const char *p, int n) {
  sk_name *s = sk_lookup(c, p, n);
  if (s) return s;
  if ((c->count + 1) * 2 > c->cap) {
    int ncap = c->cap ? c->cap * 2 : 256;
    sk_name *ns = calloc((size_t)ncap, sizeof *ns);
    if (!ns) { c->oom = true; return NULL; }
    for (int k = 0; k < c->cap; k++) if (c->slot[k].p) {
      uint32_t i = sk_hash(c->slot[k].p, c->slot[k].n) & (uint32_t)(ncap - 1);
      while (ns[i].p) i = (i + 1) & (uint32_t)(ncap - 1);
      ns[i] = c->slot[k];
    }
    free(c->slot); c->slot = ns; c->cap = ncap;
  }
  uint32_t i = sk_hash(p, n) & (uint32_t)(c->cap - 1);
  while (c->slot[i].p) i = (i + 1) & (uint32_t)(c->cap - 1);
  c->slot[i] = (sk_name){ p, n, -1, false, false };
  c->count++;
  return &c->slot[i];
}
static void sk_var(sk_ctx *c, const char *p, int n) { sk_name *s = sk_add(c, p, n); if (s && !s->var) { s->var = true; s->id = c->nvar++; } }
static int sk_var_id(sk_ctx *c, const char *p, int n) { sk_name *s = sk_lookup(c, p, n); return s && s->var ? s->id : -1; }

static const char *const SK_DERIV_WGSL[] = { "textureSample", "textureSampleBias", "textureSampleCompare", "dpdx", "dpdy", "fwidth", "dpdxFine",
  "dpdyFine", "dpdxCoarse", "dpdyCoarse", "fwidthFine", "fwidthCoarse", NULL };
static const char *const SK_DERIV_GLSL[] = { "texture", "textureProj", "textureOffset", "textureProjOffset", "texture2D", "textureCube", "dFdx", "dFdy",
  "fwidth", "dFdxFine", "dFdyFine", "fwidthFine", "dFdxCoarse", "dFdyCoarse", "fwidthCoarse", NULL };
static bool sk_in(const char *p, int n, const char *const *list) { for (; *list; list++) if (sk_eq(p, n, *list)) return true; return false; }

/* one identifier token of a code span: its text, whether a '.' precedes it (a member) and whether a '(' follows (a call) */
typedef struct { const char *p; int n; bool member, call; } sk_tok;
static bool sk_next_tok(const char *s, int n, int *at, sk_tok *t) {
  int i = *at;
  while (i < n) {
    if (sk_wordc(s[i]) && (i == 0 || !sk_wordc(s[i - 1]))) {
      int j = i; while (j < n && sk_wordc(s[j])) j++;
      if (sk_startc(s[i])) {
        int k = j; while (k < n && isspace((unsigned char)s[k])) k++;
        *t = (sk_tok){ s + i, j - i, i > 0 && s[i - 1] == '.', k < n && s[k] == '(' };
        *at = j;
        return true;
      }
      i = j;
    } else i++;
  }
  *at = n;
  return false;
}

/* the assignment of a code line: its target and whether it keeps part of the target's old value */
static bool sk_assign_of(const char *p, int n, bool wgsl, sk_str *target, bool *partial) {
  while (n && isspace((unsigned char)p[0])) p++, n--;
  while (n && isspace((unsigned char)p[n - 1])) n--;
  static const char *const ops[] = { "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=" };
  int op = -1; bool plain = false;
  for (int i = 0; i < n && op < 0; i++) {
    for (int k = 0; k < 10; k++) { int l = (int)strlen(ops[k]); if (i + l <= n && !memcmp(p + i, ops[k], (size_t)l)) { op = i; break; } }
    if (op < 0 && p[i] == '=' && (i + 1 >= n || p[i + 1] != '=') && (i == 0 || !strchr("=<>!", p[i - 1]))) { op = i; plain = true; }
  }
  if (op < 0) {   /* name++ / name-- */
    int j = 0;
    if (!n || !sk_startc(p[0])) return false;
    while (j < n && sk_wordc(p[j])) j++;
    int k = j; while (k < n && isspace((unsigned char)p[k])) k++;
    if (k + 1 < n && ((p[k] == '+' && p[k + 1] == '+') || (p[k] == '-' && p[k + 1] == '-'))) { *target = (sk_str){ p, j }; *partial = true; return true; }
    return false;
  }
  const char *l = p; int ln = op;
  while (ln && isspace((unsigned char)l[ln - 1])) ln--;
  /* a for header or a call: not an assignment (parentheses outside [ ]) */
  for (int i = 0, br = 0; i < ln; i++) { if (l[i] == '[') br++; else if (l[i] == ']') br--; else if (br <= 0 && (l[i] == '(' || l[i] == ')')) return false; }
  if (wgsl) {
    const char *const kw[] = { "let", "var", "const" };
    for (int k = 0; k < 3; k++) {
      int kl = (int)strlen(kw[k]);
      if (ln > kl && !memcmp(l, kw[k], (size_t)kl) && isspace((unsigned char)l[kl])) {
        int i = kl; while (i < ln && isspace((unsigned char)l[i])) i++;
        if (i < ln && sk_startc(l[i])) { int j = i; while (j < ln && sk_wordc(l[j])) j++; *target = (sk_str){ l + i, j - i }; *partial = false; return true; }
      }
    }
  } else {
    /* a declaration: the words left of '=' without const / precision qualifiers; the last is the name */
    const char *w[64]; int wn[64], nw = 0;
    for (int i = 0; i < ln;) {
      while (i < ln && isspace((unsigned char)l[i])) i++;
      if (i >= ln) break;
      int j = i; while (j < ln && !isspace((unsigned char)l[j])) j++;
      if (!sk_eq(l + i, j - i, "const") && !sk_eq(l + i, j - i, "highp") && !sk_eq(l + i, j - i, "mediump") && !sk_eq(l + i, j - i, "lowp") && nw < 64) { w[nw] = l + i; wn[nw] = j - i; nw++; }
      i = j;
    }
    if (nw >= 2) { l = w[nw - 1]; ln = wn[nw - 1]; }
  }
  if (!ln || !sk_startc(l[0])) return false;
  int j = 0; while (j < ln && sk_wordc(l[j])) j++;
  bool rest = false; for (int i = j; i < ln; i++) if (!isspace((unsigned char)l[i])) rest = true;
  *target = (sk_str){ l, j };
  *partial = rest || !plain;
  return true;
}

static bool sk_bits_any(const uint64_t *a, const uint64_t *b, int W) { for (int i = 0; i < W; i++) if (a[i] & b[i]) return true; return false; }
static void sk_bits_or(uint64_t *a, const uint64_t *b, int W) { for (int i = 0; i < W; i++) a[i] |= b[i]; }
#define SK_HAS(b, i) (((b)[(i) >> 6] >> ((i) & 63)) & 1)
#define SK_SET(b, i) ((b)[(i) >> 6] |= 1ull << ((i) & 63))
#define SK_CLR(b, i) ((b)[(i) >> 6] &= ~(1ull << ((i) & 63)))

static bool sk_blank(sk_ctx *c, int i) { for (int k = 0; k < c->code[i]; k++) if (!isspace((unsigned char)c->line[i].p[k])) return false; return true; }
/* the first and last non-space characters of a line's code */
static char sk_first(sk_ctx *c, int i) { for (int k = 0; k < c->code[i]; k++) if (!isspace((unsigned char)c->line[i].p[k])) return c->line[i].p[k]; return 0; }
static char sk_last(sk_ctx *c, int i) { for (int k = c->code[i] - 1; k >= 0; k--) if (!isspace((unsigned char)c->line[i].p[k])) return c->line[i].p[k]; return 0; }
/* a raw line that starts '} else' */
static bool sk_else_line(sk_ctx *c, int i) {
  if (i >= c->nline) return false;
  const char *p = c->line[i].p; int n = c->line[i].n, k = 0;
  while (k < n && isspace((unsigned char)p[k])) k++;
  if (k >= n || p[k] != '}') return false;
  k++; while (k < n && isspace((unsigned char)p[k])) k++;
  return k + 4 <= n && !memcmp(p + k, "else", 4) && (k + 4 == n || !sk_wordc(p[k + 4]));
}

/* what one line reads and writes, worked out once (a line is part of a statement at every depth above it) */
static sk_li *sk_line_info(sk_ctx *c, int i) {
  sk_li *L = &c->li[i];
  if (L->done) return L;
  int W = c->W;
  L->rd = sk_alloc(c, sizeof(uint64_t) * (size_t)W * 3);
  if (!L->rd) return NULL;
  L->wr = L->rd + W; L->rds = L->rd + 2 * W;
  const char *const *deriv = c->wgsl ? SK_DERIV_WGSL : SK_DERIV_GLSL;
  int at = 0; sk_tok t;
  while (sk_next_tok(c->line[i].p, c->code[i], &at, &t)) {
    if (t.call && sk_in(t.p, t.n, deriv)) L->deriv = true;
    if (sk_eq(t.p, t.n, "discard") || sk_eq(t.p, t.n, "return")) L->exit = true;
    if (sk_eq(t.p, t.n, "break") || sk_eq(t.p, t.n, "continue") || sk_eq(t.p, t.n, "case") || sk_eq(t.p, t.n, "default")) L->jump = true;
    if (t.member) continue;
    sk_name *nm = sk_lookup(c, t.p, t.n);
    if (!nm) continue;
    if (t.call) {
      if (!nm->fn) continue;
      sk_fn *fn = &c->fns[nm->id];   /* a module function's effects */
      sk_bits_or(L->rd, fn->rd, W); sk_bits_or(L->wr, fn->wr, W);
      if (fn->deriv) L->deriv = true;
      if (fn->exit) L->exit = true;
    } else if (nm->var) SK_SET(L->rd, nm->id);
  }
  memcpy(L->rds, L->rd, sizeof(uint64_t) * (size_t)W);
  sk_str tg; bool partial;
  if (sk_assign_of(c->line[i].p, c->code[i], c->wgsl, &tg, &partial)) {
    int id = sk_var_id(c, tg.p, tg.n);
    if (id >= 0) {
      SK_SET(L->wr, id);
      if (!partial) {
        /* a whole write: as a statement of its own, the line does not read the target unless the right side names it */
        const char *p = c->line[i].p; int n = c->code[i], e = 0;
        while (e < n && p[e] != '=') e++;
        bool named = false;
        for (int q = e + 1; q + tg.n <= n && !named; q++)
          if (!memcmp(p + q, tg.p, (size_t)tg.n) && !sk_wordc(p[q - 1]) && (q + tg.n == n || !sk_wordc(p[q + tg.n]))) named = true;
        if (!named) SK_CLR(L->rds, id);
      }
    }
  }
  L->done = true;
  return L;
}

static void sk_effects(sk_ctx *c, sk_stmt *s) {
  int W = c->W;
  if (s->nln == 1 && !s->block) {   /* a simple statement: its line's sets as they are */
    sk_li *L = sk_line_info(c, s->ln[0]);
    if (!L) return;
    s->rd = L->rds; s->wr = L->wr;
    s->pinned = L->deriv; s->exit = L->exit; s->jump = L->jump;
    return;
  }
  s->rd = sk_alloc(c, sizeof(uint64_t) * (size_t)W * 2);
  if (!s->rd) return;
  s->wr = s->rd + W;
  for (int k = 0; k < s->nln; k++) {
    sk_li *L = sk_line_info(c, s->ln[k]);
    if (!L) return;
    sk_bits_or(s->rd, L->rd, W); sk_bits_or(s->wr, L->wr, W);
    s->pinned |= L->deriv; s->exit |= L->exit;
    if (!s->loop) s->jump |= L->jump;
  }
}

/* the statements of a body (its lines ln[0..n)) */
static sk_stmt **sk_parse(sk_ctx *c, const int *ln, int n, int *count) {
  sk_stmt **out = sk_alloc(c, sizeof *out * (size_t)(n ? n : 1));
  sk_stmt *all = sk_alloc(c, sizeof *all * (size_t)(n ? n : 1));
  int m = 0;
  if (!out || !all) return NULL;
  for (int a = 0; a < n; a++) {
    sk_stmt *s = &all[m];
    out[m++] = s;
    /* (a statement's lines are a run of the body's: it points into them) */
    if (sk_blank(c, ln[a])) { s->ln = (int *)&ln[a]; s->nln = 1; s->trivia = true; continue; }
    /* the statement's extent, then where its bodies open (a body opens after a line that takes the depth from 0 to 1,
     * or after a '} else {' line at depth 1) */
    int *cuts = NULL, ncut = 0, b = a;
    for (int pass = 0; pass < 2; pass++) {
      int depth = 0;
      ncut = 0;
      for (b = a; b < n; b++) {
        const char *p = c->line[ln[b]].p; int before = depth;
        for (int k = 0; k < c->code[ln[b]]; k++) { if (p[k] == '{') depth++; else if (p[k] == '}') depth--; }
        if ((before == 0 && depth == 1) || (before == 1 && depth == 1 && sk_first(c, ln[b]) == '}' && sk_last(c, ln[b]) == '{')) {
          if (cuts) cuts[ncut] = b - a;
          ncut++;
        }
        if (depth == 0 && !(b + 1 < n && sk_else_line(c, ln[b + 1]))) break;
      }
      if (b >= n) b = n - 1;
      if (!ncut) break;
      if (!cuts && !(cuts = sk_alloc(c, sizeof *cuts * (size_t)ncut))) return NULL;
    }
    s->ln = (int *)ln + a;
    s->nln = b - a + 1;
    s->block = b > a || sk_last(c, ln[a]) == '{';
    if (s->block) {
      s->cuts = cuts; s->ncuts = ncut;
      sk_tok t; int at = 0;
      const char *p = c->line[ln[a]].p; int k = 0;
      while (k < c->code[ln[a]] && isspace((unsigned char)p[k])) k++;
      s->loop = sk_next_tok(p, c->code[ln[a]], &at, &t) && t.p == p + k &&
        (sk_eq(t.p, t.n, "for") || sk_eq(t.p, t.n, "while") || sk_eq(t.p, t.n, "loop"));
    }
    sk_effects(c, s);
    if (c->oom) return NULL;
    s->simple = !s->block && s->nln == 1;
    a = b;
  }
  *count = m;
  return out;
}

static bool sk_conflict(sk_ctx *c, const sk_stmt *s, const sk_stmt *t, bool against_block) {
  if (t->exit || t->jump || s->exit || s->jump) return true;
  for (int i = 0; i < c->W; i++) {
    uint64_t tr = (c->wrong && against_block) ? 0 : t->rd[i];
    if ((s->wr[i] & (tr | t->wr[i])) || (s->rd[i] & t->wr[i])) return true;
  }
  return false;
}
/* the variables read after position `from` of a list before a write (live), the rest of `after` where none decides */
static void sk_live_from(sk_ctx *c, sk_stmt **st, int n, int from, const uint64_t *after, uint64_t *live, uint64_t *decided) {
  int W = c->W;
  memset(live, 0, sizeof *live * (size_t)W); memset(decided, 0, sizeof *decided * (size_t)W);
  for (int k = from; k < n; k++) {
    if (st[k]->trivia) continue;
    for (int i = 0; i < W; i++) { live[i] |= st[k]->rd[i] & ~decided[i]; decided[i] |= st[k]->rd[i] | st[k]->wr[i]; }
  }
  for (int i = 0; i < W; i++) live[i] |= after[i] & ~decided[i];
}

static void sk_list(sk_ctx *c, sk_stmt **st, int n, const uint64_t *after) {
  int W = c->W;
  uint64_t *live = sk_alloc(c, sizeof *live * (size_t)W * 4), *dec = live + W, *ur = live + 2 * W, *uw = live + 3 * W;
  bool *inC = sk_alloc(c, (size_t)n + 1);
  int *lw = sk_alloc(c, sizeof *lw * (size_t)(c->nvar + 1));
  sk_stmt **tmp = sk_alloc(c, sizeof *tmp * (size_t)(n + 1));
  if (!live || !inC || !lw || !tmp) return;
  for (int bi = 0; bi < n; bi++) {
    sk_stmt *B = st[bi];
    if (B->trivia || !B->block) continue;
    sk_live_from(c, st, n, bi + 1, after, live, dec);
    sk_bits_or(live, B->rd, W);   /* live across B */
    int nc = 0;
    for (int k = 0; k < bi; k++) {
      sk_stmt *x = st[k];
      inC[k] = !x->trivia && x->simple && !x->pinned && !sk_conflict(c, x, B, true);
      nc += inC[k];
    }
    for (bool changed = true; changed && nc;) {
      changed = false;
      /* nothing between it and B that stays may conflict with it */
      memset(ur, 0, sizeof *ur * (size_t)W * 2);
      bool uflag = false;
      for (int k = bi - 1; k >= 0; k--) {
        sk_stmt *x = st[k];
        if (x->trivia) continue;
        if (inC[k] && (uflag || sk_bits_any(x->wr, ur, W) || sk_bits_any(x->wr, uw, W) || sk_bits_any(x->rd, uw, W))) { inC[k] = false; nc--; changed = true; }
        if (!inC[k]) { sk_bits_or(ur, x->rd, W); sk_bits_or(uw, x->wr, W); uflag |= x->exit || x->jump; }
      }
      /* each variable it reads: written by a statement that moves too, or live across B anyway */
      for (int v = 0; v < c->nvar; v++) lw[v] = -1;
      for (int k = 0; k < bi; k++) {
        sk_stmt *x = st[k];
        if (x->trivia) continue;
        if (inC[k]) for (int w = 0; w < W && inC[k]; w++) for (uint64_t r = x->rd[w]; r; r &= r - 1) {
          int v = w * 64 + __builtin_ctzll(r);
          if (lw[v] >= 0 && inC[lw[v]]) continue;
          if (!SK_HAS(live, v)) { inC[k] = false; nc--; changed = true; break; }
        }
        for (int w = 0; w < W; w++) for (uint64_t r = x->wr[w]; r; r &= r - 1) lw[w * 64 + __builtin_ctzll(r)] = k;
      }
    }
    if (!nc) continue;
    int m = 0, at = -1;
    for (int k = 0; k <= bi; k++) if (!(k < bi && inC[k])) { if (k == bi) at = m; tmp[m++] = st[k]; }
    for (int k = 0; k < bi; k++) if (inC[k]) tmp[m++] = st[k];
    memcpy(st, tmp, sizeof *st * (size_t)m);
    c->moved += nc;
    bi = at;
  }
  /* then inside each block's bodies */
  for (int i = 0; i < n; i++) {
    sk_stmt *B = st[i];
    if (B->trivia || !B->block || !B->ncuts) continue;
    uint64_t *outer = sk_alloc(c, sizeof *outer * (size_t)W * 2);
    if (!outer) return;
    sk_live_from(c, st, n, i + 1, after, outer, outer + W);
    if (B->loop) sk_bits_or(outer, B->rd, W);
    int *nl = sk_alloc(c, sizeof *nl * (size_t)B->nln);
    if (!nl) return;
    int m = 0, prev = 0;
    for (int q = 0; q < B->ncuts; q++) {
      int cut = B->cuts[q], end = q + 1 < B->ncuts ? B->cuts[q + 1] : B->nln - 1;
      for (int k = prev; k <= cut; k++) nl[m++] = B->ln[k];
      int nb = 0;
      sk_stmt **body = sk_parse(c, B->ln + cut + 1, end - cut - 1, &nb);
      if (!body) return;
      sk_list(c, body, nb, outer);
      for (int k = 0; k < nb; k++) for (int l = 0; l < body[k]->nln; l++) nl[m++] = body[k]->ln[l];
      prev = end;
    }
    for (int k = prev; k < B->nln; k++) nl[m++] = B->ln[k];
    B->ln = nl;
  }
}

/* the module's variables and functions (the lines before main) */
static void sk_module(sk_ctx *c, int main_at, int open, int close) {
  /* module-scope variables */
  for (int i = 0; i < main_at; i++) {
    const char *p = c->line[i].p; int n = c->code[i], k = 0;
    if (c->wgsl) {
      if (n < 3 || memcmp(p, "var", 3)) continue;
      k = 3;
      if (k < n && p[k] == '<') { while (k < n && p[k] != '>') k++; if (k >= n) continue; k++; }
      int s = k; while (k < n && isspace((unsigned char)p[k])) k++;
      if (k == s || k >= n || !sk_startc(p[k])) continue;
      int j = k; while (j < n && sk_wordc(p[j])) j++;
      sk_var(c, p + k, j - k);
    } else {
      static const char *const quals[] = { "uniform", "in", "out", "flat", "highp", "mediump", "lowp", NULL };
      for (;;) {   /* qualifiers, each followed by space */
        int j = k; while (j < n && sk_wordc(p[j])) j++;
        if (j > k && sk_in(p + k, j - k, quals) && j < n && isspace((unsigned char)p[j])) { k = j; while (k < n && isspace((unsigned char)p[k])) k++; continue; }
        if (j - k == 6 && !memcmp(p + k, "layout", 6) && j < n && p[j] == '(') {
          int q = j; while (q < n && p[q] != ')') q++;
          if (q < n && q + 1 < n && isspace((unsigned char)p[q + 1])) { k = q + 1; while (k < n && isspace((unsigned char)p[k])) k++; continue; }
        }
        break;
      }
      if (k >= n || !sk_startc(p[k])) continue;
      while (k < n && sk_wordc(p[k])) k++;   /* the type */
      int s = k; while (k < n && isspace((unsigned char)p[k])) k++;
      if (k == s || k >= n || !sk_startc(p[k])) continue;
      int a = k; while (k < n && sk_wordc(p[k])) k++;
      int e = k;
      while (k < n && isspace((unsigned char)p[k])) k++;
      if (k < n && p[k] == '[') { while (k < n && p[k] != ']') k++; if (k >= n) continue; k++; while (k < n && isspace((unsigned char)p[k])) k++; }
      if (k < n && p[k] == ';') sk_var(c, p + a, e - a);
    }
  }
  c->nglob = c->nvar;
  /* every assignment target in main */
  for (int i = open + 1; i < close; i++) {
    sk_str tg; bool partial;
    if (sk_assign_of(c->line[i].p, c->code[i], c->wgsl, &tg, &partial)) sk_var(c, tg.p, tg.n);
  }
  c->W = (c->nvar + 63) / 64;
  if (!c->W) c->W = 1;
  /* functions before main: what they read and write of the module's variables, their calls, derivatives, discards */
  const char *const *deriv = c->wgsl ? SK_DERIV_WGSL : SK_DERIV_GLSL;
  for (int i = 0; i < main_at; i++) {
    const char *p = c->line[i].p; int n = c->line[i].n, k = 0;
    sk_str name = { 0, 0 };
    if (c->wgsl) {
      if (n < 3 || memcmp(p, "fn", 2) || !isspace((unsigned char)p[2])) continue;
      k = 2; while (k < n && isspace((unsigned char)p[k])) k++;
      int j = k; while (j < n && sk_wordc(p[j])) j++;
      if (j == k || !sk_startc(p[k])) continue;
      int q = j; while (q < n && isspace((unsigned char)p[q])) q++;
      if (q >= n || p[q] != '(') continue;
      name = (sk_str){ p + k, j - k };
    } else {
      /* type name ( ... ) [{] */
      if (!n || !sk_startc(p[0])) continue;
      while (k < n && sk_wordc(p[k])) k++;
      int s = k; while (k < n && isspace((unsigned char)p[k])) k++;
      if (k == s || k >= n || !sk_startc(p[k])) continue;
      int a = k; while (k < n && sk_wordc(p[k])) k++;
      int e = k; while (k < n && isspace((unsigned char)p[k])) k++;
      if (k >= n || p[k] != '(') continue;
      int r = n; while (r > k && isspace((unsigned char)p[r - 1])) r--;
      if (r > k && p[r - 1] == '{') { r--; while (r > k && isspace((unsigned char)p[r - 1])) r--; }
      if (r <= k || p[r - 1] != ')') continue;
      name = (sk_str){ p + a, e - a };
    }
    if (sk_eq(name.p, name.n, "main")) continue;
    int j = i, depth = 0; bool seen = false;
    for (; j < main_at; j++) {
      for (int q = 0; q < c->code[j]; q++) { if (c->line[j].p[q] == '{') { depth++; seen = true; } else if (c->line[j].p[q] == '}') depth--; }
      if (seen && depth == 0) break;
    }
    if (j >= main_at) j = main_at - 1;
    sk_name *nm = sk_add(c, name.p, name.n);
    if (!nm || nm->var) { i = j; continue; }
    if (c->nfn == c->fcap) {
      int ncap = c->fcap ? c->fcap * 2 : 32;
      sk_fn *nf = realloc(c->fns, sizeof *nf * (size_t)ncap);
      if (!nf) { c->oom = true; return; }
      c->fns = nf; c->fcap = ncap;
    }
    sk_fn *f = &c->fns[c->nfn];
    memset(f, 0, sizeof *f);
    f->rd = sk_alloc(c, sizeof(uint64_t) * (size_t)c->W * 2);
    f->calls = sk_alloc(c, sizeof *f->calls * 1024);
    if (!f->rd || !f->calls) return;
    f->wr = f->rd + c->W;
    nm->fn = true; nm->id = c->nfn++;
    for (int l = i; l <= j; l++) {
      int at = 0; sk_tok t;
      while (sk_next_tok(c->line[l].p, c->code[l], &at, &t)) {
        if (t.call && sk_in(t.p, t.n, deriv)) f->deriv = true;
        if (sk_eq(t.p, t.n, "discard")) f->exit = true;
        if (t.member) continue;
        if (t.call) {
          if (f->ncalls < 1024) f->calls[f->ncalls++] = (sk_str){ t.p, t.n };   /* resolved once every function is known */
          else c->oom = true;
        } else { int id = sk_var_id(c, t.p, t.n); if (id >= 0 && id < c->nglob) SK_SET(f->rd, id); }
      }
      sk_str tg; bool partial;
      if (sk_assign_of(c->line[l].p, c->code[l], c->wgsl, &tg, &partial)) { int id = sk_var_id(c, tg.p, tg.n); if (id >= 0 && id < c->nglob) SK_SET(f->wr, id); }
    }
    i = j;
  }
}

unsigned t3_gen_sink_programs;

char *t3_gen_sink_statements(const char *text, bool wgsl, int *moved_out) {
  size_t len = strlen(text);
  if (moved_out) *moved_out = 0;
  /* (read at every call, so a test can build programs both ways in one process) */
  bool off = getenv("T3_TEST_SINK_OFF") != NULL;       /* tests: the programs as r187 wrote them */
  bool wrong = getenv("T3_TEST_SINK_WRONG") != NULL;   /* the control: a statement may move past a block that reads it */
  char *out = malloc(len + 1);
  if (!out) return NULL;
  memcpy(out, text, len + 1);
  if (off) return out;
  sk_ctx c = { 0 };
  c.wgsl = wgsl; c.wrong = wrong;
  int nl = 1;
  for (size_t i = 0; i < len; i++) nl += text[i] == '\n';
  c.line = malloc(sizeof *c.line * (size_t)nl);
  c.code = malloc(sizeof *c.code * (size_t)nl);
  c.li = calloc((size_t)nl, sizeof *c.li);
  if (!c.line || !c.code || !c.li) goto done;
  {
    const char *p = text;
    for (int i = 0; i < nl; i++) {
      const char *e = strchr(p, '\n'); int n = e ? (int)(e - p) : (int)strlen(p);
      c.line[i] = (sk_str){ p, n };
      int cl = n; for (int k = 0; k + 1 < n; k++) if (p[k] == '/' && p[k + 1] == '/') { cl = k; break; }
      c.code[i] = cl;
      p = e ? e + 1 : p + n;
    }
  }
  c.nline = nl;
  int main_at = -1;
  for (int i = 0; i < nl && main_at < 0; i++) {
    const char *p = c.line[i].p; int n = c.line[i].n;
    const char *key = wgsl ? "fn main" : "void main"; int kl = (int)strlen(key);
    if (n > kl && !memcmp(p, key, (size_t)kl)) { int k = kl; while (k < n && isspace((unsigned char)p[k])) k++; if (k < n && p[k] == '(') main_at = i; }
  }
  if (main_at < 0) goto done;
  int open = main_at;
  while (open < nl && sk_last(&c, open) != '{') open++;
  int close = -1;
  for (int i = open + 1; i < nl; i++) if (c.line[i].n && c.line[i].p[0] == '}') { close = i; break; }
  if (open >= nl || close < 0) goto done;
  sk_module(&c, main_at, open, close);
  if (c.oom) goto done;
  {
    /* calls through calls */
    for (bool changed = true; changed;) {
      changed = false;
      for (int k = 0; k < c.nfn; k++) {
        sk_fn *f = &c.fns[k];
        for (int q = 0; q < f->ncalls; q++) {
          sk_name *cn = sk_lookup(&c, f->calls[q].p, f->calls[q].n);
          if (!cn || !cn->fn || cn->id == k) continue;
          sk_fn *g = &c.fns[cn->id];
          for (int i = 0; i < c.W; i++) {
            uint64_t r = f->rd[i] | g->rd[i], w = f->wr[i] | g->wr[i];
            if (r != f->rd[i] || w != f->wr[i]) { f->rd[i] = r; f->wr[i] = w; changed = true; }
          }
          if (g->deriv && !f->deriv) { f->deriv = true; changed = true; }
          if (g->exit && !f->exit) { f->exit = true; changed = true; }
        }
      }
    }
    int *body = sk_alloc(&c, sizeof *body * (size_t)(close - open));
    if (!body) goto done;
    for (int i = open + 1; i < close; i++) body[i - open - 1] = i;
    int n = 0;
    sk_stmt **top = sk_parse(&c, body, close - open - 1, &n);
    if (!top) goto done;
    uint64_t *none = sk_alloc(&c, sizeof(uint64_t) * (size_t)c.W);
    if (!none) goto done;
    sk_list(&c, top, n, none);
    if (c.oom) goto done;
    /* the text again, main's lines in their new order */
    char *o = out;
    for (int i = 0; i <= open; i++) { memcpy(o, c.line[i].p, (size_t)c.line[i].n); o += c.line[i].n; *o++ = '\n'; }
    for (int k = 0; k < n; k++) for (int l = 0; l < top[k]->nln; l++) { const sk_str *s = &c.line[top[k]->ln[l]]; memcpy(o, s->p, (size_t)s->n); o += s->n; *o++ = '\n'; }
    for (int i = close; i < nl; i++) { memcpy(o, c.line[i].p, (size_t)c.line[i].n); o += c.line[i].n; if (i + 1 < nl) *o++ = '\n'; }
    *o = 0;
    if (moved_out) *moved_out = c.moved;
    if (c.moved) t3_gen_sink_programs++;
  }
done:
  while (c.mem) { sk_block *b = c.mem; c.mem = b->next; free(b->mem); free(b); }
  free(c.slot); free(c.fns); free(c.line); free(c.code); free(c.li);
  return out;
}
