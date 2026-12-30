#pragma once
// Pointer-free transport. Every rectangle samples the producer's read-only
// atlas. The order is back to front. Frame IDs are 1 based.
enum { layerLimit = 4, presentationCount = 480 };
typedef struct {
    int x, y;
    unsigned sx, sy, width, height;
} Surface176;
typedef struct {
    unsigned sequence, count;
    Surface176 surfaces[layerLimit];
} Layout176;
typedef struct {
    Layout176 frames[presentationCount];
} Stream176;
