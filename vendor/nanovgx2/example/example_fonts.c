//
// NanoVGX2 font comparison sheet (OpenGL ES 3 via GLFW).
//
//   example_fonts [--slug | --lcd] [--png out.png] [--zoom N]
//
// --slug renders all fonts with Slug (NVG_FONT_SLUG) instead of the glyph atlas.
// --lcd renders all fonts with subpixel (LCD) glyphs (NVG_FONT_LCD).
// --png renders one frame to a PNG and exits. --zoom also writes out_xN.png, the same image
// scaled up N times without filtering, for checking single pixels.
//
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>
#include "nanovgx.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovgx_gl.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#ifndef RENDERER_NAME
#define RENDERER_NAME "stb_truetype"
#endif

#define SHEET_W 1120
#define SHEET_H 760

static const char* sample = "The quick brown fox jumps over the lazy dog 0123456789";
static int fontMode = NVG_FONT_ATLAS;

static void heading(NVGcontext* vg, float x, float y, const char* text)
{
	nvgFontFace(vg, "medium");
	nvgFontSize(vg, 15.0f);
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	nvgText(vg, x, y, text, NULL);
}

// Draws text and the box nvgTextBounds() reports for it, to check the metrics.
static void boxedText(NVGcontext* vg, float x, float y, const char* text)
{
	float b[4];
	nvgTextBounds(vg, x, y, text, NULL, b);
	nvgBeginPath(vg);
	nvgRect(vg, b[0] - 0.5f, b[1] - 0.5f, b[2] - b[0] + 1, b[3] - b[1] + 1);
	nvgStrokeColor(vg, nvgRGBA(230, 70, 70, 120));
	nvgStrokeWidth(vg, 1.0f);
	nvgStroke(vg);
	nvgText(vg, x, y, text, NULL);
}

static void drawBitmapFont(NVGcontext* vg, float x, float y)
{
	static const float sizes[] = { 6, 12, 18, 24 };
	NVGcolorStop stops[3];
	char label[32];
	int i;

	heading(vg, x, y, "Bitmap 3x5 (nvgCreateFontBitmap(vg, \"tiny\", NULL)), red = nvgTextBounds");
	y += 26;

	nvgFontFace(vg, "tiny");
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
	for (i = 0; i < 4; i++) {
		nvgFontSize(vg, sizes[i]);
		nvgFillColor(vg, nvgRGB(30, 30, 40));
		snprintf(label, sizeof(label), "%dX", (int)sizes[i] / 6);
		nvgText(vg, x, y, label, NULL);
		boxedText(vg, x + 40, y, "THE QUICK BROWN FOX 0123456789 !?#%+-=<>()");
		y += sizes[i] + 6;
	}

	// Lowercase is drawn with the uppercase glyphs.
	nvgFontSize(vg, 12);
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	nvgText(vg, x, y, "lowercase: hello world", NULL);

	// Non-integer scale (1.5x) is anti-aliased.
	nvgText(vg, x + 300, y, "1.5X:", NULL);
	nvgFontSize(vg, 9);
	nvgText(vg, x + 340, y + 1, "FRACTIONAL SIZE 9", NULL);
	y += 22;

	// Gradient paint and rotation.
	stops[0].offset = 0.0f; stops[0].color = nvgRGB(59, 91, 219);  stops[0].hint = 0;
	stops[1].offset = 0.5f; stops[1].color = nvgRGB(112, 72, 232); stops[1].hint = 0;
	stops[2].offset = 1.0f; stops[2].color = nvgRGB(194, 37, 92);  stops[2].hint = 0;
	nvgFontSize(vg, 24);
	nvgFillPaint(vg, nvgLinearGradientStops(vg, x, 0, x + 330, 0, stops, 3, 0));
	nvgText(vg, x, y, "GRADIENT TEXT", NULL);

	nvgSave(vg);
	nvgTranslate(vg, x + 400, y + 10);
	nvgRotate(vg, nvgDegToRad(-10));
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	nvgFontSize(vg, 18);
	nvgText(vg, 0, 0, "ROTATED 10", NULL);
	nvgRestore(vg);
	y += 40;

	// font.js title bar.
	nvgBeginPath(vg);
	nvgRect(vg, x, y, 300, 28);
	nvgFillColor(vg, nvgRGB(0x2C, 0x3E, 0x50));
	nvgFill(vg);
	nvgFontSize(vg, 12);
	nvgFillColor(vg, nvgRGB(255, 255, 255));
	nvgText(vg, x + 6, y + 9, "INSPECTOR", NULL);
	nvgBeginPath(vg);
	nvgRect(vg, x + 300 - 23, y + 5, 18, 18);
	nvgFillColor(vg, nvgRGB(0xE7, 0x4C, 0x3C));
	nvgFill(vg);
}

static void drawTrueType(NVGcontext* vg, float x, float y, float w, NVGcolor bg, NVGcolor fg)
{
	static const char* faces[] = { "light", "regular", "medium", "bold" };
	static const float sizes[] = { 9, 10, 11, 12, 13, 14, 16 };
	int f, s;

	nvgBeginPath(vg);
	nvgRect(vg, x - 8, y - 6, w, 4 * 7 * 15 + 4 * 6 + 6);
	nvgFillColor(vg, bg);
	nvgFill(vg);

	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
	for (f = 0; f < 4; f++) {
		for (s = 0; s < 7; s++) {
			char label[32];
			y += 15;
			nvgFontFace(vg, "regular");
			nvgFontSize(vg, 10);
			nvgFillColor(vg, nvgTransRGBA(fg, 140));
			snprintf(label, sizeof(label), "%s %g", faces[f], sizes[s]);
			nvgText(vg, x, y, label, NULL);
			nvgFontFace(vg, faces[f]);
			nvgFontSize(vg, sizes[s]);
			nvgFillColor(vg, fg);
			nvgText(vg, x + 78, y, sample, NULL);
		}
		y += 6;
	}
}

// Transformed text: where atlas glyphs get resampled and Slug glyphs are drawn exactly.
static void drawTransforms(NVGcontext* vg, float x, float y)
{
	heading(vg, x, y, "Transforms");
	nvgFontFace(vg, "regular");
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
	nvgFillColor(vg, nvgRGB(30, 30, 40));

	nvgSave(vg);
	nvgTranslate(vg, x, y + 60);
	nvgRotate(vg, nvgDegToRad(-12));
	nvgFontSize(vg, 16);
	nvgText(vg, 0, 0, "Rotated 12 degrees, 16 px", NULL);
	nvgRestore(vg);

	nvgSave(vg);
	nvgTranslate(vg, x, y + 92);
	nvgSkewX(vg, nvgDegToRad(-15));
	nvgFontSize(vg, 16);
	nvgText(vg, 0, 0, "Skewed 15 degrees, 16 px", NULL);
	nvgRestore(vg);

	nvgSave(vg);
	nvgTranslate(vg, x, y + 112);
	nvgScale(vg, 2.5f, 2.5f);
	nvgFontSize(vg, 12);
	nvgText(vg, 0, 12, "12 px scaled 2.5x", NULL);
	nvgRestore(vg);

	nvgFontFace(vg, "bold");
	nvgFontSize(vg, 64);
	nvgText(vg, x, y + 214, "Ag 64px", NULL);
}

// nvgTextContrast: the same text thinner, unchanged and bolder.
static void drawContrast(NVGcontext* vg, float x, float y)
{
	static const float amounts[] = { -0.3f, 0.0f, 0.3f };
	char label[48];
	int i;
	nvgSave(vg);
	nvgFontFace(vg, "regular");
	nvgFontSize(vg, 11);
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	for (i = 0; i < 3; i++) {
		nvgTextContrast(vg, amounts[i]);
		snprintf(label, sizeof(label), "nvgTextContrast %+.1f: The quick brown fox", amounts[i]);
		nvgText(vg, x, y + i * 14, label, NULL);
	}
	nvgRestore(vg);
}

static void draw(NVGcontext* vg)
{
	char title[96];
	if (fontMode == NVG_FONT_SLUG)
		snprintf(title, sizeof(title), "Roboto, Slug mode");
	else if (fontMode == NVG_FONT_LCD)
		snprintf(title, sizeof(title), "Roboto, LCD mode, rendered with %s", RENDERER_NAME);
	else
		snprintf(title, sizeof(title), "Roboto, atlas mode, rendered with %s", RENDERER_NAME);

	drawBitmapFont(vg, 16, 12);
	drawTransforms(vg, 760, 12);
	drawContrast(vg, 340, 186);

	heading(vg, 16, 256, title);
	drawTrueType(vg, 24, 282, 544, nvgRGB(255, 255, 255), nvgRGB(20, 20, 24));
	drawTrueType(vg, 576, 282, 536, nvgRGB(32, 34, 40), nvgRGB(235, 235, 240));
}

static void writePng(const char* path, const unsigned char* rgba, int w, int h)
{
	stbi_write_png(path, w, h, 4, rgba, w * 4);
	printf("saved %s\n", path);
}

static void writeZoomed(const char* path, const unsigned char* rgba, int w, int h, int zoom)
{
	char out[1024];
	const char* dot = strrchr(path, '.');
	int n = dot ? (int)(dot - path) : (int)strlen(path);
	unsigned char* big = (unsigned char*)malloc((size_t)w * zoom * h * zoom * 4);
	int x, y;
	if (big == NULL) return;
	for (y = 0; y < h * zoom; y++)
		for (x = 0; x < w * zoom; x++)
			memcpy(&big[((size_t)y * w * zoom + x) * 4], &rgba[((size_t)(y / zoom) * w + x / zoom) * 4], 4);
	snprintf(out, sizeof(out), "%.*s_x%d.png", n, path, zoom);
	writePng(out, big, w * zoom, h * zoom);
	free(big);
}

int main(int argc, char** argv)
{
	GLFWwindow* window;
	NVGcontext* vg;
	const char* png = NULL;
	int zoom = 0;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--png") == 0 && i+1 < argc) png = argv[++i];
		else if (strcmp(argv[i], "--zoom") == 0 && i+1 < argc) zoom = atoi(argv[++i]);
		else if (strcmp(argv[i], "--slug") == 0) fontMode = NVG_FONT_SLUG;
		else if (strcmp(argv[i], "--lcd") == 0) fontMode = NVG_FONT_LCD;
	}

	if (!glfwInit()) return 1;
	glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
	// The sheet is meant to be compared pixel for pixel, so keep it at 1:1.
	glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_FALSE);
	glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
	window = glfwCreateWindow(SHEET_W, SHEET_H, "NanoVGX2 fonts (" RENDERER_NAME ")", NULL, NULL);
	if (!window) {
		glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
		window = glfwCreateWindow(SHEET_W, SHEET_H, "NanoVGX2 fonts (" RENDERER_NAME ")", NULL, NULL);
	}
	if (!window) { glfwTerminate(); return 1; }
	glfwMakeContextCurrent(window);
	glfwSwapInterval(1);

	vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
	if (vg == NULL) { printf("Could not init nanovgx2.\n"); return 1; }
	if (nvgCreateFontMode(vg, "light", FONT_DIR "/Roboto-Light.ttf", fontMode) < 0 ||
		nvgCreateFontMode(vg, "regular", FONT_DIR "/Roboto-Regular.ttf", fontMode) < 0 ||
		nvgCreateFontMode(vg, "medium", FONT_DIR "/Roboto-Medium.ttf", fontMode) < 0 ||
		nvgCreateFontMode(vg, "bold", FONT_DIR "/Roboto-Bold.ttf", fontMode) < 0) {
		printf("Could not load the Roboto fonts from %s\n", FONT_DIR);
		return 1;
	}
	i = nvgCreateFontBitmap(vg, "tiny", NULL);
	if (i < 0) {
		printf("Could not create the bitmap font.\n");
		return 1;
	}
	nvgSetFontMode(vg, i, fontMode);

	while (!glfwWindowShouldClose(window)) {
		int winWidth, winHeight, fbWidth, fbHeight;
		glfwGetWindowSize(window, &winWidth, &winHeight);
		glfwGetFramebufferSize(window, &fbWidth, &fbHeight);

		glViewport(0, 0, fbWidth, fbHeight);
		glClearColor(0.93f, 0.94f, 0.95f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

		nvgBeginFrame(vg, winWidth, winHeight, (float)fbWidth / (float)winWidth);
		draw(vg);
		nvgEndFrame(vg);

		if (png) {
			size_t stride = (size_t)fbWidth * 4;
			unsigned char* px = (unsigned char*)malloc(stride * fbHeight);
			unsigned char* flipped = (unsigned char*)malloc(stride * fbHeight);
			glReadPixels(0, 0, fbWidth, fbHeight, GL_RGBA, GL_UNSIGNED_BYTE, px);
			// GL rows are bottom-up
			for (i = 0; i < fbHeight; i++)
				memcpy(&flipped[i * stride], &px[(size_t)(fbHeight - 1 - i) * stride], stride);
			writePng(png, flipped, fbWidth, fbHeight);
			if (zoom > 1) writeZoomed(png, flipped, fbWidth, fbHeight, zoom);
			free(px);
			free(flipped);
			break;
		}

		glfwSwapBuffers(window);
		glfwPollEvents();
	}

	nvgDeleteGLES3(vg);
	glfwTerminate();
	return 0;
}
