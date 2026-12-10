/* t3__item_index: an item's index in a render list, or -1 for an item of another list. tc_draw (renderer_wgpu.inc)
 * asked which opaque item it drew by subtracting pointers, and drew transparent items too: clang divides the byte
 * difference exactly by the item size (88 bytes), so a transparent item 0x7820 bytes past the opaque list's start got
 * index -1676976733973595252, passed the index < n check and read the culled-draw table far out of bounds (a native
 * WebGPU game crashed with SIGSEGV every few runs). The lists here sit in one block, so the distances are fixed.
 * T3_TEST_ITEM_INDEX_SUB=1 (the old subtraction, as compiled) must fail. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

enum { SIZE = 88, N = 10 };
static int fails;
static void expect(const char *what, int got, int want) {
  if (got != want) { printf("FAIL %s: index %d, expected %d\n", what, got, want); fails++; }
}

int main(void) {
  unsigned char *block = calloc(1, 0x10000);
  if (!block) return 1;
  unsigned char *list = block + 0x1000;   /* the opaque list: N items */
  for (int i = 0; i < N; i++) expect("an item of the list", t3__item_index(list, N, SIZE, list + i * SIZE), i);
  expect("past the list's end", t3__item_index(list, N, SIZE, list + N * SIZE), -1);
  expect("inside an item", t3__item_index(list, N, SIZE, list + 3 * SIZE + 8), -1);
  expect("before the list", t3__item_index(list, N, SIZE, list - SIZE), -1);
  expect("before the list, off the grid", t3__item_index(list, N, SIZE, list - 40), -1);
  /* the crash's distance: an item of another list 0x7820 bytes on (not a multiple of 88) */
  expect("another list 0x7820 bytes on", t3__item_index(list, N, SIZE, list + 0x7820), -1);
  /* every distance up to 0xe000 bytes on that is not an item of the list */
  int wrong = 0;
  for (int d = N * SIZE; d < 0xe000; d += 4)
    if (t3__item_index(list, N, SIZE, list + d) != -1) wrong++;
  if (wrong) { printf("FAIL %d distances past the list gave an index\n", wrong); fails++; }
  expect("an empty list", t3__item_index(list, 0, SIZE, list), -1);
  free(block);
  if (fails) return 1;
  printf("ok item index\n");
  return 0;
}
