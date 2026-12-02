// Test extension (test/test_mrt.c): an MRT output beside the colour, as r187's mrt() writes one: "gbuf", the
// material colour with red and blue swapped and alpha 1 (a red surface writes blue there).
export const name = 'mrt';
export async function apply({ TSL }) {
  const { vec4, materialColor } = TSL;
  return { mrt: { gbuf: vec4(materialColor.b, materialColor.g, materialColor.r, 1) } };
}
