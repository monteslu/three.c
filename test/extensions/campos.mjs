// Test extension (test/test_camera_position.c): the colour is TSL cameraPosition (r187's render-group uniform, the
// camera's world position) scaled by 0.1.
export const name = 'campos';
export async function apply({ TSL, mat }) {
  const { cameraPosition, materialColor } = TSL;
  mat.colorNode = materialColor.mul(cameraPosition.mul(0.1));
}
