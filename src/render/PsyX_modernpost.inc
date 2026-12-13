/* Screen-space ambient occlusion, bloom and the world's final grade (tone
 * curve and output dither) over the finished 3D world. Included by
 * PsyX_render.cpp after PsyX_volfog_post.inc; shares its depth decoding
 * (z = d * 262144 - 64, view units = 1/256 m) and its GL state rules.
 *
 * With post_hdr the passes compose into a half-float copy of the world
 * instead of the 8-bit scene target, and the grade writes it back once,
 * dithered, before OT2 (text, fades, menus): eight-bit rounding after every
 * multiply was what turned the fog's and the shadows' gradients into bands. */

int g_PsyX_Ssao            = 0;
float g_PsyX_SsaoStrength  = 0.7f;
float g_PsyX_SsaoRadius    = 0.6f;
int g_PsyX_Bloom           = 0;
float g_PsyX_BloomStrength = 0.5f;
float g_PsyX_BloomThreshold = 0.55f;
int g_PsyX_PostHdr         = 0;
int g_PsyX_PostDither      = 0;

/* tonemap = 4: the world's curve, here, before OT2; the final pass leaves it alone. */
#define MP_TONEMAP_WORLD 4

#if PSYX_HAS_POSTPROCESS

#define MP_VERT \
	"varying vec2 v_uv;\n" \
	"#ifdef VERTEX\n" \
	"void main() {\n" \
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n" \
	"	v_uv = (p + 1.0) * 0.5;\n" \
	"	gl_Position = vec4(p, 0.0, 1.0);\n" \
	"}\n" \
	"#else\n"

#define MP_VIEW \
	"uniform vec4 u_ortho;\n" \
	"uniform vec4 u_vp;\n" \
	"uniform vec3 u_proj;\n" \
	"vec3 viewAt(vec2 uv, float z) {\n" \
	"	vec2 f = (uv - u_vp.xy) / u_vp.zw;\n" \
	"	float sx = mix(u_ortho.x, u_ortho.y, f.x);\n" \
	"	float sy = mix(u_ortho.z, u_ortho.w, 1.0 - f.y);\n" \
	"	return vec3((sx - u_proj.x) * z / u_proj.z, (sy - u_proj.y) * z / u_proj.z, z);\n" \
	"}\n" \
	"bool inVp(vec2 uv) { vec2 f = (uv - u_vp.xy) / u_vp.zw; return all(greaterThanEqual(f, vec2(0.0))) && all(lessThanEqual(f, vec2(1.0))); }\n" \
	"vec2 octEnc(vec3 n) {\n" \
	"	n /= abs(n.x) + abs(n.y) + abs(n.z);\n" \
	"	vec2 s = vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);\n" \
	"	return n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * s;\n" \
	"}\n"

#define MP_DEPTH \
	"uniform sampler2D s_dep;\n" \
	"float zAt(vec2 uv) { float d = textureLod(s_dep, uv, 0.0).r; return d > 0.9999 ? 1e7 : max(d * 262144.0 - 64.0, 1.0); }\n" \
	MP_VIEW

/* View depth at half size, read by the occlusion pass: its taps scatter, and a
 * quarter of the texels in a float the cache keeps close costs less than the
 * multisample-resolved depth decoded at every tap. */
static const char* s_mpZSrc =
	MP_VERT
	MP_DEPTH
	"void main() { fragColor = vec4(inVp(v_uv) ? zAt(v_uv) : 1e7); }\n"
	"#endif\n";

/* Occlusion from the horizons of a few screen slices, with no surface normal.
 *
 * The world's depth is not per-pixel exact: PGXP writes a depth linear in view
 * Z at each vertex and the rasteriser spreads it linearly across the screen,
 * so every triangle is a flat chord of its real, curved depth, and every edge
 * between two triangles is a crease that is not in the geometry. A normal
 * taken from neighbouring depths changes from one triangle to the next, and
 * the old pass drew the meshes' tessellation as dark stripes and terraces.
 *
 * Here each slice through the pixel finds the highest horizon on either side
 * (as the cosine to the eye) and occludes by how far the two fall short of a
 * straight line: a plane at any tilt, chord or not, leaves exactly pi between
 * them, so only a real fold darkens; the bias absorbs the few degrees a chord
 * kink adds. Samples off the frame carry no information (the band along the
 * bottom was the clamped edge row read as a wall), and the occlusion fades
 * out as the world radius shrinks to a few pixels instead of stopping. It also
 * fades from 8 to 18 m: far floors there are stock primitives drawn at one
 * depth per primitive, whose steps read as terraces, and the fog covers that
 * range anyway. */
static const char* s_mpAoSrc =
	MP_VERT
	"uniform sampler2D s_z;\n"
	"float zAt(vec2 uv) { return textureLod(s_z, uv, 0.0).r; }\n"
	MP_VIEW
	"uniform vec4 u_ao;\n"     /* radius in view units, intensity, noise frame offset, horizon bias */
	"const float PI = 3.14159265;\n"
	"float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }\n"
	"void main() {\n"
	"	if (!inVp(v_uv)) { fragColor = vec4(1.0, 1e6, 0.0, 0.0); return; }\n"
	"	float z = zAt(v_uv);\n"
	"	if (z > 1e6) { fragColor = vec4(1.0, 1e6, 0.0, 0.0); return; }\n"
	"	vec3 P = viewAt(v_uv, z);\n"
	"	vec2 px = 1.0 / vec2(textureSize(s_z, 0));\n"
	/* The normal only steers the blur that follows; the nearer neighbour on
	 * each axis keeps it off the other side of a silhouette. */
	"	vec2 uR = v_uv + vec2(px.x, 0.0), uL = v_uv - vec2(px.x, 0.0);\n"
	"	vec2 uU = v_uv + vec2(0.0, px.y), uD = v_uv - vec2(0.0, px.y);\n"
	"	vec3 pR = viewAt(uR, zAt(uR)), pL = viewAt(uL, zAt(uL));\n"
	"	vec3 pU = viewAt(uU, zAt(uU)), pD = viewAt(uD, zAt(uD));\n"
	"	vec3 ddx = (abs(pR.z - z) < abs(pL.z - z)) ? pR - P : P - pL;\n"
	"	vec3 ddy = (abs(pU.z - z) < abs(pD.z - z)) ? pU - P : P - pD;\n"
	"	vec3 n = normalize(cross(ddx, ddy));\n"
	"	if (dot(n, P) > 0.0) n = -n;\n"
	"	float R = u_ao.x;\n"
	"	float rS = R * u_proj.z / z;\n"
	"	vec2 rUv = min(vec2(rS / abs(u_ortho.y - u_ortho.x) * u_vp.z, rS / abs(u_ortho.w - u_ortho.z) * u_vp.w), vec2(0.25));\n"
	"	float rPx = min(rUv.x / px.x, rUv.y / px.y);\n"
	"	float fade = smoothstep(1.0, 4.0, rPx) * (1.0 - smoothstep(2048.0, 4608.0, z));\n"
	"	float occ = 0.0;\n"
	"	if (fade > 0.0) {\n"
	"		vec3 V = -normalize(P);\n"
	"		float rot = ign(gl_FragCoord.xy + u_ao.z);\n"
	"		float jit = ign(gl_FragCoord.yx + vec2(17.0, 43.0) + u_ao.z);\n"
	"		float tMin = 1.0 / rPx;\n"
	"		const int ND = 2;\n"
	"		const int NS = 6;\n"
	"		for (int k = 0; k < ND; k++) {\n"
	"			float a = (float(k) + rot) * (PI / float(ND));\n"
	"			vec2 dir = vec2(cos(a), sin(a)) * rUv;\n"
	"			float c0 = -2.0, c1 = -2.0;\n"
	"			for (int s = 0; s < 2; s++) {\n"
	"				vec2 sd = (s == 0) ? dir : -dir;\n"
	"				float base = -2.0, h = -2.0;\n"
	"				for (int i = 0; i < NS; i++) {\n"
	"					float t = max((float(i) + jit) / float(NS), tMin);\n"
	"					vec2 uv = v_uv + sd * t;\n"
	"					if (!inVp(uv)) break;\n"
	"					float zs = zAt(uv);\n"
	"					if (zs > 1e6) continue;\n"
	"					vec3 v = viewAt(uv, zs) - P;\n"
	"					float L = length(v);\n"
	"					float w = 1.0 - smoothstep(0.5 * R, R, L);\n"
	"					if (w <= 0.0) continue;\n"
	"					float cs = dot(v, V) / max(L, 1e-3);\n"
	"					if (base < -1.5) { base = cs; h = cs; }\n"
	"					else h = max(h, mix(base, cs, w));\n"
	"				}\n"
	"				if (s == 0) c0 = h; else c1 = h;\n"
	"			}\n"
	"			if (c0 < -1.5 && c1 < -1.5) continue;\n"
	"			if (c0 < -1.5) c0 = -c1;\n"
	"			if (c1 < -1.5) c1 = -c0;\n"
	"			float th = acos(clamp(c0, -1.0, 1.0)) + acos(clamp(c1, -1.0, 1.0));\n"
	"			occ += max(PI - th - u_ao.w, 0.0) / (PI - u_ao.w);\n"
	"		}\n"
	"		occ *= fade / float(ND);\n"
	"	}\n"
	"	fragColor = vec4(clamp(1.0 - occ * u_ao.y, 0.0, 1.0), z, octEnc(n));\n"
	"}\n"
	"#endif\n";

/* One axis of a 9-tap blur of the half-size occlusion that stays on its
 * surface: a tap counts by how near its depth is and how alike its normal. */
static const char* s_mpAoBlurSrc =
	MP_VERT
	"uniform sampler2D s_ao;\n"
	"uniform vec2 u_step;\n"
	"vec3 octDec(vec2 e) {\n"
	"	vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));\n"
	"	if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);\n"
	"	return normalize(n);\n"
	"}\n"
	"void main() {\n"
	"	vec4 c = textureLod(s_ao, v_uv, 0.0);\n"
	"	if (c.y > 1e5) { fragColor = c; return; }\n"
	"	vec3 nc = octDec(c.zw);\n"
	"	float tol = 0.02 * c.y + 4.0;\n"
	"	float acc = c.x, wsum = 1.0;\n"
	"	for (int i = 1; i <= 4; i++) {\n"
	"		float g = exp(-float(i * i) / 10.0);\n"
	"		for (int s = -1; s <= 1; s += 2) {\n"
	"			vec4 t = textureLod(s_ao, v_uv + u_step * float(i * s), 0.0);\n"
	"			if (t.y > 1e5) continue;\n"
	"			float wn = max(dot(nc, octDec(t.zw)), 0.0);\n"
	"			wn *= wn; wn *= wn; wn *= wn;\n"
	"			float w = g * exp(-abs(t.y - c.y) / tol) * wn;\n"
	"			acc += t.x * w;\n"
	"			wsum += w;\n"
	"		}\n"
	"	}\n"
	"	fragColor = vec4(acc / wsum, c.yzw);\n"
	"}\n"
	"#endif\n";

/* Up to full size: the four half-size texels around a pixel, each weighed by
 * how close the depth it was computed at is to this pixel's own, multiplied
 * into the scene (or shown alone for QA). */
static const char* s_mpAoCompSrc =
	MP_VERT
	MP_DEPTH
	"uniform sampler2D s_ao;\n"
	"uniform vec2 u_half;\n"
	"void main() {\n"
	"	if (!inVp(v_uv)) { fragColor = vec4(1.0); return; }\n"
	"	float z0 = zAt(v_uv);\n"
	"	if (z0 > 1e6) { fragColor = vec4(1.0); return; }\n"
	"	vec2 hp = v_uv * u_half - 0.5;\n"
	"	vec2 b = floor(hp);\n"
	"	vec2 fr = hp - b;\n"
	"	float acc = 0.0, wsum = 0.0, best = 1.0, bestDz = 1e30;\n"
	"	float tol = 0.02 * z0 + 4.0;\n"
	"	for (int i = 0; i < 4; i++) {\n"
	"		vec2 o = vec2(float(i & 1), float(i >> 1));\n"
	"		vec4 s = textureLod(s_ao, (b + o + 0.5) / u_half, 0.0);\n"
	"		float dz = abs(s.y - z0);\n"
	"		float bw = (o.x > 0.5 ? fr.x : 1.0 - fr.x) * (o.y > 0.5 ? fr.y : 1.0 - fr.y);\n"
	"		float w = bw * exp(-dz / tol);\n"
	"		acc += s.x * w;\n"
	"		wsum += w;\n"
	"		if (dz < bestDz) { bestDz = dz; best = s.x; }\n"
	"	}\n"
	"	fragColor = vec4(vec3(wsum > 1e-3 ? acc / wsum : best), 1.0);\n"
	"}\n"
	"#endif\n";

/* mode 0: bright-pass downsample; 1: separable blur along u_dir; 2: plain
 * downsample; 3: add the glow back. u_lin: the source holds display values
 * and the glow is made in linear light (threshold already linear), for the
 * grade to add before its curve. */
static const char* s_mpBloomSrc =
	MP_VERT
	"uniform sampler2D s_src;\n"
	"uniform sampler2D s_src2;\n"
	"uniform vec2 u_texel;\n"
	"uniform vec2 u_dir;\n"
	"uniform vec3 u_p;\n"     /* threshold, strength, mode */
	"uniform float u_lin;\n"
	"vec3 bright(vec3 c) {\n"
	"	if (u_lin > 0.5) c = pow(max(c, vec3(0.0)), vec3(2.2));\n"
	"	float l = max(c.r, max(c.g, c.b));\n"
	"	float k = (u_lin > 0.5) ? max(0.5 * u_p.x, 1e-3) : 0.2;\n"
	"	float s = clamp(l - u_p.x + k, 0.0, 2.0 * k);\n"
	"	s = s * s / (4.0 * k + 1e-5);\n"
	"	return c * (max(l - u_p.x, s) / max(l, 1e-4));\n"
	"}\n"
	"void main() {\n"
	"	int mode = int(u_p.z + 0.5);\n"
	"	if (mode == 0) {\n"
	"		vec3 a = bright(texture2D(s_src, v_uv + u_texel * vec2(-0.5, -0.5)).rgb);\n"
	"		vec3 b = bright(texture2D(s_src, v_uv + u_texel * vec2( 0.5, -0.5)).rgb);\n"
	"		vec3 c = bright(texture2D(s_src, v_uv + u_texel * vec2(-0.5,  0.5)).rgb);\n"
	"		vec3 d = bright(texture2D(s_src, v_uv + u_texel * vec2( 0.5,  0.5)).rgb);\n"
	"		fragColor = vec4((a + b + c + d) * 0.25, 1.0);\n"
	"	} else if (mode == 1) {\n"
	"		vec3 r = texture2D(s_src, v_uv).rgb * 0.2270270;\n"
	"		r += (texture2D(s_src, v_uv + u_dir * u_texel * 1.3846154).rgb + texture2D(s_src, v_uv - u_dir * u_texel * 1.3846154).rgb) * 0.3162162;\n"
	"		r += (texture2D(s_src, v_uv + u_dir * u_texel * 3.2307692).rgb + texture2D(s_src, v_uv - u_dir * u_texel * 3.2307692).rgb) * 0.0702703;\n"
	"		fragColor = vec4(r, 1.0);\n"
	"	} else if (mode == 2) {\n"
	"		vec3 r = texture2D(s_src, v_uv + u_texel * vec2(-0.5, -0.5)).rgb + texture2D(s_src, v_uv + u_texel * vec2(0.5, -0.5)).rgb\n"
	"		       + texture2D(s_src, v_uv + u_texel * vec2(-0.5, 0.5)).rgb + texture2D(s_src, v_uv + u_texel * vec2(0.5, 0.5)).rgb;\n"
	"		fragColor = vec4(r * 0.25, 1.0);\n"
	"	} else {\n"
	"		vec3 g = texture2D(s_src, v_uv).rgb * 0.55 + texture2D(s_src2, v_uv).rgb * 0.75;\n"
	"		fragColor = vec4(g * u_p.y, 1.0);\n"
	"	}\n"
	"}\n"
	"#endif\n";

/* The world's last step before OT2: to linear light, the bloom added, an
 * optional shoulder that rolls what goes past white into it instead of
 * clipping (identity below the knee, so the shadows and the fog keep their
 * art), back to display values and a triangular dither of one 8-bit step
 * from two interleaved-gradient noises, so the 8-bit target gets the
 * gradient's average instead of its bands. */
static const char* s_mpGradeSrc =
	MP_VERT
	"uniform sampler2D s_src;\n"
	"uniform sampler2D s_b1;\n"
	"uniform sampler2D s_b2;\n"
	"uniform vec4 u_g;\n"      /* bloom strength (0 = none), shoulder mix, knee, dither */
	"uniform float u_frame;\n"
	"float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }\n"
	"vec3 shoulder(vec3 x, float k) {\n"
	"	vec3 o = k + (1.0 - k) * (1.0 - exp(-(x - k) / (1.0 - k)));\n"
	"	return mix(x, o, step(vec3(k), x));\n"
	"}\n"
	"void main() {\n"
	"	vec3 lin = pow(max(textureLod(s_src, v_uv, 0.0).rgb, vec3(0.0)), vec3(2.2));\n"
	"	if (u_g.x > 0.0)\n"
	"		lin += (textureLod(s_b1, v_uv, 0.0).rgb * 0.55 + textureLod(s_b2, v_uv, 0.0).rgb * 0.75) * u_g.x;\n"
	"	if (u_g.y > 0.0) lin = mix(lin, shoulder(lin, u_g.z), u_g.y);\n"
	"	vec3 o = pow(clamp(lin, 0.0, 1.0), vec3(1.0 / 2.2));\n"
	"	if (u_g.w > 0.0) {\n"
	"		vec2 p = gl_FragCoord.xy + 5.588238 * u_frame;\n"
	"		o += (ign(p) + ign(p + vec2(47.0, 17.0)) - 1.0) / 255.0;\n"
	"	}\n"
	"	fragColor = vec4(o, 1.0);\n"
	"}\n"
	"#endif\n";

#define MP_LEVELS 2

enum { MPAO_ORTHO, MPAO_VP, MPAO_PROJ, MPAO_AO, MPAO_COUNT };
enum { MPC_ORTHO, MPC_VP, MPC_PROJ, MPC_HALF, MPC_COUNT };
static ShaderID s_mpZ = (ShaderID)-1, s_mpAo = (ShaderID)-1, s_mpAoBlur = (ShaderID)-1, s_mpAoComp = (ShaderID)-1, s_mpBloom = (ShaderID)-1,
                s_mpGrade = (ShaderID)-1;
static int      s_mpFailed = 0;
static GLint    s_mpZLoc, s_mpAoLoc[MPAO_COUNT], s_mpAoCompLoc[MPC_COUNT], s_mpAoBlurStep, s_mpBloomLoc[4], s_mpGradeLoc[2];

static int      s_mpW = 0, s_mpH = 0;
static GLuint   s_mpDepthFBO = 0, s_mpDepthTex = 0;
static GLuint   s_mpAoFBO[2], s_mpAoTex[2];
static GLuint   s_mpZFBO = 0, s_mpZTex = 0;
static int      s_mpAoW = 0, s_mpAoH = 0;
static GLuint   s_mpCopyFBO = 0, s_mpCopyTex = 0;
static GLuint   s_mpHdrFBO = 0, s_mpHdrTex = 0;
static GLuint   s_mpBlmFBO[1 + MP_LEVELS * 2], s_mpBlmTex[1 + MP_LEVELS * 2];
static int      s_mpBlmW[1 + MP_LEVELS * 2], s_mpBlmH[1 + MP_LEVELS * 2];

/* This frame's chain: depth resolved once for every pass, the world copied
 * into the half-float target, the bloom left for the grade to add. */
static int      s_mpDepthOk = 0, s_mpHdrOn = 0, s_mpBloomPending = 0;
static unsigned s_mpFrame = 0;
static int      s_mpAoView = -1;

static GLuint GR_PostTarget(void)
{
	return s_mpHdrOn ? s_mpHdrFBO : g_internalFBO;
}

static GLuint GR_PostSharedDepth(int w, int h)
{
	return (s_mpDepthOk && s_mpW == w && s_mpH == h) ? s_mpDepthTex : 0;
}

static void GR_MpDestroyTargets(void)
{
	int i;

	if (s_mpDepthFBO) { glDeleteFramebuffers(1, &s_mpDepthFBO); glDeleteTextures(1, &s_mpDepthTex); }
	for (i = 0; i < 2; i++)
		if (s_mpAoFBO[i]) { glDeleteFramebuffers(1, &s_mpAoFBO[i]); glDeleteTextures(1, &s_mpAoTex[i]); }
	if (s_mpZFBO)     { glDeleteFramebuffers(1, &s_mpZFBO);     glDeleteTextures(1, &s_mpZTex); }
	if (s_mpCopyFBO)  { glDeleteFramebuffers(1, &s_mpCopyFBO);  glDeleteTextures(1, &s_mpCopyTex); }
	if (s_mpHdrFBO)   { glDeleteFramebuffers(1, &s_mpHdrFBO);   glDeleteTextures(1, &s_mpHdrTex); }
	for (i = 0; i < 1 + MP_LEVELS * 2; i++)
		if (s_mpBlmFBO[i]) { glDeleteFramebuffers(1, &s_mpBlmFBO[i]); glDeleteTextures(1, &s_mpBlmTex[i]); }
	s_mpDepthFBO = s_mpDepthTex = s_mpZFBO = s_mpZTex = s_mpCopyFBO = s_mpCopyTex = s_mpHdrFBO = s_mpHdrTex = 0;
	memset(s_mpAoFBO, 0, sizeof(s_mpAoFBO));
	memset(s_mpAoTex, 0, sizeof(s_mpAoTex));
	memset(s_mpBlmFBO, 0, sizeof(s_mpBlmFBO));
	memset(s_mpBlmTex, 0, sizeof(s_mpBlmTex));
	s_mpW = s_mpH = 0;
	s_mpDepthOk = s_mpHdrOn = s_mpBloomPending = 0;
}

static GLuint GR_MpColorTarget(GLuint* tex, int w, int h, GLenum internalFmt, GLenum fmt, GLenum type, GLenum filter)
{
	GLuint fbo;

	glGenFramebuffers(1, &fbo);
	glGenTextures(1, tex);
	glBindTexture(GL_TEXTURE_2D, *tex);
	glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, fmt, type, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		s_mpFailed = 1;
	return fbo;
}

static int GR_MpShaderOk(ShaderID s)
{
	return s != (ShaderID)-1 && s != 0;
}

static int GR_MpEnsure(void)
{
	int i;

	if (s_mpFailed || g_internalFBO == 0 || s_internalW <= 0 || s_internalH <= 0)
		return 0;
	if (s_mpAo == (ShaderID)-1)
	{
		GR_InitPostProcess();
		s_mpZ      = GR_Shader_Compile(s_mpZSrc);
		s_mpAo     = GR_Shader_Compile(s_mpAoSrc);
		s_mpAoBlur = GR_Shader_Compile(s_mpAoBlurSrc);
		s_mpAoComp = GR_Shader_Compile(s_mpAoCompSrc);
		s_mpBloom  = GR_Shader_Compile(s_mpBloomSrc);
		s_mpGrade  = GR_Shader_Compile(s_mpGradeSrc);
		if (!GR_MpShaderOk(s_mpZ) || !GR_MpShaderOk(s_mpAo) || !GR_MpShaderOk(s_mpAoBlur) || !GR_MpShaderOk(s_mpAoComp) ||
		    !GR_MpShaderOk(s_mpBloom) || !GR_MpShaderOk(s_mpGrade))
		{
			s_mpFailed = 1;
			eprintf("[MODERNPOST] shaders did not build: SSAO, bloom and the world grade stay off\n");
			return 0;
		}
		glUseProgram(s_mpZ);
		glUniform1i(glGetUniformLocation(s_mpZ, "s_dep"), 12);
		s_mpZLoc = glGetUniformLocation(s_mpZ, "u_vp");
		glUseProgram(s_mpAo);
		glUniform1i(glGetUniformLocation(s_mpAo, "s_z"), 13);
		s_mpAoLoc[MPAO_ORTHO] = glGetUniformLocation(s_mpAo, "u_ortho");
		s_mpAoLoc[MPAO_VP]    = glGetUniformLocation(s_mpAo, "u_vp");
		s_mpAoLoc[MPAO_PROJ]  = glGetUniformLocation(s_mpAo, "u_proj");
		s_mpAoLoc[MPAO_AO]    = glGetUniformLocation(s_mpAo, "u_ao");
		glUseProgram(s_mpAoBlur);
		glUniform1i(glGetUniformLocation(s_mpAoBlur, "s_ao"), 13);
		s_mpAoBlurStep = glGetUniformLocation(s_mpAoBlur, "u_step");
		glUseProgram(s_mpAoComp);
		glUniform1i(glGetUniformLocation(s_mpAoComp, "s_dep"), 12);
		glUniform1i(glGetUniformLocation(s_mpAoComp, "s_ao"), 13);
		s_mpAoCompLoc[MPC_ORTHO] = glGetUniformLocation(s_mpAoComp, "u_ortho");
		s_mpAoCompLoc[MPC_VP]    = glGetUniformLocation(s_mpAoComp, "u_vp");
		s_mpAoCompLoc[MPC_PROJ]  = glGetUniformLocation(s_mpAoComp, "u_proj");
		s_mpAoCompLoc[MPC_HALF]  = glGetUniformLocation(s_mpAoComp, "u_half");
		glUseProgram(s_mpBloom);
		glUniform1i(glGetUniformLocation(s_mpBloom, "s_src"), 12);
		glUniform1i(glGetUniformLocation(s_mpBloom, "s_src2"), 13);
		s_mpBloomLoc[0] = glGetUniformLocation(s_mpBloom, "u_texel");
		s_mpBloomLoc[1] = glGetUniformLocation(s_mpBloom, "u_dir");
		s_mpBloomLoc[2] = glGetUniformLocation(s_mpBloom, "u_p");
		s_mpBloomLoc[3] = glGetUniformLocation(s_mpBloom, "u_lin");
		glUseProgram(s_mpGrade);
		glUniform1i(glGetUniformLocation(s_mpGrade, "s_src"), 12);
		glUniform1i(glGetUniformLocation(s_mpGrade, "s_b1"), 13);
		glUniform1i(glGetUniformLocation(s_mpGrade, "s_b2"), 14);
		s_mpGradeLoc[0] = glGetUniformLocation(s_mpGrade, "u_g");
		s_mpGradeLoc[1] = glGetUniformLocation(s_mpGrade, "u_frame");
		glUseProgram(0);
		g_PreviousShader = (ShaderID)-1;
	}
	if (s_mpDepthFBO != 0 && s_mpW == s_internalW && s_mpH == s_internalH && (s_mpHdrFBO != 0 || !g_PsyX_PostHdr))
		return 1;

	GR_MpDestroyTargets();
	s_mpW = s_internalW;
	s_mpH = s_internalH;

	glGenFramebuffers(1, &s_mpDepthFBO);
	glGenTextures(1, &s_mpDepthTex);
	glBindTexture(GL_TEXTURE_2D, s_mpDepthTex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, s_mpW, s_mpH, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindFramebuffer(GL_FRAMEBUFFER, s_mpDepthFBO);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, s_mpDepthTex, 0);
	{
		const GLenum none = GL_NONE;
		glDrawBuffers(1, &none);
	}
	glReadBuffer(GL_NONE);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		s_mpFailed = 1;

	s_mpAoW = (s_mpW + 1) / 2;
	s_mpAoH = (s_mpH + 1) / 2;
	/* occlusion, the depth it was taken at, the normal (octahedral). */
	for (i = 0; i < 2; i++)
		s_mpAoFBO[i] = GR_MpColorTarget(&s_mpAoTex[i], s_mpAoW, s_mpAoH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST);
	s_mpZFBO = GR_MpColorTarget(&s_mpZTex, s_mpAoW, s_mpAoH, GL_R32F, GL_RED, GL_FLOAT, GL_NEAREST);

	s_mpCopyFBO = GR_MpColorTarget(&s_mpCopyTex, s_mpW, s_mpH, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR);
	if (g_PsyX_PostHdr)
		s_mpHdrFBO = GR_MpColorTarget(&s_mpHdrTex, s_mpW, s_mpH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);

	/* [0] half-size bright pass; then per level a ping and a pong. */
	s_mpBlmW[0] = s_mpAoW;
	s_mpBlmH[0] = s_mpAoH;
	s_mpBlmFBO[0] = GR_MpColorTarget(&s_mpBlmTex[0], s_mpBlmW[0], s_mpBlmH[0], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
	for (i = 0; i < MP_LEVELS; i++)
	{
		const int div = 2 << (i + 1);
		int       k;

		for (k = 0; k < 2; k++)
		{
			const int idx = 1 + i * 2 + k;
			s_mpBlmW[idx] = (s_mpW + div - 1) / div;
			s_mpBlmH[idx] = (s_mpH + div - 1) / div;
			s_mpBlmFBO[idx] = GR_MpColorTarget(&s_mpBlmTex[idx], s_mpBlmW[idx], s_mpBlmH[idx], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
		}
	}

	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	g_lastBoundTexture = (TextureID)-1;
	eprintf("[MODERNPOST] targets %dx%d%s %s\n", s_mpW, s_mpH, s_mpHdrFBO ? " (half-float world)" : "",
	        s_mpFailed ? "INCOMPLETE - SSAO, bloom and the world grade stay off" : "ready");
	if (s_mpFailed)
	{
		GR_MpDestroyTargets();
		return 0;
	}
	return 1;
}

/* Each world post pass's own GPU time, read a few frames late so nothing waits
 * on the GPU, averaged into one [POST] line. The frame's TIME_ELAPSED query is
 * open around the passes and those do not nest (Apple's GL returns 0 for
 * timestamps), so the frame's segment is closed for a pass and reopened after. */
enum { PT_Q = 48, PT_LOG_FRAMES = 300 };
static const char* const s_ptNames[PT_COUNT] = { "ao", "light", "fog", "bloom", "grade", "aa" };
static GLuint        s_ptQ[PT_Q];
static unsigned char s_ptBusy[PT_Q], s_ptTag[PT_Q];
static int           s_ptHead, s_ptMade, s_ptReopen;
static double        s_ptMs[PT_COUNT];
static int           s_ptN[PT_COUNT];

static void GR_PtCollect(void)
{
	int i;

	for (i = 0; i < PT_Q; i++)
	{
		GLuint             avail = 0;
		unsigned long long v = 0;

		if (!s_ptBusy[i])
			continue;
		glGetQueryObjectuiv(s_ptQ[i], GL_QUERY_RESULT_AVAILABLE, &avail);
		if (!avail)
			continue;
		s_gpuqGet(s_ptQ[i], GL_QUERY_RESULT, &v);
		s_ptBusy[i] = 0;
		s_ptMs[s_ptTag[i]] += (double)v / 1.0e6;
		s_ptN[s_ptTag[i]]++;
		g_PsyX_GpuMsSum += (double)v / 1.0e6;
		g_PsyX_GpuBucketMs[3] += (double)v / 1.0e6;
	}
	for (i = 0; i < PT_COUNT; i++)
	{
		if (s_ptN[i] >= PT_LOG_FRAMES)
		{
			char   line[256];
			int    k, n = 0;
			double sum = 0.0;

			for (k = 0; k < PT_COUNT; k++)
			{
				const double ms = s_ptN[k] ? s_ptMs[k] / s_ptN[k] : 0.0;

				sum += ms;
				n += snprintf(line + n, sizeof(line) - n, " %s=%.3f", s_ptNames[k], ms);
				s_ptMs[k] = 0.0;
				s_ptN[k] = 0;
			}
			eprintf("[POST] %dx%d ms per frame:%s total=%.3f\n", s_internalW, s_internalH, line, sum);
			break;
		}
	}
}

static int GR_PtBegin(int pass)
{
	if (!g_PsyX_GpuTimerWanted || s_gpuqOk <= 0)
		return -1;
	if (!s_ptMade)
	{
		glGenQueries(PT_Q, s_ptQ);
		s_ptMade = 1;
	}
	GR_PtCollect();
	if (s_ptBusy[s_ptHead])
		return -1;
	s_ptReopen = s_gpuqOpen >= 0;
	if (s_ptReopen)
		GR_GpuQueryClose();
	glBeginQuery(GPUQ_TIME_ELAPSED, s_ptQ[s_ptHead]);
	s_ptTag[s_ptHead] = (unsigned char)pass;
	return s_ptHead;
}

static void GR_PtEnd(int slot)
{
	if (slot < 0)
		return;
	glEndQuery(GPUQ_TIME_ELAPSED);
	s_ptBusy[slot] = 1;
	s_ptHead = (s_ptHead + 1) % PT_Q;
	if (s_ptReopen)
		GR_GpuQueryOpen();
}

/* QA: PSYX_POST_DUMP="sec,sec,..." saves, for the first world frame past each
 * time since start, the world before the post passes (colour BMP, metric view
 * depth as raw float32 and the projection) and the world after the last pass,
 * so the post chain can be measured and prototyped off line on one frame. */
static int s_mpDumpTimes[8], s_mpDumpCount = -1, s_mpDumpNext = 0, s_mpDumpArmed = -1;

static int GR_MpDumpDue(void)
{
	if (s_mpDumpCount < 0)
	{
		const char* e = getenv("PSYX_POST_DUMP");

		s_mpDumpCount = 0;
		while (e != NULL && *e && s_mpDumpCount < 8)
		{
			s_mpDumpTimes[s_mpDumpCount++] = atoi(e);
			e = strchr(e, ',');
			if (e != NULL)
				e++;
		}
	}
	return s_mpDumpNext < s_mpDumpCount && (int)(SDL_GetTicks() / 1000) >= s_mpDumpTimes[s_mpDumpNext];
}

static void GR_MpWriteBmp(const char* path, const unsigned char* bgra, int w, int h)
{
	FILE* f = fopen(path, "wb");

	if (f != NULL)
	{
		const unsigned int sz = 54u + (unsigned)w * h * 4u;
		unsigned char      hd[54] = { 'B', 'M' };

		hd[2] = sz & 255; hd[3] = (sz >> 8) & 255; hd[4] = (sz >> 16) & 255; hd[5] = (sz >> 24) & 255;
		hd[10] = 54; hd[14] = 40;
		hd[18] = w & 255; hd[19] = (w >> 8) & 255;
		hd[22] = h & 255; hd[23] = (h >> 8) & 255;
		hd[26] = 1; hd[28] = 32;
		fwrite(hd, 1, 54, f);
		fwrite(bgra, 1, (size_t)w * h * 4, f);
		fclose(f);
	}
}

static void GR_MpDumpColor(const char* tag)
{
	char           path[256];
	unsigned char* px = (unsigned char*)malloc((size_t)s_mpW * s_mpH * 4);

	if (px == NULL)
		return;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
	glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, s_mpCopyFBO);
	glReadPixels(0, 0, s_mpW, s_mpH, GL_BGRA, GL_UNSIGNED_BYTE, px);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	snprintf(path, sizeof(path), "gamedata/qa/pos/dump_t%d_%s.bmp", s_mpDumpTimes[s_mpDumpNext], tag);
	GR_MpWriteBmp(path, px, s_mpW, s_mpH);
	eprintf("[POST] dumped %s\n", path);
	free(px);
}

static void GR_MpDumpDepth(const float* ortho, const float* vp, const float* proj)
{
	char   path[256];
	float* dz = (float*)malloc((size_t)s_mpW * s_mpH * sizeof(float));
	FILE*  f;

	if (dz == NULL)
		return;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpDepthFBO);
	glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, s_mpDepthFBO);
	glReadPixels(0, 0, s_mpW, s_mpH, GL_DEPTH_COMPONENT, GL_FLOAT, dz);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	snprintf(path, sizeof(path), "gamedata/qa/pos/dump_t%d_depth.f32", s_mpDumpTimes[s_mpDumpNext]);
	f = fopen(path, "wb");
	if (f != NULL)
	{
		fwrite(dz, sizeof(float), (size_t)s_mpW * s_mpH, f);
		fclose(f);
	}
	snprintf(path, sizeof(path), "gamedata/qa/pos/dump_t%d_meta.txt", s_mpDumpTimes[s_mpDumpNext]);
	f = fopen(path, "w");
	if (f != NULL)
	{
		fprintf(f, "w %d\nh %d\northo %.6f %.6f %.6f %.6f\nvp %.6f %.6f %.6f %.6f\nproj %.6f %.6f %.6f\n", s_mpW, s_mpH,
		        ortho[0], ortho[1], ortho[2], ortho[3], vp[0], vp[1], vp[2], vp[3], proj[0], proj[1], proj[2]);
		fclose(f);
	}
	free(dz);
}

static int GR_MpWorldOk(int worldValid)
{
	return worldValid && begin_scene_flag && !g_grIsGLES && !s_mpFailed && g_PsxUsePgxp && g_cfg_pgxpZBuffer &&
	       !g_PcNativeRender && g_internalFBO != 0 && !s_overlayToWindow && g_presentVp[2] > 0 && g_presentVp[3] > 0;
}

static void GR_MpBegin(GLint* prevVp)
{
	glGetIntegerv(GL_VIEWPORT, prevVp);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);
	glBindVertexArray(g_postVAO);
}

static void GR_MpEnd(const GLint* prevVp)
{
	int u;

	glBindVertexArray(0);
	glDisable(GL_BLEND);
	for (u = 12; u <= 14; u++)
	{
		glActiveTexture(GL_TEXTURE0 + u);
		glBindTexture(GL_TEXTURE_2D, 0);
	}
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
	glEnable(GL_STENCIL_TEST);
	glUseProgram(0);
	g_PreviousShader       = (ShaderID)-1;
	g_lastBoundTexture     = (TextureID)-1;
	g_PreviousBlendMode    = -999;
	g_PreviousDepthMode    = -999;
	g_PreviousStencilMode  = -999;
	g_PreviousScissorState = -999;
}

static void GR_MpProjection(float* ortho, float* vp, float* proj)
{
	float ox = 0.0f, oy = 0.0f;

	proj[0] = (float)C2_OFX / 65536.0f;
	proj[1] = (float)C2_OFY / 65536.0f;
	proj[2] = (float)C2_H;
	PsyX_GetDrawEnvOffset(&ox, &oy);
	ortho[0] = g_PsxWorldOrtho[0] - ox;
	ortho[1] = g_PsxWorldOrtho[1] - ox;
	ortho[2] = g_PsxWorldOrtho[2] - oy;
	ortho[3] = g_PsxWorldOrtho[3] - oy;
	vp[0] = (float)g_presentVp[0] / (float)s_mpW;
	vp[1] = (float)g_presentVp[1] / (float)s_mpH;
	vp[2] = (float)g_presentVp[2] / (float)s_mpW;
	vp[3] = (float)g_presentVp[3] / (float)s_mpH;
}

/* The first world pass: resolves the depth once for AO, lighting and fog, and
 * with post_hdr moves the world into the half-float target. */
static void GR_MpChainBegin(void)
{
	s_mpDepthOk = s_mpHdrOn = s_mpBloomPending = 0;
	s_mpFrame++;
	if (glIsEnabled(GL_SCISSOR_TEST))
		glDisable(GL_SCISSOR_TEST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpDepthFBO);
	glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	s_mpDepthOk = 1;
	if (g_PsyX_PostHdr && s_mpHdrFBO != 0)
	{
		/* A multisample resolve may not change format, so through the 8-bit copy. */
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, s_mpCopyFBO);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpHdrFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		s_mpHdrOn = 1;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
}

extern "C" void PsyX_ModernPost_AO(int worldValid)
{
	float ortho[4], vp[4], proj[3];
	GLint prevVp[4];
	int   dump, slot;

	s_mpDepthOk = s_mpHdrOn = s_mpBloomPending = 0;
	if (!GR_MpWorldOk(worldValid) || !g_PsxWorldOrthoValid || C2_H <= 0)
		return;
	if (!GR_MpEnsure())
		return;
	GR_MpProjection(ortho, vp, proj);
	dump = GR_MpDumpDue();
	if (dump)
	{
		GR_MpDumpColor("before");
		GR_MpDumpDepth(ortho, vp, proj);
		s_mpDumpArmed = s_mpDumpNext;
	}
	GR_MpChainBegin();
	if (!g_PsyX_Ssao || g_PsyX_SsaoStrength <= 0.0f)
		return;
	if (s_mpAoView < 0)
	{
		const char* e = getenv("PSYX_SSAO_VIEW");
		s_mpAoView = (e != NULL && atoi(e) != 0) ? 1 : 0;
	}

	slot = GR_PtBegin(PT_AO);
	GR_MpBegin(prevVp);
	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, s_mpDepthTex);

	glBindFramebuffer(GL_FRAMEBUFFER, s_mpZFBO);
	glViewport(0, 0, s_mpAoW, s_mpAoH);
	glUseProgram(s_mpZ);
	glUniform4fv(s_mpZLoc, 1, vp);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, s_mpZTex);
	glBindFramebuffer(GL_FRAMEBUFFER, s_mpAoFBO[0]);
	glUseProgram(s_mpAo);
	glUniform4fv(s_mpAoLoc[MPAO_ORTHO], 1, ortho);
	glUniform4fv(s_mpAoLoc[MPAO_VP], 1, vp);
	glUniform3fv(s_mpAoLoc[MPAO_PROJ], 1, proj);
	/* The noise moves each frame: the frame generator and the eye average it. */
	glUniform4f(s_mpAoLoc[MPAO_AO], g_PsyX_SsaoRadius * 256.0f, g_PsyX_SsaoStrength * 2.0f,
	            (float)(s_mpFrame & 15) * 5.588238f, 0.25f);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glUseProgram(s_mpAoBlur);
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, s_mpAoTex[0]);
	glBindFramebuffer(GL_FRAMEBUFFER, s_mpAoFBO[1]);
	glUniform2f(s_mpAoBlurStep, 1.0f / (float)s_mpAoW, 0.0f);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glBindTexture(GL_TEXTURE_2D, s_mpAoTex[1]);
	glBindFramebuffer(GL_FRAMEBUFFER, s_mpAoFBO[0]);
	glUniform2f(s_mpAoBlurStep, 0.0f, 1.0f / (float)s_mpAoH);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glBindTexture(GL_TEXTURE_2D, s_mpAoTex[0]);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, GR_PostTarget());
	glViewport(0, 0, s_mpW, s_mpH);
	glUseProgram(s_mpAoComp);
	glUniform4fv(s_mpAoCompLoc[MPC_ORTHO], 1, ortho);
	glUniform4fv(s_mpAoCompLoc[MPC_VP], 1, vp);
	glUniform3fv(s_mpAoCompLoc[MPC_PROJ], 1, proj);
	glUniform2f(s_mpAoCompLoc[MPC_HALF], (float)s_mpAoW, (float)s_mpAoH);
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	/* scene * occlusion (or the occlusion alone, PSYX_SSAO_VIEW); the target's alpha kept. */
	if (s_mpAoView)
		glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ZERO, GL_ONE);
	else
		glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	GR_MpEnd(prevVp);
	GR_PtEnd(slot);
}

static void GR_MpBloomPass(GLuint srcTex, GLuint srcTex2, GLuint dstFbo, int dw, int dh, int sw, int sh, float dx, float dy, float mode, float strength, float threshold)
{
	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, srcTex);
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, srcTex2 ? srcTex2 : srcTex);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, dstFbo);
	glViewport(0, 0, dw, dh);
	glUniform2f(s_mpBloomLoc[0], 1.0f / (float)sw, 1.0f / (float)sh);
	glUniform2f(s_mpBloomLoc[1], dx, dy);
	glUniform3f(s_mpBloomLoc[2], threshold, strength, mode);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

extern "C" void PsyX_ModernPost_Bloom(int worldValid)
{
	GLint       prevVp[4];
	int         i, srcIdx, slot;
	const int   lin = s_mpHdrOn;
	/* With the half-float world the threshold is taken in linear light. */
	const float thr = lin ? powf(g_PsyX_BloomThreshold, 2.2f) : g_PsyX_BloomThreshold;
	GLuint      srcTex;

	if (!g_PsyX_Bloom || g_PsyX_BloomStrength <= 0.0f || !GR_MpWorldOk(worldValid))
		return;
	if (!GR_MpEnsure())
		return;

	slot = GR_PtBegin(PT_BLOOM);
	if (glIsEnabled(GL_SCISSOR_TEST))
		glDisable(GL_SCISSOR_TEST);
	if (lin)
		srcTex = s_mpHdrTex;
	else
	{
		/* The multisample scene resolves into a plain texture the passes can read. */
		glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		srcTex = s_mpCopyTex;
	}

	GR_MpBegin(prevVp);
	glUseProgram(s_mpBloom);
	glUniform1f(s_mpBloomLoc[3], lin ? 1.0f : 0.0f);

	GR_MpBloomPass(srcTex, 0, s_mpBlmFBO[0], s_mpBlmW[0], s_mpBlmH[0], s_mpW, s_mpH, 0.0f, 0.0f, 0.0f, 1.0f, thr);
	srcIdx = 0;
	for (i = 0; i < MP_LEVELS; i++)
	{
		const int a = 1 + i * 2, b = a + 1;

		GR_MpBloomPass(s_mpBlmTex[srcIdx], 0, s_mpBlmFBO[a], s_mpBlmW[a], s_mpBlmH[a], s_mpBlmW[srcIdx], s_mpBlmH[srcIdx], 0.0f, 0.0f, 2.0f, 1.0f, thr);
		GR_MpBloomPass(s_mpBlmTex[a], 0, s_mpBlmFBO[b], s_mpBlmW[b], s_mpBlmH[b], s_mpBlmW[a], s_mpBlmH[a], 1.0f, 0.0f, 1.0f, 1.0f, thr);
		GR_MpBloomPass(s_mpBlmTex[b], 0, s_mpBlmFBO[a], s_mpBlmW[a], s_mpBlmH[a], s_mpBlmW[b], s_mpBlmH[b], 0.0f, 1.0f, 1.0f, 1.0f, thr);
		srcIdx = a;
	}

	if (lin)
		s_mpBloomPending = 1;
	else
	{
		/* Level 0's result is in [1], level 1's in [3]. */
		glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, s_mpBlmTex[1]);
		glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, s_mpBlmTex[3]);
		glActiveTexture(GL_TEXTURE0);
		glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
		glViewport(0, 0, s_mpW, s_mpH);
		glUniform2f(s_mpBloomLoc[0], 1.0f / (float)s_mpW, 1.0f / (float)s_mpH);
		glUniform2f(s_mpBloomLoc[1], 0.0f, 0.0f);
		glUniform3f(s_mpBloomLoc[2], thr, g_PsyX_BloomStrength, 3.0f);
		glEnable(GL_BLEND);
		glBlendEquation(GL_FUNC_ADD);
		glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}

	GR_MpEnd(prevVp);
	GR_PtEnd(slot);
}

/* After the bloom, before the post AA and OT2. Always runs when the chain
 * moved the world into the half-float target, since that is its way back. */
extern "C" void PsyX_ModernPost_Grade(int worldValid)
{
	GLint       prevVp[4];
	int         slot;
	const int   tm = g_cfg_tonemap == MP_TONEMAP_WORLD && g_cfg_tonemapIntensity > 0.0f;
	const int   bloom = s_mpBloomPending;
	GLuint      srcTex;

	if (!s_mpHdrOn)
	{
		if ((!tm && !g_PsyX_PostDither) || !GR_MpWorldOk(worldValid) || !GR_MpEnsure())
			return;
	}

	slot = GR_PtBegin(PT_GRADE);
	if (glIsEnabled(GL_SCISSOR_TEST))
		glDisable(GL_SCISSOR_TEST);
	if (s_mpHdrOn)
		srcTex = s_mpHdrTex;
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		srcTex = s_mpCopyTex;
	}

	GR_MpBegin(prevVp);
	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, srcTex);
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, bloom ? s_mpBlmTex[1] : srcTex);
	glActiveTexture(GL_TEXTURE14); glBindTexture(GL_TEXTURE_2D, bloom ? s_mpBlmTex[3] : srcTex);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	glViewport(0, 0, s_mpW, s_mpH);
	glUseProgram(s_mpGrade);
	glUniform4f(s_mpGradeLoc[0], bloom ? g_PsyX_BloomStrength : 0.0f, tm ? g_cfg_tonemapIntensity : 0.0f, 0.6f,
	            g_PsyX_PostDither ? 1.0f : 0.0f);
	glUniform1f(s_mpGradeLoc[1], (float)(s_mpFrame & 63));
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	/* The world replaced, the target's alpha kept. */
	glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ZERO, GL_ONE);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	GR_MpEnd(prevVp);
	GR_PtEnd(slot);
	s_mpHdrOn = s_mpBloomPending = 0;
}

#else

extern "C" void PsyX_ModernPost_AO(int worldValid) { (void)worldValid; }
extern "C" void PsyX_ModernPost_Bloom(int worldValid) { (void)worldValid; }
extern "C" void PsyX_ModernPost_Grade(int worldValid) { (void)worldValid; }

#endif
