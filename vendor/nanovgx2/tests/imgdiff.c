//
// Compares a rendered PNG with a reference PNG.
//
//   imgdiff reference.png actual.png diff.png
//
// A pixel differs when any channel differs by more than 8. The images match when at most
// 0.2% of the pixels differ, which allows small anti-aliasing differences between GPUs and
// drivers. On a mismatch, diff.png shows the differing pixels in red over a faded actual image.
// Exit code: 0 match, 1 mismatch, 2 error.
//
#include <stdio.h>
#include <stdlib.h>
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define CHANNEL_TOLERANCE 8
#define MAX_DIFFERING 0.002

int main(int argc, char** argv)
{
	int rw, rh, aw, ah, n, i, c, differing = 0, worst = 0;
	unsigned char *ref, *act, *diff;

	if (argc != 4) {
		fprintf(stderr, "usage: imgdiff reference.png actual.png diff.png\n");
		return 2;
	}
	ref = stbi_load(argv[1], &rw, &rh, &n, 4);
	if (ref == NULL) { fprintf(stderr, "cannot read reference %s\n", argv[1]); return 2; }
	act = stbi_load(argv[2], &aw, &ah, &n, 4);
	if (act == NULL) { fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
	if (rw != aw || rh != ah) {
		fprintf(stderr, "size %dx%d, reference %dx%d\n", aw, ah, rw, rh);
		return 1;
	}

	diff = (unsigned char*)malloc((size_t)aw * ah * 4);
	if (diff == NULL) return 2;
	for (i = 0; i < aw * ah; i++) {
		int d = 0;
		for (c = 0; c < 4; c++) {
			int e = abs(ref[i*4 + c] - act[i*4 + c]);
			if (e > d) d = e;
		}
		if (d > worst) worst = d;
		if (d > CHANNEL_TOLERANCE) {
			differing++;
			diff[i*4 + 0] = 255; diff[i*4 + 1] = 0; diff[i*4 + 2] = 0;
		} else {
			for (c = 0; c < 3; c++) diff[i*4 + c] = (unsigned char)(192 + act[i*4 + c] / 4);
		}
		diff[i*4 + 3] = 255;
	}

	printf("%s: %d of %d pixels differ (largest channel difference %d)\n",
		   argv[2], differing, aw * ah, worst);
	if (differing > aw * ah * MAX_DIFFERING) {
		stbi_write_png(argv[3], aw, ah, 4, diff, aw * 4);
		printf("mismatch, see %s\n", argv[3]);
		return 1;
	}
	return 0;
}
