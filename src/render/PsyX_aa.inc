/* Post antialiasing of the finished 3D world. game_main.c runs it as the last
 * world pass (after AO, volumetric fog and bloom) and before OT2, which holds
 * the text, fades, letterbox and menus, so the 2D layer never goes through it.
 * Included by PsyX_render.cpp after PsyX_modernpost.inc; same GL state rules.
 *
 * MSAA already covers polygon edges. What it cannot reach is a contrast step
 * made inside a pixel by a shader or a texture, and edges the post passes
 * rebuilt from a resolved copy, so this finds steps in luma, walks along each
 * one to its two ends and slides the pixel's sample across the step by how
 * far it sits from the nearer end. */

int g_PsyX_PostAA = 0; /* 0 off, 1 on, 2 high (longer edge search, more sub-pixel smoothing) */

#if PSYX_HAS_POSTPROCESS

static const char* s_aaSrc =
	"varying vec2 v_uv;\n"
	"#ifdef VERTEX\n"
	"void main() {\n"
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n"
	"	v_uv = (p + 1.0) * 0.5;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n"
	"#else\n"
	"uniform sampler2D s_src;\n"
	"uniform vec2 u_px;\n"
	"uniform vec3 u_q;\n"     /* relative threshold, absolute threshold, sub-pixel amount */
	"uniform int u_steps;\n"
	"float lumaAt(vec2 uv) { return dot(textureLod(s_src, uv, 0.0).rgb, vec3(0.299, 0.587, 0.114)); }\n"
	"float lumaOff(float x, float y) { return lumaAt(v_uv + vec2(x, y) * u_px); }\n"
	"void main() {\n"
	"	vec4 c0 = textureLod(s_src, v_uv, 0.0);\n"
	"	float m = dot(c0.rgb, vec3(0.299, 0.587, 0.114));\n"
	"	float n = lumaOff(0.0, 1.0), s = lumaOff(0.0, -1.0), e = lumaOff(1.0, 0.0), w = lumaOff(-1.0, 0.0);\n"
	"	float hi = max(m, max(max(n, s), max(e, w)));\n"
	"	float lo = min(m, min(min(n, s), min(e, w)));\n"
	"	float range = hi - lo;\n"
	"	if (range < max(u_q.y, hi * u_q.x)) { fragColor = c0; return; }\n"
	"	float ne = lumaOff(1.0, 1.0), nw = lumaOff(-1.0, 1.0), se = lumaOff(1.0, -1.0), sw = lumaOff(-1.0, -1.0);\n"
	/* A step that runs left-right changes luma going up and down. */
	"	float acrossV = abs(n + s - 2.0 * m) * 2.0 + abs(ne + se - 2.0 * e) + abs(nw + sw - 2.0 * w);\n"
	"	float acrossH = abs(e + w - 2.0 * m) * 2.0 + abs(ne + nw - 2.0 * n) + abs(se + sw - 2.0 * s);\n"
	"	bool runsH = acrossV >= acrossH;\n"
	"	float lp = runsH ? n : e, ln = runsH ? s : w;\n"
	"	float gp = abs(lp - m), gn = abs(ln - m);\n"
	"	float stepAcross = runsH ? u_px.y : u_px.x;\n"
	"	float mid, grad;\n"
	"	if (gp >= gn) { mid = 0.5 * (lp + m); grad = gp; }\n"
	"	else { mid = 0.5 * (ln + m); grad = gn; stepAcross = -stepAcross; }\n"
	"	vec2 along = runsH ? vec2(u_px.x, 0.0) : vec2(0.0, u_px.y);\n"
	"	vec2 onEdge = v_uv + (runsH ? vec2(0.0, stepAcross * 0.5) : vec2(stepAcross * 0.5, 0.0));\n"
	"	float stop = grad * 0.25;\n"
	"	vec2 pa = onEdge - along, pb = onEdge + along;\n"
	"	float da = lumaAt(pa) - mid, db = lumaAt(pb) - mid;\n"
	"	bool endA = abs(da) >= stop, endB = abs(db) >= stop;\n"
	"	for (int i = 1; i < 16; i++) {\n"
	"		if (i >= u_steps || (endA && endB)) break;\n"
	"		float stride = (i < 4) ? 1.0 : ((i < 8) ? 1.5 : ((i < 12) ? 2.0 : 4.0));\n"
	"		if (!endA) { pa -= along * stride; da = lumaAt(pa) - mid; endA = abs(da) >= stop; }\n"
	"		if (!endB) { pb += along * stride; db = lumaAt(pb) - mid; endB = abs(db) >= stop; }\n"
	"	}\n"
	"	float distA = runsH ? (v_uv.x - pa.x) : (v_uv.y - pa.y);\n"
	"	float distB = runsH ? (pb.x - v_uv.x) : (pb.y - v_uv.y);\n"
	"	bool aNearer = distA < distB;\n"
	/* Blend only toward an end where the step really turns back: the luma
	 * there must sit on the other side of the step's middle from this pixel. */
	"	bool turns = ((aNearer ? da : db) < 0.0) != (m < mid);\n"
	"	float edgeShift = turns ? 0.5 - min(distA, distB) / (distA + distB) : 0.0;\n"
	/* A lone pixel brighter or darker than all its neighbours has no edge to
	 * walk; it is pulled toward their average instead. */
	"	float avg = (2.0 * (n + s + e + w) + ne + nw + se + sw) / 12.0;\n"
	"	float sub = clamp(abs(avg - m) / range, 0.0, 1.0);\n"
	"	sub = (3.0 - 2.0 * sub) * sub * sub;\n"
	"	sub = sub * sub * u_q.z;\n"
	"	float shift = max(edgeShift, sub);\n"
	"	vec2 uv = v_uv + (runsH ? vec2(0.0, stepAcross * shift) : vec2(stepAcross * shift, 0.0));\n"
	"	fragColor = vec4(textureLod(s_src, uv, 0.0).rgb, c0.a);\n"
	"}\n"
	"#endif\n";

static ShaderID s_aaProg = (ShaderID)-1;
static int      s_aaFailed = 0;
static GLint    s_aaLoc[3];
static GLuint   s_aaFBO = 0, s_aaTex = 0;
static int      s_aaW = 0, s_aaH = 0;

static int GR_AaEnsure(void)
{
	if (s_aaFailed || g_internalFBO == 0 || s_internalW <= 0 || s_internalH <= 0)
		return 0;
	if (s_aaProg == (ShaderID)-1)
	{
		GR_InitPostProcess();
		s_aaProg = GR_Shader_Compile(s_aaSrc);
		if (s_aaProg == (ShaderID)-1 || s_aaProg == 0)
		{
			s_aaFailed = 1;
			eprintf("[AA] shader did not build: post_aa stays off\n");
			return 0;
		}
		glUseProgram(s_aaProg);
		glUniform1i(glGetUniformLocation(s_aaProg, "s_src"), 14);
		s_aaLoc[0] = glGetUniformLocation(s_aaProg, "u_px");
		s_aaLoc[1] = glGetUniformLocation(s_aaProg, "u_q");
		s_aaLoc[2] = glGetUniformLocation(s_aaProg, "u_steps");
		glUseProgram(0);
		g_PreviousShader = (ShaderID)-1;
	}
	if (s_aaFBO != 0 && s_aaW == s_internalW && s_aaH == s_internalH)
		return 1;

	if (s_aaFBO)
	{
		glDeleteFramebuffers(1, &s_aaFBO);
		glDeleteTextures(1, &s_aaTex);
		s_aaFBO = s_aaTex = 0;
	}
	s_aaW = s_internalW;
	s_aaH = s_internalH;
	glGenFramebuffers(1, &s_aaFBO);
	glGenTextures(1, &s_aaTex);
	glBindTexture(GL_TEXTURE_2D, s_aaTex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_aaW, s_aaH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, 0);
	g_lastBoundTexture = (TextureID)-1;
	glBindFramebuffer(GL_FRAMEBUFFER, s_aaFBO);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_aaTex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		s_aaFailed = 1;
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	eprintf("[AA] post target %dx%d %s\n", s_aaW, s_aaH, s_aaFailed ? "INCOMPLETE - post_aa stays off" : "ready");
	if (s_aaFailed)
	{
		glDeleteFramebuffers(1, &s_aaFBO);
		glDeleteTextures(1, &s_aaTex);
		s_aaFBO = s_aaTex = 0;
		return 0;
	}
	return 1;
}

extern "C" void PsyX_PostAA(int worldValid)
{
	GLint prevVp[4];
	int   slot;

	if (s_mpDumpArmed >= 0 && s_mpDumpArmed == s_mpDumpNext && (!g_PsyX_PostAA || !GR_MpWorldOk(worldValid)))
	{
		GR_MpDumpColor("after");
		s_mpDumpNext++;
		s_mpDumpArmed = -1;
	}
	if (!g_PsyX_PostAA || !worldValid || !begin_scene_flag || g_grIsGLES || g_PcNativeRender || s_overlayToWindow ||
	    s_screenFboOverride != 0 || g_internalFBO == 0)
		return;
	if (!GR_AaEnsure())
		return;

	slot = GR_PtBegin(PT_AA);
	glGetIntegerv(GL_VIEWPORT, prevVp);
	glDisable(GL_SCISSOR_TEST);
	/* Resolves the multisampled scene into something a shader can read. */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_aaFBO);
	glBlitFramebuffer(0, 0, s_aaW, s_aaH, 0, 0, s_aaW, s_aaH, GL_COLOR_BUFFER_BIT, GL_NEAREST);

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_STENCIL_TEST);
	glBindVertexArray(g_postVAO);
	glActiveTexture(GL_TEXTURE14);
	glBindTexture(GL_TEXTURE_2D, s_aaTex);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	glViewport(0, 0, s_aaW, s_aaH);
	glUseProgram(s_aaProg);
	glUniform2f(s_aaLoc[0], 1.0f / (float)s_aaW, 1.0f / (float)s_aaH);
	if (g_PsyX_PostAA >= 2)
	{
		glUniform3f(s_aaLoc[1], 0.125f, 0.0312f, 0.75f);
		glUniform1i(s_aaLoc[2], 16);
	}
	else
	{
		glUniform3f(s_aaLoc[1], 0.166f, 0.0625f, 0.5f);
		glUniform1i(s_aaLoc[2], 10);
	}
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glBindVertexArray(0);
	glActiveTexture(GL_TEXTURE14);
	glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE0);
	glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
	glEnable(GL_STENCIL_TEST);
	glUseProgram(0);
	GR_PtEnd(slot);
	if (s_mpDumpArmed >= 0 && s_mpDumpArmed == s_mpDumpNext)
	{
		GR_MpDumpColor("after");
		s_mpDumpNext++;
		s_mpDumpArmed = -1;
	}
	g_PreviousShader       = (ShaderID)-1;
	g_lastBoundTexture     = (TextureID)-1;
	g_PreviousBlendMode    = -999;
	g_PreviousDepthMode    = -999;
	g_PreviousStencilMode  = -999;
	g_PreviousScissorState = -999;
}

#else

extern "C" void PsyX_PostAA(int worldValid) { (void)worldValid; }

#endif
