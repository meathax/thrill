/* Shared GLSL literal for the primary material query and lighting pass. */
R"GLSL(
uniform sampler2D u_tk_scene;
uniform ivec2 u_tk_ranges;

vec4 sceneWord(int i) {
  return texelFetch(u_tk_scene, ivec2(i & 511, i >> 9), 0);
}

// Threaded BVH. Skipping a box jumps past both children. The first tree
// contains only fighter meshes, the second contains opaque arena surfaces.
bool traceScene(vec3 origin, vec3 ray, int end, bool anyHit,
                inout float distanceHit, out vec3 hitN) {
  vec3 inv = 1.0 / mix(ray, vec3(1e-7), lessThan(abs(ray), vec3(1e-7)));
  vec3 normal = vec3(0.0);
  bool found = false;
  int i = 0;
  while (i < end) {
    vec4 lo = sceneWord(i), hi = sceneWord(i + 1);
    // Refuse invalid links if a texture upload was lost during a context change.
    if (!(lo.w >= float(i + 2) && lo.w <= float(end))) break;
    vec3 a = (lo.xyz - origin) * inv, b = (hi.xyz - origin) * inv;
    vec3 nearT = min(a, b), farT = max(a, b);
    float t0 = max(max(nearT.x, nearT.y), max(nearT.z, 0.0));
    float t1 = min(min(farT.x, farT.y), min(farT.z, distanceHit));
    if (t0 > t1) { i = int(lo.w); continue; }
    i += 2;
    for (int j = 0; j < int(hi.w); ++j, i += 3) {
      vec3 v = origin - sceneWord(i).xyz;
      vec3 e1 = sceneWord(i+1).xyz, e2 = sceneWord(i+2).xyz;
      vec3 p = cross(ray, e2);
      float det = dot(e1, p);
      if (abs(det) < 1e-5) continue;
      float u = dot(v, p) / det;
      if (u < 0.0 || u > 1.0) continue;
      vec3 q = cross(v, e1);
      float w = dot(ray, q) / det;
      if (w < 0.0 || u + w > 1.0) continue;
      float t = dot(e2, q) / det;
      if (t <= 0.0 || t >= distanceHit) continue;
      distanceHit = t;
      if (anyHit) return true;
      found = true;
      normal = cross(e1, e2) * sign(det);
    }
  }
  hitN = found ? normalize(normal) : vec3(0.0);
  return found;
}
)GLSL"
