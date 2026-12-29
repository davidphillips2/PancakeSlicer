import * as THREE from 'three';
import { TEX_WIDTH, type PreviewData } from './data';
import { BLOCK, MoveType } from './format';
import { colorVertices, type ColorContext } from './colors';

const LOD0_PIXEL = 0.04;
const LOD1_PIXEL = 0.14;
const LOD2_PIXEL = 0.28;
const TRAVEL_RADIUS = 0.1;
const WIPE_RADIUS = 0.1;
const STAGE_VERTS = 524288;
const BATCH = 256;

const SEGMENT_VS = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
precision highp usampler2D;
uniform vec3 light_top_dir;
const float light_top_diffuse = 0.6 * 0.8;
const float light_top_specular = 0.6 * 0.25;
const float light_top_shininess = 20.0;
const vec3  light_front_dir = vec3(0.6985074, 0.1397015, 0.6985074);
const float light_front_diffuse = 0.6 * 0.3;
const float ambient = 0.3;
const float emission = 0.15;
const vec3 UP = vec3(0, 0, 1);
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform vec3 camera_position;
uniform sampler2D position_tex;
uniform sampler2D orientation_tex;
uniform bool oriented;
uniform bool table_rotary;
uniform bool table_ac;
uniform sampler2D color_tex;
uniform usampler2D lod_tex;
uniform int first_instance;
uniform int last_segment;
uniform bool lod;
uniform int ribbon_mode;
uniform ivec2 range;
uniform int role_mask;
uniform int type_mask;
uniform vec2 radii;
uniform int focus_mask;
uniform bool diff_on;
uniform usampler2D diff_tex;
uniform vec3 diff_color;
in uint vertex;
out vec3 color;
ivec2 tc(int id) { return ivec2(id & ${TEX_WIDTH - 1}, id >> 12); }
vec3 nozzle_axis(int id) {
  if (!oriented) return UP;
  vec3 p = radians(texelFetch(orientation_tex, tc(id), 0).xyz);
  float sa = sin(p.x), ca = cos(p.x), sb = sin(p.y), cb = cos(p.y), sc = sin(p.z), cc = cos(p.z);
  if (table_ac) return vec3(sa * sc, sa * cc, ca);
  if (table_rotary) return vec3(-sb * cc, sb * sc, cb);
  return vec3(cc * sb * ca + sc * sa, sc * sb * ca - cc * sa, cb * ca);
}
vec3 dimmed(vec3 c) { return mix(vec3(0.5), vec3(dot(c, vec3(0.299, 0.587, 0.114))), 0.35); }
vec3 focused(vec3 c, int type, int role, int id) {
  if (diff_on) return texelFetch(diff_tex, tc(id), 0).r == 1u ? diff_color : dimmed(c);
  if (focus_mask == -1 || (type == ${MoveType.Extrude} && ((focus_mask >> role) & 1) != 0)) return c;
  return dimmed(c);
}
float direct_lighting(vec3 eye_position, vec3 eye_normal) {
  float top_diffuse = light_top_diffuse * max(dot(eye_normal, light_top_dir), 0.0);
  float front_diffuse = light_front_diffuse * max(dot(eye_normal, light_front_dir), 0.0);
  float top_specular = light_top_specular * pow(max(dot(-normalize(eye_position), reflect(-light_top_dir, eye_normal)), 0.0), light_top_shininess);
  return top_diffuse + front_diffuse + top_specular;
}
void main() {
  int vertex_id = int(vertex & 7u), segment = first_instance + gl_InstanceID * ${BATCH} + int(vertex >> 3);
  if (segment >= last_segment) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); color = vec3(0.0); return; }
  int id_a, id_b;
  if (lod) {
    uvec2 p = texelFetch(lod_tex, tc(segment), 0).xy;
    id_a = int(p.x); id_b = int(p.y);
  } else {
    id_b = segment;
    id_a = id_b - 1;
  }
  vec4 pb = texelFetch(position_tex, tc(id_b), 0);
  uint bits = floatBitsToUint(pb.w);
  int code = int(bits & 511u);
  int type = code & 15;
  int role = code >> 4;
  bool visible = id_a >= 1 && id_b >= range.x && id_b < range.y && id_a + 1 >= range.x &&
    ((type_mask >> type) & 1) != 0 && (type != ${MoveType.Extrude} || ((role_mask >> role) & 1) != 0);
  if (!visible) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); color = vec3(0.0); return; }
  vec2 hw = type == ${MoveType.Travel} ? vec2(radii.x) : type == ${MoveType.Wipe} ? vec2(radii.y) : vec2(float((bits >> 9u) & 1023u), float((bits >> 19u) & 1023u)) * 0.005;
  vec3 pos_a = texelFetch(position_tex, tc(id_a), 0).xyz;
  vec3 pos_b = pb.xyz;
  vec3 up_a = nozzle_axis(id_a), up_b = nozzle_axis(id_b);
  if (type == ${MoveType.Extrude}) { pos_a -= 0.5 * hw.x * up_a; pos_b -= 0.5 * hw.x * up_b; }
  else if (type == ${MoveType.Wipe}) { pos_a += 0.05 * up_a; pos_b += 0.05 * up_b; }
  vec3 line = pos_b - pos_a;
  float line_len = length(line);
  vec3 line_dir = line_len < 1e-4 ? vec3(1.0, 0.0, 0.0) : line / line_len;
  vec3 line_right_dir = abs(dot(line_dir, up_b)) > 0.9 ? normalize(cross(abs(line_dir.x) > 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0), line_dir)) : normalize(cross(line_dir, up_b));
  vec3 line_up_dir = normalize(cross(line_right_dir, line_dir));
  if (ribbon_mode == 2) {
    vec3 end_pos = vertex_id < 2 ? pos_a : pos_b;
    vec3 to_eye = camera_position - end_pos;
    vec3 facing = to_eye - dot(to_eye, line_dir) * line_dir;
    facing = dot(facing, facing) < 1e-12 ? line_up_dir : normalize(facing);
    vec3 side = cross(line_dir, facing);
    float half_extent = 0.5 * (hw.y * abs(dot(line_right_dir, side)) + hw.x * abs(dot(line_up_dir, side)));
    float s = (vertex_id & 1) == 0 ? -1.0 : 1.0;
    vec3 p = end_pos + s * half_extent * side;
    vec3 eye_p = (view_matrix * vec4(p, 1.0)).xyz;
    vec3 eye_n = mat3(view_matrix) * normalize(facing * 0.8 + s * side * 0.6);
    vec3 base = focused(texelFetch(color_tex, tc(id_b), 0).rgb, type, role, id_b);
    float lit = light_top_diffuse * max(dot(eye_n, light_top_dir), 0.0) + light_front_diffuse * max(dot(eye_n, light_front_dir), 0.0);
    color = base * (ambient + emission + lit);
    gl_Position = projection_matrix * vec4(eye_p, 1.0);
    return;
  }
  if (ribbon_mode == 1) {
    vec3 end_pos = vertex_id < 3 ? pos_a : pos_b;
    vec3 to_eye = camera_position - end_pos;
    vec3 facing = to_eye - dot(to_eye, line_dir) * line_dir;
    facing = dot(facing, facing) < 1e-12 ? line_up_dir : normalize(facing);
    vec3 side = cross(line_dir, facing);
    float half_extent = 0.5 * (hw.y * abs(dot(line_right_dir, side)) + hw.x * abs(dot(line_up_dir, side)));
    float s = float(vertex_id - 3 * (vertex_id / 3)) - 1.0;
    vec3 p = end_pos + s * half_extent * side;
    vec3 eye_p = (view_matrix * vec4(p, 1.0)).xyz;
    vec3 eye_n = mat3(view_matrix) * (s == 0.0 ? facing : s * side);
    vec3 base = focused(texelFetch(color_tex, tc(id_b), 0).rgb, type, role, id_b);
    color = base * (ambient + emission + direct_lighting(eye_p, eye_n));
    gl_Position = projection_matrix * vec4(eye_p, 1.0);
    return;
  }
  const vec2 signs_array[16] = vec2[](
    vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, 0.0), vec2(0.0, -1.0),
    vec2(0.0, -1.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, 0.0),
    vec2(0.0, 1.0), vec2(-1.0, 0.0), vec2(0.0, 0.0), vec2(1.0, 0.0),
    vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(-1.0, 0.0), vec2(0.0, 0.0));
  vec3 endpoint_pos = vertex_id < 4 ? pos_a : pos_b;
  vec3 closer_pos = dot(camera_position - pos_a, camera_position - pos_a) < dot(camera_position - pos_b, camera_position - pos_b) ? pos_a : pos_b;
  vec3 camera_view_dir = normalize(closer_pos - camera_position);
  vec3 diagonal_dir_border = normalize(hw.x * line_up_dir + hw.y * line_right_dir);
  bool is_vertical_view = abs(dot(camera_view_dir, line_up_dir)) / abs(dot(diagonal_dir_border, line_up_dir)) >
    abs(dot(camera_view_dir, line_right_dir)) / abs(dot(diagonal_dir_border, line_right_dir));
  vec2 signs = signs_array[vertex_id + 8 * int(is_vertical_view)];
  float view_right_sign = sign(dot(-camera_view_dir, line_right_dir));
  float view_top_sign = sign(dot(-camera_view_dir, line_up_dir));
  vec3 horizontal_dir = 0.5 * hw.y * line_right_dir;
  vec3 vertical_dir = 0.5 * hw.x * line_up_dir;
  vec3 pos = endpoint_pos + signs.x * view_right_sign * horizontal_dir + signs.y * view_top_sign * vertical_dir;
  if (vertex_id == 2 || vertex_id == 7)
    pos += (vertex_id == 2 ? -1.0 : 1.0) * line_dir * 0.5 * hw.y;
  vec3 eye_position = (view_matrix * vec4(pos, 1.0)).xyz;
  vec3 eye_normal = (view_matrix * vec4(normalize(pos - endpoint_pos), 0.0)).xyz;
  vec3 color_base = focused(texelFetch(color_tex, tc(id_b), 0).rgb, type, role, id_b);
  color = color_base * (ambient + emission + direct_lighting(eye_position, eye_normal));
  gl_Position = projection_matrix * vec4(eye_position, 1.0);
}`;

const FS = `#version 300 es
precision highp float;
in vec3 color;
out vec4 frag;
void main() { frag = vec4(color, 1.0); }`;

const OPTION_VS = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
precision highp usampler2D;
uniform vec3 light_top_dir;
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform sampler2D position_tex;
uniform sampler2D color_tex;
uniform usampler2D option_tex;
uniform ivec2 range;
uniform int type_mask;
uniform int first_option;
in vec3 in_position;
in vec3 in_normal;
out vec3 color;
ivec2 tc(int id) { return ivec2(id & ${TEX_WIDTH - 1}, id >> 12); }
void main() {
  int id = int(texelFetch(option_tex, tc(first_option + gl_InstanceID), 0).x);
  vec4 pb = texelFetch(position_tex, tc(id), 0);
  uint bits = floatBitsToUint(pb.w);
  int type = int(bits & 15u);
  if (id < range.x || id >= range.y || ((type_mask >> type) & 1) == 0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
  vec2 hw = max(vec2(float((bits >> 9u) & 1023u), float((bits >> 19u) & 1023u)) * 0.005, vec2(0.2, 0.4)) * 1.5;
  vec3 p = pb.xyz - vec3(0.0, 0.0, 0.5 * hw.x / 1.5);
  vec3 pos = p + in_position * vec3(hw.y, hw.y, hw.x);
  vec3 eye_position = (view_matrix * vec4(pos, 1.0)).xyz;
  vec3 eye_normal = normalize(mat3(view_matrix) * in_normal);
  float l = 0.6 * 0.8 * max(dot(eye_normal, light_top_dir), 0.0) + 0.6 * 0.3 * max(dot(eye_normal, vec3(0.6985074, 0.1397015, 0.6985074)), 0.0);
  color = texelFetch(color_tex, tc(id), 0).rgb * (0.3 + 0.25 + l);
  gl_Position = projection_matrix * vec4(eye_position, 1.0);
}`;

function compile(gl: WebGL2RenderingContext, vs: string, fs: string): WebGLProgram {
  const sh = (type: number, src: string) => {
    const s = gl.createShader(type)!;
    gl.shaderSource(s, src);
    gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) {
      const message = gl.getShaderInfoLog(s);
      gl.deleteShader(s);
      throw new Error(message ?? 'shader');
    }
    return s;
  };
  const p = gl.createProgram()!;
  const shaders: WebGLShader[] = [];
  try {
    shaders.push(sh(gl.VERTEX_SHADER, vs));
    shaders.push(sh(gl.FRAGMENT_SHADER, fs));
    shaders.forEach((shader) => gl.attachShader(p, shader));
    gl.linkProgram(p);
    if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p) ?? 'link');
  } catch (error) {
    gl.deleteProgram(p);
    throw error;
  } finally {
    shaders.forEach((shader) => { if (gl.isProgram(p)) gl.detachShader(p, shader); gl.deleteShader(shader); });
  }
  return p;
}

function segmentIndices(corners: number[]) {
  const out = new Uint16Array(BATCH * corners.length);
  for (let i = 0, n = 0; i < BATCH; ++i) for (const c of corners) out[n++] = i * 8 + c;
  return out;
}

export interface DrawState {
  range: [number, number];
  roleMask: number;
  typeMask: number;
  optionMask: number;
  focusMask?: number;
  diffColor?: [number, number, number];
  needsActual?: boolean;
}

export interface FrameStats {
  blocks: number;
  culled: number;
  lodBlocks: number;
  segments: number;
  cpuMs: number;
}

interface Block {
  first: number;
  end: number;
  box: THREE.Box3;
  lod1Start: number;
  lod1End: number;
  lod2Start: number;
  lod2End: number;
}

export class SegmentRenderer {
  private gl: WebGL2RenderingContext;
  private prog: WebGLProgram;
  private optProg: WebGLProgram;
  private vao: WebGLVertexArrayObject;
  private optVao: WebGLVertexArrayObject;
  private ribbonVao: WebGLVertexArrayObject;
  private quadVao: WebGLVertexArrayObject;
  private buffers: (WebGLBuffer | null)[];
  private optIndexCount = 0;
  private u: Record<string, WebGLUniformLocation | null> = {};
  private ou: Record<string, WebGLUniformLocation | null> = {};
  private posTex: WebGLTexture;
  private orientationTex: WebGLTexture;
  private colorTex: WebGLTexture;
  private lod1Tex: WebGLTexture;
  private lod2Tex: WebGLTexture;
  private optTex: WebGLTexture;
  private diffTex: WebGLTexture;
  private hasDiff = false;
  private diffAllocRows = 0;
  private rows = 0;
  private lod1Rows = 0;
  private lod2Rows = 0;
  private optRows = 0;
  private lod1Uploaded = 0;
  private lod2Uploaded = 0;
  private optCount = 0;
  private blocks: Block[] = [];
  private data: PreviewData | null = null;
  private posStage = new Float32Array(STAGE_VERTS * 4);
  private posStageU32 = new Uint32Array(this.posStage.buffer);
  private colorStage = new Uint8Array(STAGE_VERTS * 4);
  private frustum = new THREE.Frustum();
  private vpMat = new THREE.Matrix4();
  private camDir = new THREE.Vector3();
  stats: FrameStats = { blocks: 0, culled: 0, lodBlocks: 0, segments: 0, cpuMs: 0 };
  lodEnabled = true;
  lodPixel = LOD1_PIXEL;

  constructor(private renderer: THREE.WebGLRenderer) {
    const gl = renderer.getContext() as WebGL2RenderingContext;
    this.gl = gl;
    this.prog = compile(gl, SEGMENT_VS, FS);
    this.optProg = compile(gl, OPTION_VS, FS);
    for (const n of ['light_top_dir', 'view_matrix', 'projection_matrix', 'camera_position', 'position_tex', 'color_tex',
      'orientation_tex', 'oriented', 'table_rotary', 'table_ac', 'lod_tex', 'first_instance', 'last_segment', 'lod', 'ribbon_mode', 'range', 'role_mask', 'type_mask', 'radii', 'focus_mask', 'diff_on', 'diff_tex', 'diff_color'])
      this.u[n] = gl.getUniformLocation(this.prog, n);
    for (const n of ['light_top_dir', 'view_matrix', 'projection_matrix', 'position_tex', 'color_tex', 'option_tex', 'range', 'type_mask', 'first_option'])
      this.ou[n] = gl.getUniformLocation(this.optProg, n);

    const vb = gl.createBuffer(), loc = gl.getAttribLocation(this.prog, 'vertex');
    gl.bindBuffer(gl.ARRAY_BUFFER, vb);
    gl.bufferData(gl.ARRAY_BUFFER, segmentIndices([0, 1, 2, 3, 4, 5, 6, 7]), gl.STATIC_DRAW);
    const shape = (corners: number[]) => {
      const vao = gl.createVertexArray()!, ib = gl.createBuffer();
      gl.bindVertexArray(vao);
      gl.bindBuffer(gl.ARRAY_BUFFER, vb);
      gl.enableVertexAttribArray(loc);
      gl.vertexAttribIPointer(loc, 1, gl.UNSIGNED_SHORT, 0, 0);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, ib);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, segmentIndices(corners), gl.STATIC_DRAW);
      return [vao, ib] as const;
    };
    const [vao, ib] = shape([0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5, 0, 5, 6, 0, 6, 1, 5, 4, 7, 5, 7, 6]);
    const [ribbonVao, rib] = shape([0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4]);
    const [quadVao, qib] = shape([0, 1, 3, 0, 3, 2]);
    this.vao = vao;
    this.ribbonVao = ribbonVao;
    this.quadVao = quadVao;

    this.optVao = gl.createVertexArray()!;
    gl.bindVertexArray(this.optVao);
    const oct = new THREE.OctahedronGeometry(0.5, 0);
    oct.computeVertexNormals();
    const ob = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, ob);
    gl.bufferData(gl.ARRAY_BUFFER, oct.getAttribute('position').array as Float32Array, gl.STATIC_DRAW);
    const pl = gl.getAttribLocation(this.optProg, 'in_position');
    gl.enableVertexAttribArray(pl);
    gl.vertexAttribPointer(pl, 3, gl.FLOAT, false, 0, 0);
    const nb = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, nb);
    gl.bufferData(gl.ARRAY_BUFFER, oct.getAttribute('normal').array as Float32Array, gl.STATIC_DRAW);
    const nl = gl.getAttribLocation(this.optProg, 'in_normal');
    gl.enableVertexAttribArray(nl);
    gl.vertexAttribPointer(nl, 3, gl.FLOAT, false, 0, 0);
    this.optIndexCount = oct.getAttribute('position').count;
    this.buffers = [vb, ib, rib, qib, ob, nb];
    gl.bindVertexArray(null);

    this.posTex = gl.createTexture()!;
    this.orientationTex = gl.createTexture()!;
    this.colorTex = gl.createTexture()!;
    this.lod1Tex = gl.createTexture()!;
    this.lod2Tex = gl.createTexture()!;
    this.optTex = gl.createTexture()!;
    this.diffTex = gl.createTexture()!;
    renderer.resetState();
  }

  private alloc(tex: WebGLTexture, internal: number, rows: number) {
    const gl = this.gl;
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texStorage2D(gl.TEXTURE_2D, 1, internal, TEX_WIDTH, rows);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  }

  private growTex(tex: WebGLTexture, internal: number, curRows: number, needCount: number, maxRows: number): { tex: WebGLTexture; rows: number } {
    const needRows = Math.max(1, Math.ceil(needCount / TEX_WIDTH));
    if (needRows <= curRows) return { tex, rows: curRows };
    const gl = this.gl;
    const nextRows = Math.min(maxRows, Math.max(needRows, curRows ? curRows * 2 : 16));
    const nextTex = gl.createTexture()!;
    this.alloc(nextTex, internal, nextRows);
    if (curRows > 0) {
      const fb = gl.createFramebuffer()!;
      gl.bindFramebuffer(gl.READ_FRAMEBUFFER, fb);
      gl.framebufferTexture2D(gl.READ_FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
      gl.bindTexture(gl.TEXTURE_2D, nextTex);
      gl.copyTexSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 0, 0, TEX_WIDTH, curRows);
      gl.bindFramebuffer(gl.READ_FRAMEBUFFER, null);
      gl.deleteFramebuffer(fb);
    }
    gl.deleteTexture(tex);
    return { tex: nextTex, rows: nextRows };
  }

  private upload(tex: WebGLTexture, format: number, type: number, comps: number, src: ArrayBufferView & ArrayLike<number>, from: number, to: number, srcOffset = from) {
    const gl = this.gl;
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    const sub = (a: number, b: number) => (src as unknown as Float32Array).subarray((a - from + srcOffset) * comps, (b - from + srcOffset) * comps);
    let i = from;
    while (i < to) {
      const row = Math.floor(i / TEX_WIDTH), col = i % TEX_WIDTH;
      if (col !== 0 || to - i < TEX_WIDTH) {
        const n = Math.min(TEX_WIDTH - col, to - i);
        gl.texSubImage2D(gl.TEXTURE_2D, 0, col, row, n, 1, format, type, sub(i, i + n));
        i += n;
      } else {
        const rows = Math.floor((to - i) / TEX_WIDTH);
        gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, row, TEX_WIDTH, rows, format, type, sub(i, i + rows * TEX_WIDTH));
        i += rows * TEX_WIDTH;
      }
    }
  }

  clear() {
    const gl = this.gl;
    for (const texture of [this.posTex, this.orientationTex, this.colorTex, this.lod1Tex, this.lod2Tex, this.optTex, this.diffTex]) gl.deleteTexture(texture);
    this.data = null;
    this.blocks = [];
    this.rows = this.lod1Rows = this.lod2Rows = this.optRows = this.diffAllocRows = 0;
    this.lod1Uploaded = this.lod2Uploaded = this.optCount = 0;
  }

  reset(d: PreviewData) {
    const gl = this.gl;
    const limit = gl.getParameter(gl.MAX_TEXTURE_SIZE);
    if (TEX_WIDTH > limit || d.rows > limit) throw new Error('Whoa, this toolpath is too big for your graphics card to draw!');
    this.clear();
    this.data = d;
    this.posTex = gl.createTexture()!;
    this.orientationTex = gl.createTexture()!;
    this.colorTex = gl.createTexture()!;
    this.lod1Tex = gl.createTexture()!;
    this.lod2Tex = gl.createTexture()!;
    this.optTex = gl.createTexture()!;
    this.diffTex = gl.createTexture()!;
    this.hasDiff = false;
    this.rows = d.rows;
    this.alloc(this.posTex, gl.RGBA32F, this.rows);
    this.alloc(this.orientationTex, gl.RGB32F, d.orientation.length ? this.rows : 1);
    this.alloc(this.colorTex, gl.RGBA8, this.rows);
    this.lod1Rows = Math.max(1, Math.min(this.rows, Math.ceil((d.n * 0.36) / TEX_WIDTH)));
    this.lod2Rows = Math.max(1, Math.min(this.rows, Math.ceil((d.n * 0.15) / TEX_WIDTH)));
    this.optRows = Math.max(1, Math.min(this.rows, Math.ceil((d.n * 0.01) / TEX_WIDTH)));
    this.alloc(this.lod1Tex, gl.RG32UI, this.lod1Rows);
    this.alloc(this.lod2Tex, gl.RG32UI, this.lod2Rows);
    this.alloc(this.optTex, gl.R32UI, this.optRows);
    gl.bindTexture(gl.TEXTURE_2D, this.diffTex);
    gl.texStorage2D(gl.TEXTURE_2D, 1, gl.R8UI, 1, 1);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    this.diffAllocRows = 0;
    this.blocks = [];
    this.lod1Uploaded = 0;
    this.lod2Uploaded = 0;
    this.optCount = 0;
    this.renderer.resetState();
  }

  private uploadPackedPositions(d: PreviewData, from: number, to: number) {
    const gl = this.gl, pos = d.pos, hArr = d.height, wArr = d.width, ty = d.type, role = d.role;
    const stage = this.posStage, stageU32 = this.posStageU32;
    let cur = from;
    while (cur < to) {
      const n = Math.min(STAGE_VERTS, to - cur);
      for (let k = 0; k < n; ++k) {
        const i = cur + k, o3 = i * 3, o4 = k * 4;
        stage[o4] = pos[o3];
        stage[o4 + 1] = pos[o3 + 1];
        stage[o4 + 2] = pos[o3 + 2];
        let hq = (hArr[i] * 200 + 0.5) | 0;
        if (hq < 0) hq = 0; else if (hq > 1023) hq = 1023;
        let wq = (wArr[i] * 200 + 0.5) | 0;
        if (wq < 0) wq = 0; else if (wq > 1023) wq = 1023;
        const code = (ty[i] & 15) | ((role[i] & 31) << 4);
        stageU32[o4 + 3] = (0x20000000 | (wq << 19) | (hq << 9) | code) >>> 0;
      }
      this.upload(this.posTex, gl.RGBA, gl.FLOAT, 4, stage, cur, cur + n, 0);
      cur += n;
    }
  }

  addChunk(start: number, count: number) {
    const d = this.data!;
    const gl = this.gl;
    const end = start + count;
    this.uploadPackedPositions(d, start, end);
    if (d.orientation.length) this.upload(this.orientationTex, gl.RGB, gl.FLOAT, 3, d.orientation, start, end);

    const pending = d.pendingGeom;
    if (pending.length) {
      for (const g of pending) {
        const l1Base = this.lod1Uploaded, l2Base = this.lod2Uploaded;
        const l1Pairs = g.lod1.length >> 1, l2Pairs = g.lod2.length >> 1;
        if (l1Pairs) {
          const grown = this.growTex(this.lod1Tex, gl.RG32UI, this.lod1Rows, l1Base + l1Pairs, this.rows);
          this.lod1Tex = grown.tex; this.lod1Rows = grown.rows;
          this.upload(this.lod1Tex, gl.RG_INTEGER, gl.UNSIGNED_INT, 2, g.lod1, l1Base, l1Base + l1Pairs, 0);
          this.lod1Uploaded += l1Pairs;
        }
        if (l2Pairs) {
          const grown = this.growTex(this.lod2Tex, gl.RG32UI, this.lod2Rows, l2Base + l2Pairs, this.rows);
          this.lod2Tex = grown.tex; this.lod2Rows = grown.rows;
          this.upload(this.lod2Tex, gl.RG_INTEGER, gl.UNSIGNED_INT, 2, g.lod2, l2Base, l2Base + l2Pairs, 0);
          this.lod2Uploaded += l2Pairs;
        }
        const numBlocks = g.lod1Blocks.length >> 1;
        for (let bi = 0; bi < numBlocks; ++bi) {
          const b0 = g.start + bi * BLOCK;
          const b1 = Math.min(g.start + g.count, b0 + BLOCK);
          const bo = bi * 7;
          const box = new THREE.Box3(
            new THREE.Vector3(g.blockBoxes[bo], g.blockBoxes[bo + 1], g.blockBoxes[bo + 2]),
            new THREE.Vector3(g.blockBoxes[bo + 3], g.blockBoxes[bo + 4], g.blockBoxes[bo + 5]),
          );
          box.expandByScalar(3 * Math.min(g.blockBoxes[bo + 6], 2));
          this.blocks.push({
            first: Math.max(1, b0),
            end: b1,
            box,
            lod1Start: l1Base + g.lod1Blocks[bi * 2],
            lod1End: l1Base + g.lod1Blocks[bi * 2 + 1],
            lod2Start: l2Base + g.lod2Blocks[bi * 2],
            lod2End: l2Base + g.lod2Blocks[bi * 2 + 1],
          });
        }
      }
      pending.length = 0;
    } else {
      for (let b = start; b < end; b += BLOCK) {
        const e = Math.min(end, b + BLOCK);
        let loX = Infinity, loY = Infinity, loZ = Infinity, hiX = -Infinity, hiY = -Infinity, hiZ = -Infinity, pad = 0;
        for (let s = Math.max(1, b - 1); s < e; ++s) {
          if ((d.type[s] & 0x7f) === MoveType.Noop) continue;
          const o = s * 3;
          const vx = d.pos[o], vy = d.pos[o + 1], vz = d.pos[o + 2];
          if (vx < loX) loX = vx; if (vx > hiX) hiX = vx;
          if (vy < loY) loY = vy; if (vy > hiY) hiY = vy;
          if (vz < loZ) loZ = vz; if (vz > hiZ) hiZ = vz;
          if (d.width[s] > pad) pad = d.width[s];
        }
        const box = new THREE.Box3(new THREE.Vector3(loX, loY, loZ), new THREE.Vector3(hiX, hiY, hiZ));
        box.expandByScalar(3 * Math.min(pad, 2));
        this.blocks.push({ first: Math.max(1, b), end: e, box, lod1Start: 0, lod1End: 0, lod2Start: 0, lod2End: 0 });
      }
    }

    if (d.optionIds.length > this.optCount) {
      const addCount = d.optionIds.length - this.optCount;
      const ids = new Uint32Array(addCount);
      for (let k = 0; k < addCount; ++k) ids[k] = d.optionIds[this.optCount + k];
      const grown = this.growTex(this.optTex, gl.R32UI, this.optRows, d.optionIds.length, this.rows);
      this.optTex = grown.tex; this.optRows = grown.rows;
      this.upload(this.optTex, gl.RED_INTEGER, gl.UNSIGNED_INT, 1, ids, this.optCount, d.optionIds.length, 0);
      this.optCount = d.optionIds.length;
    }
    this.renderer.resetState();
  }

  updatePositions() {
    const d = this.data;
    if (!d || !d.loaded) return;
    this.uploadPackedPositions(d, 0, d.loaded);
    for (const blk of this.blocks) {
      let loX = Infinity, loY = Infinity, loZ = Infinity, hiX = -Infinity, hiY = -Infinity, hiZ = -Infinity, pad = 0;
      for (let s = Math.max(1, blk.first - 1); s < blk.end; ++s) {
        if ((d.type[s] & 0x7f) === MoveType.Noop) continue;
        const o = s * 3;
        const vx = d.pos[o], vy = d.pos[o + 1], vz = d.pos[o + 2];
        if (vx < loX) loX = vx; if (vx > hiX) hiX = vx;
        if (vy < loY) loY = vy; if (vy > hiY) hiY = vy;
        if (vz < loZ) loZ = vz; if (vz > hiZ) hiZ = vz;
        if (d.width[s] > pad) pad = d.width[s];
      }
      blk.box.min.set(loX, loY, loZ);
      blk.box.max.set(hiX, hiY, hiZ);
      blk.box.expandByScalar(3 * Math.min(pad, 2));
    }
    this.renderer.resetState();
  }

  setDiff(flags: Uint8Array | null) {
    const gl = this.gl;
    this.hasDiff = !!flags && !!this.data;
    if (!this.hasDiff) return;
    if (this.diffAllocRows < this.rows) {
      gl.deleteTexture(this.diffTex);
      this.diffTex = gl.createTexture()!;
      this.alloc(this.diffTex, gl.R8UI, this.rows);
      this.diffAllocRows = this.rows;
    }
    this.upload(this.diffTex, gl.RED_INTEGER, gl.UNSIGNED_BYTE, 1, flags!, 0, Math.min(flags!.length, this.data!.n));
    this.renderer.resetState();
  }

  recolorRange(ctx: ColorContext, from: number, to: number) {
    const d = this.data;
    if (!d || from >= to) return;
    const gl = this.gl, stage = this.colorStage;
    let cur = from;
    while (cur < to) {
      const n = Math.min(STAGE_VERTS, to - cur);
      colorVertices(d, ctx, stage, cur, cur + n, 0);
      this.upload(this.colorTex, gl.RGBA, gl.UNSIGNED_BYTE, 4, stage, cur, cur + n, 0);
      cur += n;
    }
    this.renderer.resetState();
  }

  pick(ray: THREE.Ray, state: DrawState, tolerance: number): number | null {
    const d = this.data;
    if (!d) return null;
    const point = new THREE.Vector3(), a = new THREE.Vector3(), b = new THREE.Vector3(), onRay = new THREE.Vector3();
    const candidates: { block: Block; near: number }[] = [];
    for (const block of this.blocks) {
      if (block.end <= state.range[0] || block.first >= state.range[1]) continue;
      const box = block.box.clone().expandByScalar(tolerance);
      if (box.containsPoint(ray.origin)) candidates.push({ block, near: 0 });
      else if (ray.intersectBox(box, point)) candidates.push({ block, near: point.distanceTo(ray.origin) });
    }
    candidates.sort((a, b) => a.near - b.near);
    let best: number | null = null, depth = Infinity;
    for (const { block, near } of candidates) {
      if (near > depth + tolerance) break;
      for (let i = Math.max(2, block.first, state.range[0]); i < Math.min(block.end, state.range[1], d.loaded); ++i) {
        const type = d.type[i] & 0x7f;
        if (!(state.typeMask & (1 << type)) || (type === MoveType.Extrude && !(state.roleMask & (1 << d.role[i])))) continue;
        a.fromArray(d.pos, (i - 1) * 3); b.fromArray(d.pos, i * 3);
        const radius = tolerance + (type === MoveType.Extrude ? d.width[i] / 2 : TRAVEL_RADIUS);
        if (ray.distanceSqToSegment(a, b, onRay, point) > radius * radius) continue;
        const distance = onRay.distanceTo(ray.origin);
        if (distance < depth) { best = i; depth = distance; }
      }
    }
    return best;
  }

  render(camera: THREE.PerspectiveCamera | THREE.OrthographicCamera, state: DrawState, viewportHeight: number) {
    const d = this.data;
    if (!d || !this.blocks.length) return;
    const t0 = performance.now();
    const gl = this.gl;
    gl.useProgram(this.prog);
    gl.bindVertexArray(this.vao);
    gl.enable(gl.DEPTH_TEST);
    gl.depthFunc(gl.LEQUAL);
    gl.depthMask(true);
    gl.disable(gl.BLEND);
    gl.disable(gl.CULL_FACE);
    const u = this.u;
    gl.uniformMatrix4fv(u.view_matrix, false, camera.matrixWorldInverse.elements);
    gl.uniformMatrix4fv(u.projection_matrix, false, camera.projectionMatrix.elements);
    gl.uniform3f(u.camera_position, camera.position.x, camera.position.y, camera.position.z);
    gl.uniform3f(u.light_top_dir, -0.4574957, 0.4574957, 0.7624929);
    gl.uniform2i(u.range, state.range[0], state.range[1]);
    gl.uniform1i(u.role_mask, state.roleMask);
    gl.uniform1i(u.type_mask, state.typeMask);
    gl.uniform2f(u.radii, TRAVEL_RADIUS, WIPE_RADIUS);
    gl.uniform1i(u.focus_mask, state.focusMask ?? -1);
    const diff = this.hasDiff && !!state.diffColor;
    gl.uniform1i(u.diff_on, diff ? 1 : 0);
    if (diff) gl.uniform3f(u.diff_color, ...state.diffColor!);
    const bind = (unit: number, tex: WebGLTexture, loc: WebGLUniformLocation | null) => {
      gl.activeTexture(gl.TEXTURE0 + unit);
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.uniform1i(loc, unit);
    };
    bind(0, this.posTex, u.position_tex);
    bind(2, this.colorTex, u.color_tex);
    bind(3, this.lod1Tex, u.lod_tex);
    bind(6, this.orientationTex, u.orientation_tex);
    gl.uniform1i(u.oriented, d.orientation.length ? 1 : 0);
    gl.uniform1i(u.table_rotary, d.header?.tableRotary ? 1 : 0);
    gl.uniform1i(u.table_ac, d.header?.tableAC ? 1 : 0);
    bind(5, this.diffTex, u.diff_tex);

    this.vpMat.multiplyMatrices(camera.projectionMatrix, camera.matrixWorldInverse);
    this.frustum.setFromProjectionMatrix(this.vpMat);
    const isOrtho = camera instanceof THREE.OrthographicCamera;
    const orthoPx = isOrtho ? (camera.top - camera.bottom) / camera.zoom / Math.max(1, viewportHeight) : 0;
    const k = !isOrtho ? (2 * Math.tan((camera.fov * Math.PI) / 360)) / Math.max(1, viewportHeight) : 0;
    const [r0, r1] = state.range;
    const stats: FrameStats = { blocks: 0, culled: 0, lodBlocks: 0, segments: 0, cpuMs: 0 };
    const allowLod = this.lodEnabled && !state.needsActual && this.lod1Uploaded > 0;
    let curLodTex = 1;
    let curLod = 0, curRibbon = 0;
    gl.uniform1i(u.lod, 0);
    gl.uniform1i(u.ribbon_mode, 0);
    const order = camera.getWorldDirection(this.camDir).z < -0.3 ? -1 : 1;
    const n = this.blocks.length;

    let batchActive = false;
    let batchRibbon = 0, batchLod = 0, batchFirst = 0, batchEnd = 0;
    const flushBatch = () => {
      if (!batchActive) return;
      if (batchRibbon !== curRibbon) {
        gl.bindVertexArray(batchRibbon === 2 ? this.quadVao : batchRibbon === 1 ? this.ribbonVao : this.vao);
        gl.uniform1i(u.ribbon_mode, batchRibbon);
        curRibbon = batchRibbon;
      }
      const lodOn = batchLod > 0 ? 1 : 0;
      if (lodOn !== curLod) {
        gl.uniform1i(u.lod, lodOn);
        curLod = lodOn;
      }
      if (batchLod > 0 && batchLod !== curLodTex) {
        gl.activeTexture(gl.TEXTURE3);
        gl.bindTexture(gl.TEXTURE_2D, batchLod === 2 ? this.lod2Tex : this.lod1Tex);
        curLodTex = batchLod;
      }
      const cnt = batchEnd - batchFirst;
      const per = batchRibbon === 2 ? 6 : batchRibbon === 1 ? 12 : 24;
      gl.uniform1i(u.first_instance, batchFirst);
      gl.uniform1i(u.last_segment, batchEnd);
      gl.drawElementsInstanced(gl.TRIANGLES, per * Math.min(cnt, BATCH), gl.UNSIGNED_SHORT, 0, Math.ceil(cnt / BATCH));
      stats.segments += cnt;
      batchActive = false;
    };

    const MAX_BATCH_INSTANCES = 524288;
    for (let j = 0; j < n; ++j) {
      const bi = order > 0 ? j : n - 1 - j;
      const b = this.blocks[bi];
      const s0 = Math.max(b.first, r0), s1 = Math.min(b.end, r1);
      if (s0 >= s1) { flushBatch(); continue; }
      if (!this.frustum.intersectsBox(b.box)) { ++stats.culled; flushBatch(); continue; }
      ++stats.blocks;
      const px = isOrtho ? orthoPx : b.box.distanceToPoint(camera.position) * k;
      const fullBlock = s0 === b.first && s1 === b.end;
      const useLod2 = allowLod && fullBlock && px >= LOD2_PIXEL && b.lod2End > b.lod2Start;
      const useLod1 = !useLod2 && allowLod && fullBlock && px >= LOD0_PIXEL && b.lod1End > b.lod1Start;
      const lodTier = useLod2 ? 2 : useLod1 ? 1 : 0;
      const ribbon = useLod2 ? 2 : (this.lodEnabled && px >= this.lodPixel) ? 1 : 0;
      const first = useLod2 ? b.lod2Start : useLod1 ? b.lod1Start : s0;
      const end = useLod2 ? b.lod2End : useLod1 ? b.lod1End : s1;
      if (lodTier > 0 || ribbon > 0) ++stats.lodBlocks;
      if (end <= first) continue;
      if (batchActive && batchRibbon === ribbon && batchLod === lodTier) {
        if (order > 0 && first === batchEnd && end - batchFirst <= MAX_BATCH_INSTANCES) {
          batchEnd = end;
          continue;
        }
        if (order < 0 && end === batchFirst && batchEnd - first <= MAX_BATCH_INSTANCES) {
          batchFirst = first;
          continue;
        }
      }
      flushBatch();
      batchActive = true;
      batchRibbon = ribbon;
      batchLod = lodTier;
      batchFirst = first;
      batchEnd = end;
    }
    flushBatch();

    if (this.optCount && state.optionMask) {
      const ids = d.optionIds;
      const nOpt = Math.min(this.optCount, ids.length);
      let lo = 0, hi = nOpt;
      while (lo < hi) {
        const mid = (lo + hi) >> 1;
        if (ids[mid] < r0) lo = mid + 1; else hi = mid;
      }
      const o0 = lo;
      hi = nOpt;
      while (lo < hi) {
        const mid = (lo + hi) >> 1;
        if (ids[mid] < r1) lo = mid + 1; else hi = mid;
      }
      const oCount = lo - o0;
      if (oCount > 0) {
        gl.useProgram(this.optProg);
        gl.bindVertexArray(this.optVao);
        const o = this.ou;
        gl.uniformMatrix4fv(o.view_matrix, false, camera.matrixWorldInverse.elements);
        gl.uniformMatrix4fv(o.projection_matrix, false, camera.projectionMatrix.elements);
        gl.uniform3f(o.light_top_dir, -0.4574957, 0.4574957, 0.7624929);
        gl.uniform2i(o.range, state.range[0], state.range[1]);
        gl.uniform1i(o.type_mask, state.optionMask);
        gl.uniform1i(o.first_option, o0);
        bind(0, this.posTex, o.position_tex);
        bind(2, this.colorTex, o.color_tex);
        gl.activeTexture(gl.TEXTURE4);
        gl.bindTexture(gl.TEXTURE_2D, this.optTex);
        gl.uniform1i(o.option_tex, 4);
        gl.drawArraysInstanced(gl.TRIANGLES, 0, this.optIndexCount, oCount);
      }
    }
    gl.bindVertexArray(null);
    this.renderer.resetState();
    stats.cpuMs = performance.now() - t0;
    this.stats = stats;
  }

  gpuBytes(): number {
    const d = this.data;
    if (!d) return 0;
    return this.rows * TEX_WIDTH * (16 + 4 + (d.orientation.length ? 12 : 0)) +
      this.lod1Rows * TEX_WIDTH * 8 +
      this.lod2Rows * TEX_WIDTH * 8 +
      this.optRows * TEX_WIDTH * 4 +
      this.diffAllocRows * TEX_WIDTH;
  }

  dispose() {
    const gl = this.gl;
    this.clear();
    for (const vao of [this.vao, this.optVao, this.ribbonVao, this.quadVao]) gl.deleteVertexArray(vao);
    for (const buffer of this.buffers) gl.deleteBuffer(buffer);
    gl.deleteProgram(this.prog);
    gl.deleteProgram(this.optProg);
  }
}
