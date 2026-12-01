/* Every vertex attribute name r187's generated programs use gets one of
 * three.c's fixed locations (gen_program.c fixed_location, renumber_attributes).
 * A name with no fixed place and not one of the program's own attributes (custom_locations) must be refused, which
 * is the control; a program's own attribute is renumbered to the location it was given. */
#include "../src/gen_program.c"

static int check(const char *name, int want_ok) {
  char src[256], err[256] = "";
  snprintf(src, sizeof src, "#version 300 es\nlayout( location = 9 ) in vec2 %s;\nvoid main() {}\n", name);
  char *out = renumber_attributes(src, "test", NULL, err, sizeof err);
  int ok = out != NULL;
  if (ok != want_ok) {
    fprintf(stderr, "test_attr_locations: '%s' %s (%s)\n", name, ok ? "was given a location" : "has no fixed location", err);
    free(out);
    return 1;
  }
  free(out);
  return 0;
}

int main(void) {
  static const char *names[] = { "position", "normal", "uv", "uv1", "color", "tangent", "skinIndex",
                                 "skinWeight", "instanceColor", "nodeAttribute0", "nodeAttribute3" };
  int fails = 0;
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) fails += check(names[i], 1);
  fails += check("uv7", 0); /* control: a name three.c has no slot for is refused */
  /* a program's own attribute (TSL attribute( name )) at the location custom_locations gave it */
  {
    named_locations nl = { 1, { { "aTint", 13 } } };
    char err[256] = "";
    char *out = renumber_attributes("#version 300 es\nlayout( location = 4 ) in vec3 aTint;\nvoid main() {}\n", "test", &nl, err, sizeof err);
    if (!out || !strstr(out, "layout( location = 13 ) in vec3 aTint;")) { fprintf(stderr, "test_attr_locations: aTint not at 13 (%s)\n", err); fails++; }
    free(out);
  }
  if (fails) return 1;
  printf("test_attr_locations: ok\n");
  return 0;
}
