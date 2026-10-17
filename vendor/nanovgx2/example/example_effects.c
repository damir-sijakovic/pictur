//
// NanoVGX2 clipping, layer and shadow example (OpenGL ES 3 via GLFW).
//
//   example_effects [--png out.png] [--zoom N]
//
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#define GLFW_INCLUDE_ES3
#define GLFW_INCLUDE_GLEXT
#include <GLFW/glfw3.h>
#include "nanovgx.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovgx_gl.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define SHEET_W 960
#define SHEET_H 640

static void label(NVGcontext* vg, float x, float y, const char* text)
{
	nvgFontFace(vg, "sans");
	nvgFontSize(vg, 14.0f);
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	nvgText(vg, x, y, text, NULL);
}

static void stripes(NVGcontext* vg, float x, float y, float w, float h, float t)
{
	int i;
	for (i = 0; i < 14; i++) {
		nvgBeginPath(vg);
		nvgRect(vg, x - 40 + i * 24 + fmodf(t * 20.0f, 24.0f), y, 12, h);
		nvgFillColor(vg, nvgHSL(i / 14.0f, 0.6f, 0.55f));
		nvgFill(vg);
	}
	(void)w;
}

// Rounded and circular clips, a nested clip, and nvgSave/nvgRestore.
static void drawClipping(NVGcontext* vg, float x, float y, float t)
{
	label(vg, x, y, "nvgClip: rounded panel, nested circle, restore");
	y += 24;

	nvgSave(vg);
	nvgBeginPath(vg);
	nvgRoundedRect(vg, x, y, 260, 150, 24);
	nvgClip(vg);
	stripes(vg, x, y, 260, 150, t);

	nvgSave(vg);
	nvgBeginPath(vg);
	nvgCircle(vg, x + 200, y + 75, 50);
	nvgClip(vg);	// intersected with the rounded panel
	nvgBeginPath(vg);
	nvgRect(vg, x + 140, y, 200, 150);
	nvgFillColor(vg, nvgRGBA(20, 20, 30, 220));
	nvgFill(vg);
	nvgRestore(vg);

	// Back to the rounded clip only.
	nvgFontFace(vg, "bold");
	nvgFontSize(vg, 28.0f);
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
	nvgFillColor(vg, nvgRGB(255, 255, 255));
	nvgText(vg, x - 20, y + 75, "Clipped text runs off", NULL);
	nvgRestore(vg);

	// Unclipped again.
	nvgBeginPath(vg);
	nvgRoundedRect(vg, x + 0.5f, y + 0.5f, 259, 149, 24);
	nvgStrokeColor(vg, nvgRGBA(30, 30, 40, 160));
	nvgStroke(vg);
}

// Overlapping circles at 50%: per-shape alpha against a layer with group opacity.
static void drawGroupOpacity(NVGcontext* vg, float x, float y)
{
	NVGlayerEffect half = nvgLayerEffect(0.5f);
	int i;
	label(vg, x, y, "Per-shape alpha  vs  nvgBeginLayer opacity 0.5");
	y += 24;
	for (i = 0; i < 2; i++) {
		float ox = x + i * 150;
		if (i == 1) nvgBeginLayer(vg, &half);
		else nvgGlobalAlpha(vg, 0.5f);
		nvgBeginPath(vg);
		nvgCircle(vg, ox + 50, y + 60, 45);
		nvgFillColor(vg, nvgRGB(224, 49, 49));
		nvgFill(vg);
		nvgBeginPath(vg);
		nvgCircle(vg, ox + 90, y + 60, 45);
		nvgFillColor(vg, nvgRGB(25, 113, 194));
		nvgFill(vg);
		if (i == 1) nvgEndLayer(vg);
		else nvgGlobalAlpha(vg, 1.0f);
	}
}

static void card(NVGcontext* vg, float x, float y, const char* text)
{
	nvgBeginPath(vg);
	nvgRoundedRect(vg, x, y, 180, 100, 12);
	nvgFillColor(vg, nvgRGB(255, 255, 255));
	nvgFill(vg);
	nvgFontFace(vg, "sans");
	nvgFontSize(vg, 16.0f);
	nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
	nvgFillColor(vg, nvgRGB(30, 30, 40));
	nvgText(vg, x + 90, y + 50, text, NULL);
}

// Drop shadows and blur.
static void drawShadows(NVGcontext* vg, float x, float y)
{
	NVGlayerEffect e;
	label(vg, x, y, "Drop shadows and blur");
	y += 28;

	e = nvgLayerShadow(nvgRGBA(0, 0, 0, 110), 24, 0, 8);
	nvgBeginLayer(vg, &e);
	card(vg, x, y, "Soft shadow");
	nvgEndLayer(vg);

	e = nvgLayerShadow(nvgRGBA(25, 113, 194, 200), 8, 6, 6);
	nvgBeginLayer(vg, &e);
	card(vg, x + 210, y, "Coloured shadow");
	nvgEndLayer(vg);

	// Shadow under a star and text: any shape, not only rectangles.
	e = nvgLayerShadow(nvgRGBA(0, 0, 0, 140), 10, 4, 4);
	nvgBeginLayer(vg, &e);
	{
		int i;
		float cx = x + 520, cy = y + 50;
		nvgBeginPath(vg);
		for (i = 0; i < 10; i++) {
			float a = i * NVG_PI / 5 - NVG_PI / 2, r = (i & 1) ? 22.0f : 50.0f;
			if (i == 0) nvgMoveTo(vg, cx + cosf(a) * r, cy + sinf(a) * r);
			else nvgLineTo(vg, cx + cosf(a) * r, cy + sinf(a) * r);
		}
		nvgClosePath(vg);
		nvgFillColor(vg, nvgRGB(255, 212, 59));
		nvgFill(vg);
	}
	nvgFontFace(vg, "bold");
	nvgFontSize(vg, 36.0f);
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
	nvgFillColor(vg, nvgRGB(255, 255, 255));
	nvgText(vg, x + 600, y + 50, "Text", NULL);
	nvgEndLayer(vg);

	y += 140;
	label(vg, x, y, "Layer blur 0, 2, 6 px (standard deviation)");
	y += 24;
	{
		int i;
		for (i = 0; i < 3; i++) {
			static const float blurs[3] = { 0.0f, 2.0f, 6.0f };
			e = nvgLayerEffect(1.0f);
			e.blur = blurs[i];
			nvgBeginLayer(vg, &e);
			nvgFontFace(vg, "bold");
			nvgFontSize(vg, 40.0f);
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
			nvgFillColor(vg, nvgRGB(112, 72, 232));
			nvgText(vg, x + i * 200, y, "Blur", NULL);
			nvgEndLayer(vg);
		}
	}
}

// A clip inside a layer with a shadow: a rounded avatar with a shadow.
static void drawCombined(NVGcontext* vg, float x, float y, float t)
{
	NVGlayerEffect e = nvgLayerShadow(nvgRGBA(0, 0, 0, 120), 16, 0, 6);
	label(vg, x, y, "Clip inside a shadowed layer");
	y += 24;
	nvgBeginLayer(vg, &e);
	nvgBeginPath(vg);
	nvgCircle(vg, x + 70, y + 70, 60);
	nvgClip(vg);
	nvgBeginPath(vg);
	nvgRect(vg, x, y, 140, 140);
	nvgFillColor(vg, nvgRGB(255, 255, 255));
	nvgFill(vg);
	stripes(vg, x, y, 140, 140, t);
	nvgEndLayer(vg);
}

static void draw(NVGcontext* vg, float t)
{
	drawClipping(vg, 20, 16, t);
	drawGroupOpacity(vg, 340, 16);
	drawCombined(vg, 700, 16, t);
	drawShadows(vg, 20, 230);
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
	stbi_write_png(out, w * zoom, h * zoom, 4, big, w * zoom * 4);
	printf("saved %s\n", out);
	free(big);
}

int main(int argc, char** argv)
{
	GLFWwindow* window;
	NVGcontext* vg;
	const char* png = NULL;
	int zoom = 0, i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--png") == 0 && i+1 < argc) png = argv[++i];
		else if (strcmp(argv[i], "--zoom") == 0 && i+1 < argc) zoom = atoi(argv[++i]);
	}

	if (!glfwInit()) return 1;
	glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
	glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_FALSE);
	glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
	window = glfwCreateWindow(SHEET_W, SHEET_H, "NanoVGX2 effects", NULL, NULL);
	if (!window) {
		glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
		window = glfwCreateWindow(SHEET_W, SHEET_H, "NanoVGX2 effects", NULL, NULL);
	}
	if (!window) { glfwTerminate(); return 1; }
	glfwMakeContextCurrent(window);
	glfwSwapInterval(1);

	vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
	if (vg == NULL) { printf("Could not init nanovgx2.\n"); return 1; }
	if (nvgCreateFont(vg, "sans", FONT_DIR "/Roboto-Regular.ttf") < 0 ||
		nvgCreateFont(vg, "bold", FONT_DIR "/Roboto-Bold.ttf") < 0) {
		printf("Could not load the Roboto fonts from %s\n", FONT_DIR);
		return 1;
	}

	while (!glfwWindowShouldClose(window)) {
		int winWidth, winHeight, fbWidth, fbHeight;
		float t = png ? 0.0f : (float)glfwGetTime();
		glfwGetWindowSize(window, &winWidth, &winHeight);
		glfwGetFramebufferSize(window, &fbWidth, &fbHeight);

		glViewport(0, 0, fbWidth, fbHeight);
		glClearColor(0.93f, 0.94f, 0.95f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

		nvgBeginFrame(vg, winWidth, winHeight, (float)fbWidth / (float)winWidth);
		draw(vg, t);
		nvgEndFrame(vg);

		if (png) {
			size_t stride = (size_t)fbWidth * 4;
			unsigned char* px = (unsigned char*)malloc(stride * fbHeight);
			unsigned char* flipped = (unsigned char*)malloc(stride * fbHeight);
			glReadPixels(0, 0, fbWidth, fbHeight, GL_RGBA, GL_UNSIGNED_BYTE, px);
			for (i = 0; i < fbHeight; i++)
				memcpy(&flipped[i * stride], &px[(size_t)(fbHeight - 1 - i) * stride], stride);
			stbi_write_png(png, fbWidth, fbHeight, 4, flipped, (int)stride);
			printf("saved %s\n", png);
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
