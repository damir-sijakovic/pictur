//
// NanoVGX2 core tests with a fake back-end, no GPU needed: clip fallbacks and the clip
// commands a back-end receives, layer fallbacks and layer bounds.
//
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "nanovgx.h"

static int failures = 0, checks = 0;
static const char* current = "";

static void expectTrue(int cond, const char* what)
{
	checks++;
	if (!cond) {
		printf("FAIL %s: %s\n", current, what);
		failures++;
	}
}

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

// ---- fake back-end ----

static NVGscissor lastScissor;
static NVGpaint lastPaint;
static char clipLog[256];		// 'R' = clip reset, 'C' = clip with a path
static int clipAnswer = 1;		// what renderClip returns
static int layerBegins, layerEnds;
static float lastBounds[4];
static float lastAlpha;

static int fakeCreate(void* u) { (void)u; return 1; }
static int fakeCreateTexture(void* u, int type, int w, int h, int flags, const unsigned char* d)
{
	static int id = 0;
	(void)u; (void)type; (void)w; (void)h; (void)flags; (void)d;
	return ++id;
}
static int fakeDeleteTexture(void* u, int image) { (void)u; (void)image; return 1; }
static int fakeUpdateTexture(void* u, int image, int x, int y, int w, int h, const unsigned char* d)
{
	(void)u; (void)image; (void)x; (void)y; (void)w; (void)h; (void)d;
	return 1;
}
static int fakeTextureSize(void* u, int image, int* w, int* h) { (void)u; (void)image; *w = 512; *h = 512; return 1; }
static void fakeViewport(void* u, float w, float h, float r) { (void)u; (void)w; (void)h; (void)r; }
static void fakeNone(void* u) { (void)u; }
static void fakeFill(void* u, NVGpaint* paint, NVGcompositeOperationState op, NVGscissor* scissor, float fringe,
					 const float* bounds, const NVGpath* paths, int npaths)
{
	(void)u; (void)op; (void)fringe; (void)bounds; (void)paths; (void)npaths;
	lastScissor = *scissor;
	lastPaint = *paint;
}
static void fakeStroke(void* u, NVGpaint* paint, NVGcompositeOperationState op, NVGscissor* scissor, float fringe,
					   float width, const NVGpath* paths, int npaths)
{
	(void)u; (void)paint; (void)op; (void)scissor; (void)fringe; (void)width; (void)paths; (void)npaths;
}
static void fakeTriangles(void* u, NVGpaint* paint, NVGcompositeOperationState op, NVGscissor* scissor,
						  const NVGvertex* verts, int nverts, float fringe)
{
	(void)u; (void)paint; (void)op; (void)scissor; (void)verts; (void)nverts; (void)fringe;
}
static int fakeClip(void* u, const NVGpath* paths, int npaths, float fringe)
{
	size_t n = strlen(clipLog);
	(void)u; (void)fringe;
	if (n + 1 < sizeof(clipLog)) {
		clipLog[n] = paths == NULL ? 'R' : 'C';
		clipLog[n + 1] = '\0';
	}
	if (paths != NULL && npaths < 1) printf("FAIL %s: clip without paths\n", current);
	return clipAnswer;
}
static int fakeLayerBegin(void* u) { (void)u; layerBegins++; return 1; }
static void fakeLayerEnd(void* u, const NVGlayerEffect* e, float alpha, NVGcompositeOperationState op, const float* b)
{
	(void)u; (void)e; (void)op;
	layerEnds++;
	lastAlpha = alpha;
	memcpy(lastBounds, b, sizeof(lastBounds));
}

static NVGcontext* create(int withClip, int withLayers)
{
	NVGparams p;
	memset(&p, 0, sizeof(p));
	p.renderCreate = fakeCreate;
	p.renderCreateTexture = fakeCreateTexture;
	p.renderDeleteTexture = fakeDeleteTexture;
	p.renderUpdateTexture = fakeUpdateTexture;
	p.renderGetTextureSize = fakeTextureSize;
	p.renderViewport = fakeViewport;
	p.renderCancel = fakeNone;
	p.renderFlush = fakeNone;
	p.renderFill = fakeFill;
	p.renderStroke = fakeStroke;
	p.renderTriangles = fakeTriangles;
	p.renderDelete = fakeNone;
	p.edgeAntiAlias = 1;
	if (withClip) p.renderClip = fakeClip;
	if (withLayers) {
		p.renderLayerBegin = fakeLayerBegin;
		p.renderLayerEnd = fakeLayerEnd;
	}
	return nvgCreateInternal(&p);
}

static void fillRect(NVGcontext* vg, float x, float y, float w, float h)
{
	nvgBeginPath(vg);
	nvgRect(vg, x, y, w, h);
	nvgFill(vg);
}

static void clipRect(NVGcontext* vg, float x, float y, float w, float h)
{
	nvgBeginPath(vg);
	nvgRect(vg, x, y, w, h);
	nvgClip(vg);
}

static void testClipFallback(void)
{
	NVGcontext* vg = create(0, 0);
	current = "clip without back-end support";
	nvgBeginFrame(vg, 200, 200, 1.0f);
	clipRect(vg, 20, 20, 100, 60);
	fillRect(vg, 0, 0, 200, 200);
	expectTrue(near(lastScissor.extent[0], 50) && near(lastScissor.extent[1], 30), "scissor is the clip's bounds");
	expectTrue(near(lastScissor.xform[4], 70) && near(lastScissor.xform[5], 50), "scissor centre");
	nvgSave(vg);
	clipRect(vg, 0, 0, 40, 40);
	fillRect(vg, 0, 0, 200, 200);
	expectTrue(near(lastScissor.extent[0], 10) && near(lastScissor.extent[1], 10), "nested clip intersects");
	nvgRestore(vg);
	fillRect(vg, 0, 0, 200, 200);
	expectTrue(near(lastScissor.extent[0], 50), "nvgRestore restores it");
	nvgEndFrame(vg);
	nvgDeleteInternal(vg);

	vg = create(1, 0);
	current = "back-end that declines clipping";
	clipAnswer = 0;
	clipLog[0] = '\0';
	nvgBeginFrame(vg, 200, 200, 1.0f);
	clipRect(vg, 20, 20, 100, 60);
	fillRect(vg, 0, 0, 200, 200);
	expectTrue(near(lastScissor.extent[0], 50), "falls back to the scissor");
	expectTrue(strcmp(clipLog, "R") == 0, "asked once, then no clip commands");
	nvgEndFrame(vg);
	nvgDeleteInternal(vg);
	clipAnswer = 1;
}

static void testClipCommands(void)
{
	NVGcontext* vg = create(1, 0);
	current = "clip commands";
	clipLog[0] = '\0';
	nvgBeginFrame(vg, 200, 200, 1.0f);
	fillRect(vg, 0, 0, 10, 10);				// no clip yet: nothing sent
	expectTrue(strcmp(clipLog, "") == 0, "no clip, no commands");

	clipRect(vg, 20, 20, 100, 100);			// support check: R
	expectTrue(strcmp(clipLog, "R") == 0, "support check only, clip sent lazily");
	fillRect(vg, 0, 0, 10, 10);				// R C
	expectTrue(strcmp(clipLog, "RRC") == 0, "reset and clip before the first draw");
	fillRect(vg, 0, 0, 10, 10);
	expectTrue(strcmp(clipLog, "RRC") == 0, "unchanged clip is not resent");

	nvgSave(vg);
	clipRect(vg, 50, 50, 100, 100);
	fillRect(vg, 0, 0, 10, 10);				// adds one: C
	expectTrue(strcmp(clipLog, "RRCC") == 0, "nested clip adds only the new path");
	nvgRestore(vg);
	fillRect(vg, 0, 0, 10, 10);				// rebuild: R C
	expectTrue(strcmp(clipLog, "RRCCRC") == 0, "restore rebuilds the earlier clip");
	nvgResetClip(vg);
	fillRect(vg, 0, 0, 10, 10);				// R
	expectTrue(strcmp(clipLog, "RRCCRCR") == 0, "nvgResetClip turns it off");
	nvgEndFrame(vg);

	clipLog[0] = '\0';
	nvgBeginFrame(vg, 200, 200, 1.0f);
	fillRect(vg, 0, 0, 10, 10);
	expectTrue(strcmp(clipLog, "") == 0, "a new frame starts without a clip");
	nvgEndFrame(vg);
	nvgDeleteInternal(vg);
}

static void testLayers(void)
{
	NVGcontext* vg = create(0, 0);
	NVGlayerEffect e = nvgLayerEffect(0.5f);

	current = "layers without back-end support";
	nvgBeginFrame(vg, 200, 200, 1.0f);
	nvgFillColor(vg, nvgRGBA(255, 0, 0, 255));
	nvgBeginLayer(vg, &e);
	fillRect(vg, 0, 0, 10, 10);
	expectTrue(near(lastPaint.innerColor.a, 0.5f), "opacity becomes per-shape alpha");
	nvgEndLayer(vg);
	fillRect(vg, 0, 0, 10, 10);
	expectTrue(near(lastPaint.innerColor.a, 1.0f), "and is restored after the layer");
	nvgEndFrame(vg);
	nvgDeleteInternal(vg);

	vg = create(0, 1);
	current = "layers";
	layerBegins = layerEnds = 0;
	nvgBeginFrame(vg, 200, 200, 1.0f);
	nvgGlobalAlpha(vg, 0.8f);
	nvgBeginLayer(vg, &e);
	fillRect(vg, 20, 30, 40, 50);
	expectTrue(near(lastPaint.innerColor.a, 1.0f), "inside a layer, shapes are opaque");
	nvgEndLayer(vg);
	expectTrue(layerBegins == 1 && layerEnds == 1, "one begin, one end");
	expectTrue(near(lastAlpha, 0.4f), "composited with opacity times global alpha");
	expectTrue(lastBounds[0] <= 20 && lastBounds[1] <= 30 && lastBounds[2] >= 60 && lastBounds[3] >= 80,
			   "bounds contain what was drawn");
	expectTrue(lastBounds[0] > 15 && lastBounds[2] < 65, "bounds are tight");

	e = nvgLayerShadow(nvgRGBA(0, 0, 0, 255), 10.0f, 30.0f, 0.0f);
	nvgBeginLayer(vg, &e);
	fillRect(vg, 20, 30, 40, 50);
	nvgEndLayer(vg);
	expectTrue(lastBounds[2] >= 60 + 30 + 15 - 1, "bounds include the offset, blurred shadow");

	nvgBeginLayer(vg, NULL);
	nvgEndLayer(vg);
	expectTrue(lastBounds[0] >= lastBounds[2], "empty layer has empty bounds");

	{
		int i;
		layerBegins = layerEnds = 0;
		for (i = 0; i < 10; i++) nvgBeginLayer(vg, NULL);
		for (i = 0; i < 10; i++) nvgEndLayer(vg);
		expectTrue(layerBegins == 8 && layerEnds == 8, "layers past 8 are drawn without a layer");
	}
	layerBegins = layerEnds = 0;
	nvgBeginLayer(vg, NULL);
	nvgEndFrame(vg);
	expectTrue(layerEnds == 1, "nvgEndFrame closes open layers");
	nvgDeleteInternal(vg);
}

int main(void)
{
	testClipFallback();
	testClipCommands();
	testLayers();
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
