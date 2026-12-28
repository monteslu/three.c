/* t3_renderer_set_encoded_blending: every WebGPU fragment program of the base table can be made to tone map and encode
 * its own colour (gen_program.h t3_gen_wgsl_encode), whatever the tone mapping. Checks each as the build makes it: the
 * colour is encoded once, last thing before the return; a tone mapped one reads its exposure from one render struct,
 * 16 bytes past the struct's own values; and text that does not end in a write of its colour is refused by name.
 * T3_TEST_CONTROL=1 checks the programs as the table holds them: it must fail. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gen_program.h"

static int count(const char *s, const char *what) {
  int n = 0;
  for (const char *p = s; (p = strstr(p, what)); p++) n++;
  return n;
}

int main(void) {
  static const int tones[] = { 0, 1, 2, 3, 4, 6, 7 };   /* t3_tone_mapping, without the custom one */
  const bool control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  char err[256];
  int bad = 0, n = 0, borrowed = 0;
  for (unsigned i = 0; i < t3_gen_base_wgpu.count; i++) {
    const t3_gen_program *p = &t3_gen_base_wgpu.programs[i];
    char *v = t3_gen_source(p, false, err, sizeof err), *f = t3_gen_source(p, true, err, sizeof err);
    if (!v || !f) { fprintf(stderr, "FAIL %s\n", err); bad++; free(v); free(f); continue; }
    /* (a depth or a caster program writes no colour: never asked to encode one) */
    if (!strstr(f, "@fragment") || !strstr(f, "output.color = ")) { free(v); free(f); continue; }
    n++;
    if (!strstr(f, "struct renderStruct {")) borrowed++;
    for (unsigned t = 0; t < sizeof tones / sizeof *tones; t++) {
      char *b = strdup(f);
      if (!control && !(b = t3_gen_wgsl_encode(b, v, t3_gen_encoding(tones[t]), p->state, err, sizeof err))) {
        if (bad < 5) fprintf(stderr, "FAIL %s\n", err);
        bad++;
        continue;
      }
      const char *last = strstr(b, "output.color = t3_encode( output.color );\n\n\treturn output;");
      bool ok = last && count(b, "t3_encode( output.color )") == 1 && !strstr(last + 14, "output.color = ") && count(b, "fn t3_encode(") == 1;
      if (tones[t])
        ok = ok && count(b, "fn t3_tone(") == 1 && count(b, "struct renderStruct {") == 1 && count(b, "@align( 16 ) t3_exposure : f32\n}") == 1 &&
             count(b, "var<uniform> render : renderStruct;") == 1;
      else ok = ok && !strstr(b, "t3_tone") && !strstr(b, "t3_exposure");
      if (!ok) {
        if (bad < 5) fprintf(stderr, "FAIL %s, tone mapping %d: its colour is not encoded once, last\n", p->state, tones[t]);
        bad++;
      }
      free(b);
    }
    free(v); free(f);
  }
  char *none = t3_gen_wgsl_encode(strdup("@fragment\nfn main() {}\n"), "", t3_gen_encoding(0), "none", err, sizeof err);
  if (none || !strstr(err, "none")) { fprintf(stderr, "FAIL a program that writes no colour was not refused\n"); bad++; free(none); }
  if (!n) { fprintf(stderr, "FAIL no fragment programs\n"); bad++; }
  printf("%d WebGPU fragment programs encoded, %d of them with the vertex stage's render struct, %d bad\n", n, borrowed, bad);
  return bad != 0;
}
