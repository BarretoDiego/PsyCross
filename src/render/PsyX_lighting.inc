/* Contact shadows and screen-space indirect light over the finished 3D world.
 * Included by PsyX_render.cpp after PsyX_modernpost.inc, whose depth copy,
 * colour copy, depth decoding and GL state rules it shares. */

int   g_PsyX_ContactShadows        = 0;
float g_PsyX_ContactShadowStrength = 0.6f;
float g_PsyX_ContactShadowLength   = 0.35f;
int   g_PsyX_Ssgi                  = 0;
float g_PsyX_SsgiStrength          = 0.6f;
int   g_PsyX_LightTimer            = 0;

#if PSYX_HAS_POSTPROCESS

#define LG_VIEW_FUNCS \
	"uniform sampler2D s_dep;\n" \
	"uniform vec4 u_ortho;\n" \
	"uniform vec4 u_vp;\n" \
	"uniform vec3 u_proj;\n" \
	"vec3 viewAt(vec2 uv, float z) {\n" \
	"	vec2 f = (uv - u_vp.xy) / u_vp.zw;\n" \
	"	float sx = mix(u_ortho.x, u_ortho.y, f.x);\n" \
	"	float sy = mix(u_ortho.z, u_ortho.w, 1.0 - f.y);\n" \
	"	return vec3((sx - u_proj.x) * z / u_proj.z, (sy - u_proj.y) * z / u_proj.z, z);\n" \
	"}\n" \
	"vec2 uvOf(vec3 q) {\n" \
	"	vec2 s = u_proj.xy + q.xy * (u_proj.z / q.z);\n" \
	"	vec2 f = vec2((s.x - u_ortho.x) / (u_ortho.y - u_ortho.x), 1.0 - (s.y - u_ortho.z) / (u_ortho.w - u_ortho.z));\n" \
	"	return u_vp.xy + f * u_vp.zw;\n" \
	"}\n" \
	"float zAt(vec2 uv) { float d = texture2D(s_dep, uv).r; return d > 0.9999 ? 1e7 : max(d * 262144.0 - 64.0, 1.0); }\n" \
	"bool outVp(vec2 uv) { vec2 f = (uv - u_vp.xy) / u_vp.zw; return any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0))); }\n" \
	"vec3 normalAt(vec2 uv, vec3 P) {\n" \
	"	vec2 px = 1.0 / vec2(textureSize(s_dep, 0));\n" \
	"	vec2 uR = uv + vec2(px.x, 0.0), uL = uv - vec2(px.x, 0.0);\n" \
	"	vec2 uU = uv + vec2(0.0, px.y), uD = uv - vec2(0.0, px.y);\n" \
	"	vec3 pR = viewAt(uR, zAt(uR)), pL = viewAt(uL, zAt(uL));\n" \
	"	vec3 pU = viewAt(uU, zAt(uU)), pD = viewAt(uD, zAt(uD));\n" \
	"	vec3 dx = (abs(pR.z - P.z) < abs(pL.z - P.z)) ? pR - P : P - pL;\n" \
	"	vec3 dy = (abs(pU.z - P.z) < abs(pD.z - P.z)) ? pU - P : P - pD;\n" \
	"	vec3 n = normalize(cross(dx, dy));\n" \
	"	return dot(n, P) > 0.0 ? -n : n;\n" \
	"}\n"

/* Marches the depth buffer from each pixel toward the flashlight and toward
 * the sky. A sample whose surface lies in front of the ray, but by less than
 * an object's thickness, blocks it: the thickness test is what tells a post
 * standing on the pavement from a wall far in front of it. The flashlight's
 * share only darkens what its beam lights, since the shadow cannot tell the
 * beam's light from the light the game baked into the surface. */
static const char* s_lgCsSrc =
	MP_VERT
	LG_VIEW_FUNCS
	"uniform vec4 u_fl;\n"      /* view-space light, w: 1 = cone, 2 = every way, 0 = off */
	"uniform vec4 u_flDir;\n"   /* cone axis, w: outer cos */
	"uniform vec4 u_flP;\n"     /* inner cos, range, unlit share, strength */
	"uniform vec4 u_sky;\n"     /* view-space up, w: strength */
	"uniform vec2 u_cs;\n"      /* ray length (view units), thickness */
	"float march(vec3 P, vec3 dir, float len, float jit) {\n"
	"	const int N = 12;\n"
	"	for (int i = 0; i < N; i++) {\n"
	"		float t = (float(i) + jit) / float(N);\n"
	"		t = t * t * 0.95 + 0.05;\n"
	"		vec3 Q = P + dir * (len * t);\n"
	"		if (Q.z < 8.0) return 0.0;\n"
	"		vec2 uv = uvOf(Q);\n"
	"		if (outVp(uv)) return 0.0;\n"
	"		float dz = Q.z - zAt(uv);\n"
	"		if (dz > 0.004 * Q.z + 1.0 && dz < u_cs.y) return 1.0 - t * t;\n"
	"	}\n"
	"	return 0.0;\n"
	"}\n"
	"void main() {\n"
	"	if (outVp(v_uv)) { fragColor = vec4(1.0); return; }\n"
	"	float z = zAt(v_uv);\n"
	"	if (z > 1e6) { fragColor = vec4(1.0); return; }\n"
	"	vec3 P = viewAt(v_uv, z);\n"
	"	vec3 n = normalAt(v_uv, P);\n"
	/* A ray too short on screen to leave its own pixel finds only the surface it starts on. */
	"	float pxLen = u_cs.x * u_proj.z / z / abs(u_ortho.y - u_ortho.x) * float(textureSize(s_dep, 0).x) * u_vp.z;\n"
	"	if (pxLen < 2.0) { fragColor = vec4(1.0); return; }\n"
	"	float fade = 1.0 - smoothstep(4096.0, 8192.0, z);\n"
	"	float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
	"	vec3 S = P + n * (0.002 * z + 0.5);\n"
	"	float vis = 1.0;\n"
	"	if (u_fl.w > 0.5) {\n"
	"		vec3 L = u_fl.xyz - P;\n"
	"		float d = length(L);\n"
	"		L /= max(d, 1e-4);\n"
	"		float ndl = dot(n, L);\n"
	"		float cone = u_fl.w > 1.5 ? 1.0 : smoothstep(u_flDir.w, u_flP.x, dot(-L, u_flDir.xyz));\n"
	"		float beam = cone * clamp(1.0 - d / u_flP.y, 0.0, 1.0) * max(ndl, 0.0);\n"
	"		if (beam > 0.01 && ndl > 0.05) {\n"
	"			float occ = march(S, L, min(u_cs.x, d * 0.8), jit);\n"
	"			vis *= 1.0 - u_flP.w * occ * beam / (beam + u_flP.z);\n"
	"		}\n"
	"	}\n"
	"	if (u_sky.w > 0.0 && dot(n, u_sky.xyz) > 0.05) {\n"
	"		float occ = march(S, u_sky.xyz, u_cs.x, fract(jit + 0.5));\n"
	"		vis *= 1.0 - u_sky.w * occ;\n"
	"	}\n"
	"	fragColor = vec4(vec3(mix(1.0, vis, fade)), 1.0);\n"
	"}\n"
	"#endif\n";

/* One bounce of the frame's own light: what the surfaces within a metre or so
 * show, weighted by how squarely they face this pixel, tints and lifts it. The
 * scene colour is already albedo times light, so the bounce is applied as a
 * multiple of it rather than added: a dark surface stays dark and a lit one
 * takes the colour of what is beside it. */
static const char* s_lgGiSrc =
	MP_VERT
	LG_VIEW_FUNCS
	"uniform sampler2D s_col;\n"
	"uniform vec2 u_gi;\n"      /* radius in view units, unused */
	"void main() {\n"
	"	if (outVp(v_uv)) { fragColor = vec4(0.0); return; }\n"
	"	float z = zAt(v_uv);\n"
	"	if (z > 1e6) { fragColor = vec4(0.0); return; }\n"
	"	vec3 P = viewAt(v_uv, z);\n"
	"	vec3 n = normalAt(v_uv, P);\n"
	"	vec2 rUv = vec2(u_gi.x * u_proj.z / z / abs(u_ortho.y - u_ortho.x) * u_vp.z,\n"
	"	                u_gi.x * u_proj.z / z / abs(u_ortho.w - u_ortho.z) * u_vp.w);\n"
	"	rUv = min(rUv, vec2(0.15));\n"
	"	float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
	"	vec3 acc = vec3(0.0);\n"
	"	const int N = 10;\n"
	"	for (int i = 0; i < N; i++) {\n"
	"		float t = (float(i) + 0.5) / float(N);\n"
	"		float a = ign * 6.2831853 + float(i) * 2.399963;\n"
	"		vec2 uv = v_uv + vec2(cos(a), sin(a)) * rUv * (t * 0.85 + 0.15);\n"
	"		if (outVp(uv)) continue;\n"
	"		float zs = zAt(uv);\n"
	"		if (zs > 1e6) continue;\n"
	"		vec3 v = viewAt(uv, zs) - P;\n"
	"		float d2 = dot(v, v);\n"
	"		vec3 vd = v * inversesqrt(max(d2, 1e-4));\n"
	"		float w = max(dot(n, vd), 0.0) * clamp(1.0 - d2 / (u_gi.x * u_gi.x * 2.0), 0.0, 1.0);\n"
	"		acc += texture2D(s_col, uv).rgb * w;\n"
	"	}\n"
	"	fragColor = vec4(acc * (2.0 / float(N)), 1.0);\n"
	"}\n"
	"#endif\n";

/* A half-size result spread over a 3x3 of its texels weighted by how near
 * their depth is, scaled by k.x; k.y is what the blend leaves unchanged,
 * written where there is no world. */
static const char* s_lgUpSrc =
	MP_VERT
	"uniform sampler2D s_dep;\n"
	"uniform sampler2D s_half;\n"
	"uniform vec4 u_vp;\n"
	"uniform vec2 u_halfSz;\n"
	"uniform vec2 u_k;\n"
	"float zAt(vec2 uv) { float d = texture2D(s_dep, uv).r; return d > 0.9999 ? 1e6 : d * 262144.0; }\n"
	"void main() {\n"
	"	vec2 f = (v_uv - u_vp.xy) / u_vp.zw;\n"
	"	if (any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0)))) { fragColor = vec4(vec3(u_k.y), 1.0); return; }\n"
	"	float z0 = zAt(v_uv);\n"
	"	if (z0 > 1e5) { fragColor = vec4(vec3(u_k.y), 1.0); return; }\n"
	"	vec2 c = floor(v_uv * u_halfSz) + 0.5;\n"
	"	vec3 acc = vec3(0.0);\n"
	"	float wsum = 0.0;\n"
	"	for (int j = -1; j <= 1; j++) {\n"
	"		for (int i = -1; i <= 1; i++) {\n"
	"			vec2 uv = (c + vec2(float(i), float(j))) / u_halfSz;\n"
	"			float w = exp(-abs(zAt(uv) - z0) / (0.03 * z0 + 12.0)) * (i == 0 && j == 0 ? 1.5 : 1.0);\n"
	"			acc += texture2D(s_half, uv).rgb * w;\n"
	"			wsum += w;\n"
	"		}\n"
	"	}\n"
	"	fragColor = vec4(acc / max(wsum, 1e-4) * u_k.x, 1.0);\n"
	"}\n"
	"#endif\n";

enum { LGCS_ORTHO, LGCS_VP, LGCS_PROJ, LGCS_FL, LGCS_FLDIR, LGCS_FLP, LGCS_SKY, LGCS_CS, LGCS_N };
enum { LGGI_ORTHO, LGGI_VP, LGGI_PROJ, LGGI_GI, LGGI_N };
enum { LGUP_VP, LGUP_HALF, LGUP_K, LGUP_N };

static ShaderID s_lgCs = (ShaderID)-1, s_lgGi = (ShaderID)-1, s_lgUp = (ShaderID)-1;
static int      s_lgFailed = 0;
static GLint    s_lgCsLoc[LGCS_N], s_lgGiLoc[LGGI_N], s_lgUpLoc[LGUP_N];
static GLuint   s_lgCsFBO = 0, s_lgCsTex = 0, s_lgGiFBO = 0, s_lgGiTex = 0;
static int      s_lgW = 0, s_lgH = 0;

/* Pass cost, read a few frames late so nothing waits. Apple's GL answers
 * timestamp queries with 0, so this is an elapsed-time query, and the
 * renderer's own per-bucket query is closed around it: two elapsed-time
 * queries cannot be open at once. */
#define LG_TQ 8
static GLuint   s_lgTq[LG_TQ];
static int      s_lgTqUsed[LG_TQ], s_lgTqHead = 0, s_lgTqOk = -1, s_lgTqOpen = 0, s_lgBucketWasOpen = 0;
static double   s_lgMsSum = 0.0;
static int      s_lgMsN = 0;
typedef void (APIENTRY *LgGetQueryU64)(GLuint, GLenum, unsigned long long*);
static LgGetQueryU64 s_lgGetQueryU64;

static GLint GR_LgLoc(ShaderID s, const char* name) { return glGetUniformLocation(s, name); }

static int GR_LgEnsure(void)
{
	if (s_lgFailed || !GR_MpEnsure())
		return 0;
	if (s_lgCs == (ShaderID)-1)
	{
		s_lgCs = GR_Shader_Compile(s_lgCsSrc);
		s_lgGi = GR_Shader_Compile(s_lgGiSrc);
		s_lgUp = GR_Shader_Compile(s_lgUpSrc);
		if (s_lgCs == (ShaderID)-1 || s_lgCs == 0 || s_lgGi == (ShaderID)-1 || s_lgGi == 0 ||
		    s_lgUp == (ShaderID)-1 || s_lgUp == 0)
		{
			s_lgFailed = 1;
			eprintf("[LIGHTING] shaders did not build: contact shadows and SSGI stay off\n");
			return 0;
		}
		glUseProgram(s_lgCs);
		glUniform1i(GR_LgLoc(s_lgCs, "s_dep"), 12);
		s_lgCsLoc[LGCS_ORTHO] = GR_LgLoc(s_lgCs, "u_ortho");
		s_lgCsLoc[LGCS_VP]    = GR_LgLoc(s_lgCs, "u_vp");
		s_lgCsLoc[LGCS_PROJ]  = GR_LgLoc(s_lgCs, "u_proj");
		s_lgCsLoc[LGCS_FL]    = GR_LgLoc(s_lgCs, "u_fl");
		s_lgCsLoc[LGCS_FLDIR] = GR_LgLoc(s_lgCs, "u_flDir");
		s_lgCsLoc[LGCS_FLP]   = GR_LgLoc(s_lgCs, "u_flP");
		s_lgCsLoc[LGCS_SKY]   = GR_LgLoc(s_lgCs, "u_sky");
		s_lgCsLoc[LGCS_CS]    = GR_LgLoc(s_lgCs, "u_cs");
		glUseProgram(s_lgGi);
		glUniform1i(GR_LgLoc(s_lgGi, "s_dep"), 12);
		glUniform1i(GR_LgLoc(s_lgGi, "s_col"), 13);
		s_lgGiLoc[LGGI_ORTHO] = GR_LgLoc(s_lgGi, "u_ortho");
		s_lgGiLoc[LGGI_VP]    = GR_LgLoc(s_lgGi, "u_vp");
		s_lgGiLoc[LGGI_PROJ]  = GR_LgLoc(s_lgGi, "u_proj");
		s_lgGiLoc[LGGI_GI]    = GR_LgLoc(s_lgGi, "u_gi");
		glUseProgram(s_lgUp);
		glUniform1i(GR_LgLoc(s_lgUp, "s_dep"), 12);
		glUniform1i(GR_LgLoc(s_lgUp, "s_half"), 13);
		s_lgUpLoc[LGUP_VP]   = GR_LgLoc(s_lgUp, "u_vp");
		s_lgUpLoc[LGUP_HALF] = GR_LgLoc(s_lgUp, "u_halfSz");
		s_lgUpLoc[LGUP_K]    = GR_LgLoc(s_lgUp, "u_k");
		glUseProgram(0);
		g_PreviousShader = (ShaderID)-1;
	}
	if (s_lgCsFBO != 0 && s_lgW == s_mpAoW && s_lgH == s_mpAoH)
		return 1;
	if (s_lgCsFBO) { glDeleteFramebuffers(1, &s_lgCsFBO); glDeleteTextures(1, &s_lgCsTex); }
	if (s_lgGiFBO) { glDeleteFramebuffers(1, &s_lgGiFBO); glDeleteTextures(1, &s_lgGiTex); }
	s_lgW = s_mpAoW;
	s_lgH = s_mpAoH;
	s_lgCsFBO = GR_MpColorTarget(&s_lgCsTex, s_lgW, s_lgH, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST);
	s_lgGiFBO = GR_MpColorTarget(&s_lgGiTex, s_lgW, s_lgH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	g_lastBoundTexture = (TextureID)-1;
	if (s_mpFailed)
	{
		s_lgFailed = 1;
		eprintf("[LIGHTING] targets incomplete: contact shadows and SSGI stay off\n");
		return 0;
	}
	return 1;
}

static void GR_LgTimer(int end)
{
	int k;

	if (!g_PsyX_LightTimer)
		return;
	if (s_lgTqOk < 0)
	{
		s_lgGetQueryU64 = (LgGetQueryU64)SDL_GL_GetProcAddress("glGetQueryObjectui64v");
		s_lgTqOk = s_lgGetQueryU64 != NULL && glGenQueries != NULL;
		if (s_lgTqOk)
			glGenQueries(LG_TQ, s_lgTq);
	}
	if (!s_lgTqOk)
		return;
	if (end)
	{
		if (!s_lgTqOpen)
			return;
		glEndQuery(GPUQ_TIME_ELAPSED);
		s_lgTqUsed[s_lgTqHead] = 1;
		s_lgTqHead = (s_lgTqHead + 1) % LG_TQ;
		s_lgTqOpen = 0;
		if (s_lgBucketWasOpen)
			GR_GpuQueryOpen();
		return;
	}
	for (k = 0; k < LG_TQ; k++)
	{
		GLint ready = 0;

		if (!s_lgTqUsed[k])
			continue;
		glGetQueryObjectiv(s_lgTq[k], GL_QUERY_RESULT_AVAILABLE, &ready);
		if (!ready)
			continue;
		{
			unsigned long long ns = 0;

			s_lgGetQueryU64(s_lgTq[k], GL_QUERY_RESULT, &ns);
			s_lgMsSum += (double)ns / 1e6;
		}
		s_lgTqUsed[k] = 0;
		if (++s_lgMsN == 120)
		{
			eprintf("[LIGHTING] gpu %.3f ms/frame (contact=%d ssgi=%d)\n", s_lgMsSum / s_lgMsN,
			        g_PsyX_ContactShadows, g_PsyX_Ssgi);
			s_lgMsSum = 0.0;
			s_lgMsN = 0;
		}
	}
	if (s_lgTqUsed[s_lgTqHead])
		return;
	s_lgBucketWasOpen = s_gpuqOpen >= 0;
	if (s_lgBucketWasOpen)
		GR_GpuQueryClose();
	glBeginQuery(GPUQ_TIME_ELAPSED, s_lgTq[s_lgTqHead]);
	s_lgTqOpen = 1;
}

static void GR_LgUpsample(GLuint halfTex, float k, float identity)
{
	float vp[4];

	vp[0] = (float)g_presentVp[0] / (float)s_mpW;
	vp[1] = (float)g_presentVp[1] / (float)s_mpH;
	vp[2] = (float)g_presentVp[2] / (float)s_mpW;
	vp[3] = (float)g_presentVp[3] / (float)s_mpH;
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, halfTex);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, GR_PostTarget());
	glViewport(0, 0, s_mpW, s_mpH);
	glUseProgram(s_lgUp);
	glUniform4fv(s_lgUpLoc[LGUP_VP], 1, vp);
	glUniform2f(s_lgUpLoc[LGUP_HALF], (float)s_lgW, (float)s_lgH);
	glUniform2f(s_lgUpLoc[LGUP_K], k, identity);
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* QA: PSYX_LIGHT_DUMP="sec,sec,..." saves the world layer of the first frame
 * past each time since start, before and after these passes, so an A/B compares one and
 * the same frame. Off unless the variable is set. */
static int    s_lgDumpTimes[8], s_lgDumpCount = -1, s_lgDumpNext = 0;

static int GR_LgDumpDue(void)
{
	if (s_lgDumpCount < 0)
	{
		const char* e = getenv("PSYX_LIGHT_DUMP");

		s_lgDumpCount = 0;
		while (e != NULL && *e && s_lgDumpCount < 8)
		{
			s_lgDumpTimes[s_lgDumpCount++] = atoi(e);
			e = strchr(e, ',');
			if (e != NULL)
				e++;
		}
	}
	return s_lgDumpNext < s_lgDumpCount && (int)(SDL_GetTicks() / 1000) >= s_lgDumpTimes[s_lgDumpNext];
}

static void GR_LgDump(const char* tag)
{
	char           path[256];
	unsigned char* px = (unsigned char*)malloc((size_t)s_mpW * s_mpH * 4);
	FILE*          f;
	int            y;

	if (px == NULL)
		return;
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
	glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, s_mpCopyFBO);
	glReadPixels(0, 0, s_mpW, s_mpH, GL_BGRA, GL_UNSIGNED_BYTE, px);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	snprintf(path, sizeof(path), "gamedata/qa/luz/dump_t%d_%s.bmp", s_lgDumpTimes[s_lgDumpNext], tag);
	f = fopen(path, "wb");
	if (f != NULL)
	{
		const unsigned int sz = 54u + (unsigned)s_mpW * s_mpH * 4u;
		unsigned char      h[54] = { 'B', 'M' };

		h[2] = sz & 255; h[3] = (sz >> 8) & 255; h[4] = (sz >> 16) & 255; h[5] = (sz >> 24) & 255;
		h[10] = 54; h[14] = 40;
		h[18] = s_mpW & 255; h[19] = (s_mpW >> 8) & 255;
		h[22] = s_mpH & 255; h[23] = (s_mpH >> 8) & 255;
		h[26] = 1; h[28] = 32;
		fwrite(h, 1, 54, f);
		for (y = 0; y < s_mpH; y++)
			fwrite(px + (size_t)y * s_mpW * 4, 1, (size_t)s_mpW * 4, f);
		fclose(f);
		eprintf("[LIGHTING] dumped %s\n", path);
	}
	free(px);
}

/* upView: the world's up axis in view space, as the game's camera has it. */
extern "C" void PsyX_Lighting_Apply(int worldValid, const float* upView)
{
	float ortho[4], vp[4], proj[3], ox = 0.0f, oy = 0.0f;
	GLint prevVp[4];
	const int flOn = g_PsyX_FlashlightActive != 0;

	if ((!g_PsyX_ContactShadows && !g_PsyX_Ssgi) || !GR_MpWorldOk(worldValid) || !g_PsxWorldOrthoValid || C2_H <= 0)
		return;
	if (!GR_LgEnsure())
		return;

	const int dump = GR_LgDumpDue();
	if (dump)
		GR_LgDump("before");
	GR_LgTimer(0);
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

	if (glIsEnabled(GL_SCISSOR_TEST))
		glDisable(GL_SCISSOR_TEST);
	/* The chain resolves the depth once per frame (GR_MpChainBegin). */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	if (!s_mpDepthOk)
	{
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpDepthFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	}
	if (g_PsyX_Ssgi)
	{
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_mpCopyFBO);
		glBlitFramebuffer(0, 0, s_mpW, s_mpH, 0, 0, s_mpW, s_mpH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}

	GR_MpBegin(prevVp);
	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, s_mpDepthTex);

	if (g_PsyX_Ssgi && g_PsyX_SsgiStrength > 0.0f)
	{
		glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, s_mpCopyTex);
		glActiveTexture(GL_TEXTURE0);
		glBindFramebuffer(GL_FRAMEBUFFER, s_lgGiFBO);
		glViewport(0, 0, s_lgW, s_lgH);
		glUseProgram(s_lgGi);
		glUniform4fv(s_lgGiLoc[LGGI_ORTHO], 1, ortho);
		glUniform4fv(s_lgGiLoc[LGGI_VP], 1, vp);
		glUniform3fv(s_lgGiLoc[LGGI_PROJ], 1, proj);
		glUniform2f(s_lgGiLoc[LGGI_GI], 1.2f * 256.0f, 0.0f);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		/* scene * (1 + k * bounce): the target's alpha kept. */
		glBlendFuncSeparate(GL_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
		GR_LgUpsample(s_lgGiTex, g_PsyX_SsgiStrength, 0.0f);
	}

	if (g_PsyX_ContactShadows && g_PsyX_ContactShadowStrength > 0.0f)
	{
		float fl[4] = { 0.0f, 0.0f, 0.0f, 0.0f }, flDir[4], flP[4], sky[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const float size = g_PsyX_FlashlightFpsMode ? g_PsyX_FlashlightSizeFps : g_PsyX_FlashlightSize;
		const float baseOuter = g_PsyX_FlashlightStyle ? g_PsyX_FlashlightOuterCos : 0.82f;
		const int   perPixel = g_PsyX_UsePerPixelFlashlight != 0;

		if (flOn)
		{
			fl[0] = g_PsyX_FlashlightShadowPos[0];
			fl[1] = g_PsyX_FlashlightShadowPos[1];
			fl[2] = g_PsyX_FlashlightShadowPos[2];
			fl[3] = g_PsyX_FlashlightPoint ? 2.0f : 1.0f;
		}
		flDir[0] = g_PsyX_FlashlightDir[0];
		flDir[1] = g_PsyX_FlashlightDir[1];
		flDir[2] = g_PsyX_FlashlightDir[2];
		{
			const float l = sqrtf(flDir[0] * flDir[0] + flDir[1] * flDir[1] + flDir[2] * flDir[2]);

			if (l < 1e-6f)
				fl[3] = 0.0f;
			else
				flDir[0] /= l, flDir[1] /= l, flDir[2] /= l;
		}
		flDir[3] = fmaxf(0.05f, 1.0f - size * (1.0f - baseOuter));
		flP[0] = fmaxf(0.05f, 1.0f - size * (1.0f - g_PsyX_FlashlightInnerCos));
		flP[1] = g_PsyX_FlashlightPoint ? g_PsyX_FlashlightPointRange : g_PsyX_FlashlightRange;
		flP[2] = (perPixel && !g_PsyX_FlashlightStyle) ? 0.15f : 0.49f;
		flP[3] = g_PsyX_ContactShadowStrength;
		if (upView != NULL)
		{
			sky[0] = upView[0];
			sky[1] = upView[1];
			sky[2] = upView[2];
			/* Under the beam the flashlight is the light worth shadowing; the
			 * sky's share there is what its unlit surround leaves. */
			sky[3] = g_PsyX_ContactShadowStrength * (flOn ? 0.35f : 0.6f);
		}

		glActiveTexture(GL_TEXTURE0);
		glBindFramebuffer(GL_FRAMEBUFFER, s_lgCsFBO);
		glViewport(0, 0, s_lgW, s_lgH);
		glUseProgram(s_lgCs);
		glUniform4fv(s_lgCsLoc[LGCS_ORTHO], 1, ortho);
		glUniform4fv(s_lgCsLoc[LGCS_VP], 1, vp);
		glUniform3fv(s_lgCsLoc[LGCS_PROJ], 1, proj);
		glUniform4fv(s_lgCsLoc[LGCS_FL], 1, fl);
		glUniform4fv(s_lgCsLoc[LGCS_FLDIR], 1, flDir);
		glUniform4fv(s_lgCsLoc[LGCS_FLP], 1, flP);
		glUniform4fv(s_lgCsLoc[LGCS_SKY], 1, sky);
		glUniform2f(s_lgCsLoc[LGCS_CS], g_PsyX_ContactShadowLength * 256.0f, 0.4f * 256.0f);
		glDisable(GL_BLEND);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		/* scene * visibility: the target's alpha kept. */
		glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
		GR_LgUpsample(s_lgCsTex, 1.0f, 1.0f);
	}

	GR_LgTimer(1);
	GR_MpEnd(prevVp);
	if (dump)
	{
		GR_LgDump("after");
		s_lgDumpNext++;
	}
}

#else

extern "C" void PsyX_Lighting_Apply(int worldValid, const float* upView) { (void)worldValid; (void)upView; }

#endif
