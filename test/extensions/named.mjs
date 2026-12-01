// Test extension (test/test_named_attributes.c): a colour and a sideways shift read from geometry attributes by name,
// as r187 reads TSL attribute( name ): per vertex on a Mesh, or an InstancedBufferAttribute per instance on an
// InstancedMesh (the same program text; the geometry's attribute says how it steps).
export const name = 'named';
export async function apply({ TSL, mat }) {
  const { attribute, positionLocal, vec3, materialColor } = TSL;
  mat.colorNode = materialColor.mul(attribute('aTint', 'vec3'));
  mat.positionNode = positionLocal.add(vec3(attribute('aShift', 'float'), 0, 0));
}
