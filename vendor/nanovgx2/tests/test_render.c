//
// NanoVGX2 rendering tests: clipping, layers, shadows and blur, checked by reading back
// pixels. Needs an OpenGL ES 3 context (a hidden GLFW window), or a desktop GL 3.2 core
// context when built with TEST_GL3; exits with 77 (skipped) when none can be created.
//
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef TEST_GL3
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include "nanovgx.h"
#define NANOVG_GL3_IMPLEMENTATION
#include "nanovgx_gl.h"
#define nvgCreateTest nvgCreateGL3
#define nvgDeleteTest nvgDeleteGL3
#else
#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>
#include "nanovgx.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovgx_gl.h"
#define nvgCreateTest nvgCreateGLES3
#define nvgDeleteTest nvgDeleteGLES3
#endif

#define W 256
#define H 256

static NVGcontext* vg;
static unsigned char pixels[W * H * 4];
static int failures = 0, checks = 0;
static const char* current = "";

typedef void (*DrawFn)(void);

// Renders one frame on a white background and reads it back, top row first.
static void frame(DrawFn draw)
{
	unsigned char row[W * 4];
	int y;
	glViewport(0, 0, W, H);
	glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	nvgBeginFrame(vg, W, H, 1.0f);
	draw();
	nvgEndFrame(vg);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	for (y = 0; y < H / 2; y++) {
		memcpy(row, &pixels[y * W * 4], W * 4);
		memcpy(&pixels[y * W * 4], &pixels[(H - 1 - y) * W * 4], W * 4);
		memcpy(&pixels[(H - 1 - y) * W * 4], row, W * 4);
	}
}

static const unsigned char* px(int x, int y) { return &pixels[(y * W + x) * 4]; }

// Checks that pixel (x, y) is (r, g, b) within 'tol' per channel.
static void expectRGB(int x, int y, int r, int g, int b, int tol, const char* what)
{
	const unsigned char* p = px(x, y);
	checks++;
	if (abs(p[0] - r) > tol || abs(p[1] - g) > tol || abs(p[2] - b) > tol) {
		printf("FAIL %s: %s at (%d,%d) is %d,%d,%d, expected %d,%d,%d (+-%d)\n",
			   current, what, x, y, p[0], p[1], p[2], r, g, b, tol);
		failures++;
	}
}

static void expectTrue(int cond, const char* what)
{
	checks++;
	if (!cond) {
		printf("FAIL %s: %s\n", current, what);
		failures++;
	}
}

static void rect(float x, float y, float w, float h, NVGcolor c)
{
	nvgBeginPath(vg);
	nvgRect(vg, x, y, w, h);
	nvgFillColor(vg, c);
	nvgFill(vg);
}

#define RED nvgRGB(255, 0, 0)
#define BLUE nvgRGB(0, 0, 255)
#define GREEN nvgRGB(0, 255, 0)
#define BLACK nvgRGB(0, 0, 0)

// ---- clipping ----

static void drawClipRect(void)
{
	nvgBeginPath(vg);
	nvgRect(vg, 20, 20, 100, 100);
	nvgClip(vg);
	rect(0, 0, W, H, RED);
}

static void drawClipNested(void)
{
	nvgBeginPath(vg);
	nvgRect(vg, 20, 20, 100, 100);		// A
	nvgClip(vg);
	nvgSave(vg);
	nvgBeginPath(vg);
	nvgRect(vg, 70, 70, 100, 100);		// B, overlaps A in 70..120
	nvgClip(vg);
	rect(0, 0, W, H, BLUE);				// only in A and B
	nvgRestore(vg);
	rect(20, 20, 30, 30, GREEN);		// in A only, after restore
	nvgResetClip(vg);
	rect(200, 200, 20, 20, BLACK);		// no clip
}

static void drawClipCircle(void)
{
	rect(0, 0, W, H, BLACK);
	nvgBeginPath(vg);
	nvgCircle(vg, 128, 128, 60);
	nvgClip(vg);
	rect(0, 0, W, H, nvgRGB(255, 255, 255));
}

static void drawClipTransformed(void)
{
	nvgTranslate(vg, 128, 128);
	nvgRotate(vg, NVG_PI / 4);
	nvgBeginPath(vg);
	nvgRect(vg, -40, -40, 80, 80);		// a diamond on screen
	nvgClip(vg);
	nvgResetTransform(vg);
	rect(0, 0, W, H, RED);
}

static void testClipping(void)
{
	int y, x, partial = 0;

	current = "clip rect";
	frame(drawClipRect);
	expectRGB(60, 60, 255, 0, 0, 1, "inside");
	expectRGB(10, 10, 255, 255, 255, 0, "outside top-left");
	expectRGB(150, 150, 255, 255, 255, 0, "outside bottom-right");
	expectRGB(21, 60, 255, 0, 0, 1, "just inside the left edge");
	expectRGB(18, 60, 255, 255, 255, 1, "just outside the left edge");

	current = "nested clip and restore";
	frame(drawClipNested);
	expectRGB(95, 95, 0, 0, 255, 1, "inside A and B");
	expectRGB(40, 100, 255, 255, 255, 0, "inside A only, before restore");
	expectRGB(140, 140, 255, 255, 255, 0, "inside B only");
	expectRGB(35, 35, 0, 255, 0, 1, "after restore, inside A");
	expectRGB(210, 210, 0, 0, 0, 1, "after nvgResetClip");

	current = "anti-aliased circle clip";
	frame(drawClipCircle);
	expectRGB(128, 128, 255, 255, 255, 0, "centre");
	expectRGB(20, 20, 0, 0, 0, 0, "outside");
	for (y = 60; y < 196; y++)
		for (x = 60; x < 196; x++)
			if (px(x, y)[0] > 20 && px(x, y)[0] < 235) partial++;
	expectTrue(partial > 100, "the circle edge has anti-aliased pixels");
	expectTrue(partial < 1500, "anti-aliasing stays at the edge");

	current = "transformed clip";
	frame(drawClipTransformed);
	expectRGB(128, 128, 255, 0, 0, 1, "centre of the diamond");
	expectRGB(128, 80, 255, 0, 0, 1, "top corner area (rotated)");
	expectRGB(90, 90, 255, 255, 255, 0, "outside the diamond, inside the unrotated square");
}

// ---- layers ----

static void drawPerShapeAlpha(void)
{
	nvgGlobalAlpha(vg, 0.5f);
	rect(40, 40, 100, 100, RED);
	rect(90, 90, 100, 100, RED);
}

static void drawGroupOpacity(void)
{
	NVGlayerEffect e = nvgLayerEffect(0.5f);
	nvgBeginLayer(vg, &e);
	rect(40, 40, 100, 100, RED);
	rect(90, 90, 100, 100, RED);
	nvgEndLayer(vg);
}

static void drawNestedLayers(void)
{
	NVGlayerEffect e = nvgLayerEffect(0.5f);
	nvgBeginLayer(vg, &e);
	nvgBeginLayer(vg, &e);
	rect(40, 40, 100, 100, RED);
	nvgEndLayer(vg);
	rect(160, 160, 40, 40, RED);	// only in the outer layer
	nvgEndLayer(vg);
}

static void drawLayerState(void)
{
	NVGlayerEffect e = nvgLayerEffect(1.0f);
	nvgFillColor(vg, BLUE);
	nvgBeginLayer(vg, &e);
	nvgFillColor(vg, RED);			// restored by nvgEndLayer
	nvgEndLayer(vg);
	nvgBeginPath(vg);
	nvgRect(vg, 10, 10, 20, 20);
	nvgFill(vg);
}

static void drawUnbalanced(void)
{
	NVGlayerEffect e = nvgLayerEffect(0.5f);
	nvgBeginLayer(vg, &e);
	rect(10, 10, 20, 20, RED);
	// no nvgEndLayer: nvgEndFrame closes it
}

static void testLayers(void)
{
	current = "per-shape alpha (reference)";
	frame(drawPerShapeAlpha);
	expectRGB(60, 60, 255, 128, 128, 2, "single shape");
	expectRGB(115, 115, 255, 64, 64, 2, "overlap is darker");

	current = "group opacity";
	frame(drawGroupOpacity);
	expectRGB(60, 60, 255, 128, 128, 2, "single shape");
	expectRGB(115, 115, 255, 128, 128, 2, "overlap is the same as a single shape");
	expectRGB(20, 20, 255, 255, 255, 0, "outside");

	current = "nested layers";
	frame(drawNestedLayers);
	expectRGB(60, 60, 255, 191, 191, 2, "0.5 * 0.5");
	expectRGB(180, 180, 255, 128, 128, 2, "outer layer only");

	current = "layer saves and restores state";
	frame(drawLayerState);
	expectRGB(20, 20, 0, 0, 255, 1, "fill colour from before the layer");

	current = "unbalanced layer";
	frame(drawUnbalanced);
	expectRGB(20, 20, 255, 128, 128, 2, "closed by nvgEndFrame");
}

// ---- shadows and blur ----

static void drawHardShadow(void)
{
	NVGlayerEffect e = nvgLayerShadow(BLACK, 0.0f, 10.0f, 10.0f);
	nvgBeginLayer(vg, &e);
	rect(50, 50, 40, 40, RED);
	nvgEndLayer(vg);
}

static void drawSoftShadow(void)
{
	NVGlayerEffect e = nvgLayerShadow(BLACK, 20.0f, 0.0f, 0.0f);
	nvgBeginLayer(vg, &e);
	rect(80, 80, 96, 96, RED);
	nvgEndLayer(vg);
}

static void drawBlur(void)
{
	NVGlayerEffect e = nvgLayerEffect(1.0f);
	e.blur = 4.0f;
	nvgBeginLayer(vg, &e);
	rect(64, 64, 128, 128, BLACK);
	nvgEndLayer(vg);
}

static void drawClippedShadow(void)
{
	NVGlayerEffect e = nvgLayerShadow(BLACK, 0.0f, 20.0f, 0.0f);
	nvgBeginPath(vg);
	nvgRect(vg, 0, 0, 100, H);
	nvgClip(vg);
	nvgBeginLayer(vg, &e);			// composited through the clip
	rect(40, 40, 40, 40, RED);
	nvgEndLayer(vg);
}

static void testShadows(void)
{
	current = "hard shadow";
	frame(drawHardShadow);
	expectRGB(70, 70, 255, 0, 0, 1, "shape on top of its shadow");
	expectRGB(95, 95, 0, 0, 0, 1, "shadow, offset by (10, 10)");
	expectRGB(45, 45, 255, 255, 255, 0, "outside");
	expectRGB(55, 95, 255, 255, 255, 1, "left of the offset shadow");

	current = "soft shadow";
	frame(drawSoftShadow);
	expectRGB(128, 128, 255, 0, 0, 1, "shape");
	expectTrue(px(70, 128)[0] < 230 && px(70, 128)[0] > 20, "shadow fades out beyond the edge");
	expectTrue(px(60, 128)[0] > px(70, 128)[0], "and gets lighter further out");
	expectRGB(10, 10, 255, 255, 255, 1, "far outside");

	current = "blur";
	frame(drawBlur);
	expectRGB(128, 128, 0, 0, 0, 2, "centre");
	expectTrue(abs(px(64, 128)[0] - 128) < 24, "about half at the edge");
	expectRGB(40, 128, 255, 255, 255, 2, "far outside");

	current = "layer composited through a clip";
	frame(drawClippedShadow);
	expectRGB(60, 60, 255, 0, 0, 1, "shape");
	expectRGB(90, 60, 0, 0, 0, 1, "shadow inside the clip");
	expectRGB(105, 60, 255, 255, 255, 0, "shadow outside the clip is cut");
}

// ---- the caller's framebuffer and viewport ----

static void drawInViewport(void)
{
	NVGlayerEffect e = nvgLayerShadow(BLACK, 0.0f, 5.0f, 5.0f);
	nvgBeginPath(vg);
	nvgRect(vg, 10, 10, 50, 50);
	nvgClip(vg);
	nvgBeginLayer(vg, &e);
	rect(0, 0, 40, 40, RED);
	nvgEndLayer(vg);
}

static void testUserTarget(void)
{
	GLuint fbo, tex, rb;
	GLint bound = 0, vp[4];
	unsigned char p[4];

	current = "own framebuffer and viewport";
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 200, 200, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 200, 200);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb);
	expectTrue(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "test framebuffer");

	glViewport(0, 0, 200, 200);
	glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	glViewport(40, 30, 100, 100);		// draw into part of it
	nvgBeginFrame(vg, 100, 100, 1.0f);
	drawInViewport();
	nvgEndFrame(vg);

	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
	glGetIntegerv(GL_VIEWPORT, vp);
	expectTrue(bound == (GLint)fbo, "framebuffer binding restored");
	expectTrue(vp[0] == 40 && vp[1] == 30 && vp[2] == 100 && vp[3] == 100, "viewport restored");

	// Canvas (x, y) is framebuffer (40 + x, 30 + 99 - y), GL rows bottom-up.
	glReadPixels(40 + 25, 30 + 99 - 25, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	checks++;
	if (!(p[0] > 250 && p[1] < 5 && p[2] < 5)) { printf("FAIL %s: shape at canvas (25,25) is %d,%d,%d\n", current, p[0], p[1], p[2]); failures++; }
	glReadPixels(40 + 42, 30 + 99 - 42, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	checks++;
	if (!(p[0] < 5 && p[1] < 5 && p[2] < 5)) { printf("FAIL %s: shadow at canvas (42,42) is %d,%d,%d\n", current, p[0], p[1], p[2]); failures++; }
	glReadPixels(40 + 5, 30 + 99 - 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	checks++;
	if (!(p[0] < 5 && p[1] < 5 && p[2] > 250)) { printf("FAIL %s: clipped area at canvas (5,5) is %d,%d,%d\n", current, p[0], p[1], p[2]); failures++; }
	glReadPixels(20, 20, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	checks++;
	if (!(p[0] < 5 && p[1] < 5 && p[2] > 250)) { printf("FAIL %s: outside the viewport is %d,%d,%d\n", current, p[0], p[1], p[2]); failures++; }

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDeleteFramebuffers(1, &fbo);
	glDeleteRenderbuffers(1, &rb);
	glDeleteTextures(1, &tex);
}

int main(void)
{
	GLFWwindow* window;
	GLenum err;

	if (!glfwInit()) { printf("SKIP: no GLFW\n"); return 77; }
#ifdef TEST_GL3
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
	glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
	glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
	glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
	glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
	glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_FALSE);
	window = glfwCreateWindow(W, H, "nanovgx2 tests", NULL, NULL);
	if (!window) {
		glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
		window = glfwCreateWindow(W, H, "nanovgx2 tests", NULL, NULL);
	}
	if (!window) { printf("SKIP: no OpenGL context\n"); glfwTerminate(); return 77; }
	glfwMakeContextCurrent(window);
#ifdef TEST_GL3
	glewExperimental = GL_TRUE;
	if (glewInit() != GLEW_OK) { printf("SKIP: GLEW\n"); return 77; }
	glGetError();	// glewInit can leave GL_INVALID_ENUM on core profiles
	{
		// A core profile draws nothing without a vertex array object.
		GLuint vao;
		glGenVertexArrays(1, &vao);
		glBindVertexArray(vao);
	}
#endif
	printf("%s\n", (const char*)glGetString(GL_VERSION));

	vg = nvgCreateTest(NVG_ANTIALIAS | NVG_STENCIL_STROKES | NVG_DEBUG);
	if (vg == NULL) { printf("FAIL: creating the NanoVG context\n"); return 1; }

	testClipping();
	testLayers();
	testShadows();
	testUserTarget();

	while ((err = glGetError()) != GL_NO_ERROR) {
		printf("FAIL: GL error 0x%x\n", err);
		failures++;
	}

	nvgDeleteTest(vg);
	glfwTerminate();
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
