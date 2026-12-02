// Test extension (test/test_camera_position.c): the colour is TSL cameraPosition (r187's render-group uniform, the
// camera's world position) scaled by 0.1. On a lit material (Lambert) it is the emissive (times the material's own,
// white in the test), which the test's unlit scene shows as it is.
export const name = 'campos';
export async function apply({ TSL, mat }) {
  const { cameraPosition, materialColor, materialEmissive } = TSL;
  if (mat.isMeshLambertMaterial) mat.emissiveNode = materialEmissive.mul(cameraPosition.mul(0.1));
  else mat.colorNode = materialColor.mul(cameraPosition.mul(0.1));
}
