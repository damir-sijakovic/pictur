// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only AND MIT
// Fluid Paint (https://github.com/dli/paint), ported to OpenGL ES 3 for Pictur.
//
// The MIT License (MIT)
// Copyright (c) 2017 David Li (http://david.li)
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of
// the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
// OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include "gfx/GpuOilPaint.hpp"

#include "doc/OilPaint.hpp"

#define GLFW_INCLUDE_ES3
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace pictur::gpu {

namespace {

// Fluid Paint's constants (brush.js, simulator.js, paint.js).
constexpr int kVertices = 10;           // VERTICES_PER_BRISTLE
constexpr int kMaxBristles = 100;       // MAX_BRISTLE_COUNT
constexpr int kSplatsPerSegment = 8;    // SPLATS_PER_SEGMENT
constexpr float kBristleLength = 4.5f;  // BRISTLE_LENGTH (times the brush scale)
constexpr float kBristleJitter = 0.5f;  // BRISTLE_JITTER
constexpr int kIterations = 20;         // ITERATIONS
constexpr float kGravity = 30;          // GRAVITY
constexpr float kDamping = 0.75f;       // BRUSH_DAMPING
constexpr float kStiffnessVariation = 0.3f;
constexpr int kPreviousSpeeds = 15;     // N_PREVIOUS_SPEEDS
constexpr float kBrushHeight = 2;       // BRUSH_HEIGHT (times the scale)
constexpr float kZThreshold = 0.13333f; // Z_THRESHOLD (times the scale)
constexpr float kSplatVelocityScale = 0.14f;
constexpr float kSplatRadius = 0.05f;
constexpr float kThinMinAlpha = 0.002f, kThinMaxAlpha = 0.08f, kThickMinAlpha = 0.002f, kThickMaxAlpha = 0.025f;
constexpr int kJacobiIterations = 2;    // PRESSURE_JACOBI_ITERATIONS
constexpr int kFramesToSimulate = 60;   // FRAMES_TO_SIMULATE
constexpr float kSplatPadding = 4.5f, kSpeedPadding = 1.1f;
constexpr float kNormalScale = 7, kRoughness = 0.075f, kF0 = 0.05f, kSpecularScale = 0.5f, kDiffuseScale = 0.15f;
constexpr int kLut = 33; // RGB to RYB table size

// ---- shaders (Fluid Paint's, in GLSL ES 3.00) ----------------------------------------------------------------

constexpr const char* kHeader = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler3D;\n";
constexpr const char* kFullscreenVs = "void main() {\n"
                                      "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                                      "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                                      "}\n";

// brush: project.frag
constexpr const char* kProject = "uniform sampler2D u_positionsTexture, u_velocitiesTexture;\n"
                                 "uniform float u_damping, u_gravity;\n"
                                 "out vec4 color;\n"
                                 "void main() {\n"
                                 "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                                 "    vec3 position = texelFetch(u_positionsTexture, p, 0).rgb;\n"
                                 "    vec3 velocity = texelFetch(u_velocitiesTexture, p, 0).rgb;\n"
                                 "    velocity *= u_damping;\n"
                                 "    velocity += vec3(0.0, 0.0, -u_gravity);\n"
                                 "    color = vec4(position + velocity, 1.0);\n"
                                 "}\n";
// brush: setbristles.frag (the jittered sunflower; sqrt kept from going below zero)
constexpr const char* kSetBristles = "uniform vec3 u_brushPosition;\n"
                                     "uniform float u_brushScale, u_bristleCount, u_bristleLength, u_verticesPerBristle, u_jitter;\n"
                                     "uniform sampler2D u_randomsTexture;\n"
                                     "out vec4 color;\n"
                                     "const float PHI = 1.618033988749895;\n"
                                     "const float PI = 3.14159265;\n"
                                     "void main() {\n"
                                     "    vec4 randoms = texelFetch(u_randomsTexture, ivec2(gl_FragCoord.xy), 0);\n"
                                     "    float bristleIndex = floor(gl_FragCoord.x);\n"
                                     "    float vertexIndex = floor(gl_FragCoord.y);\n"
                                     "    float theta = (bristleIndex + (randoms.z - 0.5) * u_jitter) * 2.0 * PI / (PHI * PHI);\n"
                                     "    float r = sqrt(max(0.0, bristleIndex + (randoms.w - 0.5) * u_jitter)) / sqrt(u_bristleCount);\n"
                                     "    float spacing = u_bristleLength / (u_verticesPerBristle - 1.0);\n"
                                     "    vec3 brushSpaceBristlePosition = vec3(r * cos(theta), r * sin(theta), -vertexIndex * spacing);\n"
                                     "    color = vec4(u_brushPosition + brushSpaceBristlePosition * u_brushScale, 1.0);\n"
                                     "}\n";
// brush: distanceconstraint.frag
constexpr const char* kDistance = "uniform int u_pass;\n"
                                  "uniform sampler2D u_positionsTexture;\n"
                                  "uniform float u_pointCount, u_targetDistance;\n"
                                  "out vec4 color;\n"
                                  "void main() {\n"
                                  "    int x = int(gl_FragCoord.x);\n"
                                  "    float index = floor(gl_FragCoord.y);\n"
                                  "    float myWeight = index < 0.1 ? 0.0 : 1.0;\n"
                                  "    vec3 myPosition = texelFetch(u_positionsTexture, ivec2(x, int(index)), 0).rgb;\n"
                                  "    float otherIndex;\n"
                                  "    if (mod(index, 2.0) < 0.01) otherIndex = u_pass == 0 ? index + 1.0 : index - 1.0;\n"
                                  "    else otherIndex = u_pass == 0 ? index - 1.0 : index + 1.0;\n"
                                  "    float otherWeight = otherIndex < 0.1 ? 0.0 : 1.0;\n"
                                  "    vec3 newPosition = myPosition;\n"
                                  "    if (otherIndex >= 0.0 && otherIndex < u_pointCount) {\n"
                                  "        vec3 otherPosition = texelFetch(u_positionsTexture, ivec2(x, int(otherIndex)), 0).rgb;\n"
                                  "        float currentDistance = distance(myPosition, otherPosition);\n"
                                  "        vec3 towards = (otherPosition - myPosition) / max(currentDistance, 0.01);\n"
                                  "        if (myWeight + otherWeight > 0.0)\n"
                                  "            newPosition = myPosition + (myWeight / (myWeight + otherWeight)) * (currentDistance - u_targetDistance) * towards;\n"
                                  "    }\n"
                                  "    color = vec4(newPosition, 1.0);\n"
                                  "}\n";
// brush: bendingconstraint.frag
constexpr const char* kBending = "uniform sampler2D u_positionsTexture, u_randomsTexture;\n"
                                 "uniform float u_pointCount;\n"
                                 "uniform int u_pass;\n"
                                 "uniform float u_stiffnessVariation;\n"
                                 "out vec4 color;\n"
                                 "float length2(vec3 v) { return dot(v, v); }\n"
                                 "void main() {\n"
                                 "    int x = int(gl_FragCoord.x);\n"
                                 "    float index = gl_FragCoord.y;\n"
                                 "    float baseIndex = floor((index - float(u_pass)) / 3.0) * 3.0 + float(u_pass);\n"
                                 "    index = floor(index);\n"
                                 "    vec4 current = texelFetch(u_positionsTexture, ivec2(x, int(index)), 0);\n"
                                 "    color = current;\n"
                                 "    if (baseIndex >= 0.0 && baseIndex < u_pointCount - 2.0) {\n"
                                 "        float aIndex = baseIndex, bIndex = baseIndex + 1.0, cIndex = baseIndex + 2.0;\n"
                                 "        vec3 aPos = texelFetch(u_positionsTexture, ivec2(x, int(aIndex)), 0).rgb;\n"
                                 "        float aW = aIndex < 0.1 ? 0.0 : 1.0;\n"
                                 "        vec3 bPos = texelFetch(u_positionsTexture, ivec2(x, int(bIndex)), 0).rgb;\n"
                                 "        float bW = 1.0;\n"
                                 "        vec3 cPos = texelFetch(u_positionsTexture, ivec2(x, int(cIndex)), 0).rgb;\n"
                                 "        float cW = 1.0;\n"
                                 "        vec3 r1 = (bPos - aPos) / max(distance(aPos, bPos), 0.0001);\n"
                                 "        vec3 r2 = (cPos - bPos) / max(distance(bPos, cPos), 0.0001);\n"
                                 "        float constraint = dot(r1, r2) - 1.0;\n"
                                 "        float random = texelFetch(u_randomsTexture, ivec2(x, 0), 0).g;\n"
                                 "        float stiffness = random * u_stiffnessVariation;\n"
                                 "        if (constraint > -1.0) {\n"
                                 "            vec3 gradA = (dot(r1, r2) * r1 - r2) / max(distance(aPos, bPos), 0.0001);\n"
                                 "            vec3 gradC = (-dot(r1, r2) * r2 + r1) / max(distance(bPos, cPos), 0.0001);\n"
                                 "            vec3 gradB = -gradA - gradC;\n"
                                 "            float s = stiffness * constraint / max(aW * length2(gradA) + bW * length2(gradB) + cW * length2(gradC), 0.0001);\n"
                                 "            if (index == aIndex) color = vec4(aPos - s * gradA * aW, 0.0);\n"
                                 "            else if (index == bIndex) color = vec4(bPos - s * gradB * bW, 0.0);\n"
                                 "            else if (index == cIndex) color = vec4(cPos - s * gradC * cW, 0.0);\n"
                                 "        }\n"
                                 "    }\n"
                                 "}\n";
// brush: planeconstraint.frag
constexpr const char* kPlane = "uniform sampler2D u_positionsTexture;\n"
                               "out vec4 color;\n"
                               "void main() {\n"
                               "    vec3 position = texelFetch(u_positionsTexture, ivec2(gl_FragCoord.xy), 0).rgb;\n"
                               "    if (position.z < 0.0) position.z *= 0.5;\n"
                               "    color = vec4(position, 1.0);\n"
                               "}\n";
// brush: updatevelocity.frag
constexpr const char* kUpdateVelocity = "uniform sampler2D u_positionsTexture, u_projectedPositionsTexture;\n"
                                        "out vec4 color;\n"
                                        "void main() {\n"
                                        "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
                                        "    color = vec4(texelFetch(u_projectedPositionsTexture, p, 0).rgb - texelFetch(u_positionsTexture, p, 0).rgb, 1.0);\n"
                                        "}\n";

// splat.vert: a quad along the way a point of a bristle moved this frame (points between the vertices taken as
// their mix, as Fluid Paint's linear filtering gives).
constexpr const char* kSplatVs = "in vec4 a_splatCoordinates;\n" // (bristle, vertex + t, quad x, quad y)
                                 "uniform vec2 u_paintingDimensions;\n"
                                 "uniform float u_splatRadius, u_zThreshold;\n"
                                 "uniform sampler2D u_positionsTexture, u_previousPositionsTexture;\n"
                                 "out vec2 v_coordinates, v_previousPosition, v_position, v_quadPosition;\n"
                                 "#ifdef VELOCITY\n"
                                 "uniform sampler2D u_velocitiesTexture, u_previousVelocitiesTexture;\n"
                                 "out vec2 v_velocity, v_previousVelocity;\n"
                                 "#endif\n"
                                 "vec3 at(sampler2D t) {\n"
                                 "    int b = int(a_splatCoordinates.x);\n"
                                 "    int i = int(floor(a_splatCoordinates.y));\n"
                                 "    float k = a_splatCoordinates.y - float(i);\n"
                                 "    return mix(texelFetch(t, ivec2(b, i), 0).rgb, texelFetch(t, ivec2(b, min(i + 1, 9)), 0).rgb, k);\n"
                                 "}\n"
                                 "void main() {\n"
                                 "    vec2 coordinates = a_splatCoordinates.zw;\n"
                                 "    vec3 position = at(u_positionsTexture);\n"
                                 "    vec3 previousPosition = at(u_previousPositionsTexture);\n"
                                 "    if (position.z > u_zThreshold) {\n"
                                 "        position = vec3(100000000.0, 1000000.0, 100000000.0);\n"
                                 "        previousPosition = vec3(100000000.0, 1000000.0, 100000000.0);\n"
                                 "    }\n"
                                 "    vec2 planarPosition = position.xy, previousPlanarPosition = previousPosition.xy;\n"
                                 "    vec2 mid = (planarPosition + previousPlanarPosition) * 0.5;\n"
                                 "    float dist = distance(previousPlanarPosition, planarPosition);\n"
                                 "    vec2 direction = dist > 0.0 ? (planarPosition - previousPlanarPosition) / dist : vec2(1.0, 0.0);\n"
                                 "    vec2 tangent = vec2(-direction.y, direction.x);\n"
                                 "    vec2 finalPosition = mid + coordinates.x * direction * (dist * 0.5 + u_splatRadius) + coordinates.y * tangent * u_splatRadius;\n"
                                 "    v_previousPosition = previousPlanarPosition;\n"
                                 "    v_position = planarPosition;\n"
                                 "    v_quadPosition = finalPosition;\n"
                                 "    v_coordinates = coordinates;\n"
                                 "    gl_Position = vec4(-1.0 + 2.0 * finalPosition / u_paintingDimensions, 0.0, 1.0);\n"
                                 "#ifdef VELOCITY\n"
                                 "    v_velocity = at(u_velocitiesTexture).xy;\n"
                                 "    v_previousVelocity = at(u_previousVelocitiesTexture).xy;\n"
                                 "#endif\n"
                                 "}\n";
// splat.frag (and, with MARK, the mark of where paint went)
constexpr const char* kSplatFs = "uniform float u_splatRadius;\n"
                                 "#ifdef VELOCITY\n"
                                 "in vec2 v_previousVelocity, v_velocity;\n"
                                 "uniform float u_velocityScale;\n"
                                 "#else\n"
                                 "uniform vec4 u_splatColor;\n"
                                 "#endif\n"
                                 "in vec2 v_previousPosition, v_position, v_quadPosition, v_coordinates;\n"
                                 "out vec4 color;\n"
                                 "float distanceToLine(vec2 a, vec2 b, vec2 p) {\n"
                                 "    float dist = distance(a, b);\n"
                                 "    if (dist <= 0.0) return distance(p, a);\n"
                                 "    vec2 direction = (b - a) / dist;\n"
                                 "    float projectedDistance = clamp(dot(p - a, direction), 0.0, dist);\n"
                                 "    return distance(p, a + projectedDistance * direction);\n"
                                 "}\n"
                                 "vec2 clampVelocity(vec2 vel) {\n"
                                 "    float MAX_SPEED = 2.0;\n"
                                 "    float speed = length(vel);\n"
                                 "    if (speed > MAX_SPEED) vel *= MAX_SPEED / speed;\n"
                                 "    return vel;\n"
                                 "}\n"
                                 "void main() {\n"
                                 "    float splatDistance = distanceToLine(v_previousPosition, v_position, v_quadPosition);\n"
                                 "    float multiplier = max(1.0 - splatDistance / u_splatRadius, 0.0);\n"
                                 "#if defined(MARK)\n"
                                 "    if (multiplier <= 0.0) discard;\n"
                                 "    color = vec4(1.0);\n"
                                 "#elif defined(VELOCITY)\n"
                                 "    vec2 velocity = mix(v_previousVelocity, v_velocity, v_coordinates.x * 0.5 + 0.5);\n"
                                 "    color = vec4(clampVelocity(velocity * u_velocityScale), 0.0, multiplier);\n"
                                 "#else\n"
                                 "    color = vec4(u_splatColor.rgb, u_splatColor.a * multiplier);\n"
                                 "#endif\n"
                                 "}\n";

// The fluid (texel coordinates are image pixels; texelFetch beyond the texture clamped to it, as CLAMP_TO_EDGE).
constexpr const char* kFluidCommon = "uniform vec2 u_resolution;\n"
                                     "out vec4 color;\n"
                                     "vec4 fetch(sampler2D t, vec2 p) {\n"
                                     "    ivec2 i = clamp(ivec2(floor(p)), ivec2(0), ivec2(u_resolution) - 1);\n"
                                     "    return texelFetch(t, i, 0);\n"
                                     "}\n";
// advect.frag (RK2)
constexpr const char* kAdvect = "uniform sampler2D u_velocityTexture, u_inputTexture;\n"
                                "uniform float u_deltaTime, u_dissipation;\n"
                                "uniform vec2 u_min, u_max;\n"
                                "void main() {\n"
                                "    vec2 coordinates = gl_FragCoord.xy;\n"
                                "    vec2 velocity = texture(u_velocityTexture, coordinates / u_resolution).rg * 100.0;\n"
                                "    vec2 halfCoordinates = coordinates - velocity * 0.5 * u_deltaTime;\n"
                                "    vec2 halfVelocity = texture(u_velocityTexture, clamp(halfCoordinates, u_min, u_max) / u_resolution).rg * 100.0;\n"
                                "    vec2 finalCoordinates = coordinates - halfVelocity * u_deltaTime;\n"
                                "    color = texture(u_inputTexture, clamp(finalCoordinates, u_min, u_max) / u_resolution) * u_dissipation;\n"
                                "}\n";
// divergence.frag
constexpr const char* kDivergence = "uniform sampler2D u_velocityTexture;\n"
                                    "void main() {\n"
                                    "    vec2 p = gl_FragCoord.xy;\n"
                                    "    vec2 left = fetch(u_velocityTexture, p + vec2(-1.0, 0.0)).rg;\n"
                                    "    vec2 right = fetch(u_velocityTexture, p + vec2(1.0, 0.0)).rg;\n"
                                    "    vec2 bottom = fetch(u_velocityTexture, p + vec2(0.0, -1.0)).rg;\n"
                                    "    vec2 top = fetch(u_velocityTexture, p + vec2(0.0, 1.0)).rg;\n"
                                    "    color = vec4(((right.x - left.x) + (top.y - bottom.y)) / 2.0, 0.0, 0.0, 0.0);\n"
                                    "}\n";
// jacobi.frag
constexpr const char* kJacobi = "uniform sampler2D u_pressureTexture, u_divergenceTexture;\n"
                                "void main() {\n"
                                "    vec2 p = gl_FragCoord.xy;\n"
                                "    float divergenceCenter = fetch(u_divergenceTexture, p).r;\n"
                                "    float left = fetch(u_pressureTexture, p + vec2(-1.0, 0.0)).r;\n"
                                "    float right = fetch(u_pressureTexture, p + vec2(1.0, 0.0)).r;\n"
                                "    float bottom = fetch(u_pressureTexture, p + vec2(0.0, -1.0)).r;\n"
                                "    float top = fetch(u_pressureTexture, p + vec2(0.0, 1.0)).r;\n"
                                "    color = vec4((left + right + bottom + top - divergenceCenter) / 4.0, 0.0, 0.0, 0.0);\n"
                                "}\n";
// subtract.frag
constexpr const char* kSubtract = "uniform sampler2D u_pressureTexture, u_velocityTexture;\n"
                                  "void main() {\n"
                                  "    vec2 p = gl_FragCoord.xy;\n"
                                  "    float left = fetch(u_pressureTexture, p + vec2(-1.0, 0.0)).r;\n"
                                  "    float right = fetch(u_pressureTexture, p + vec2(1.0, 0.0)).r;\n"
                                  "    float bottom = fetch(u_pressureTexture, p + vec2(0.0, -1.0)).r;\n"
                                  "    float top = fetch(u_pressureTexture, p + vec2(0.0, 1.0)).r;\n"
                                  "    vec2 gradient = vec2(right - left, top - bottom) / 2.0;\n"
                                  "    color = vec4(fetch(u_velocityTexture, p).rg - gradient, 0.0, 0.0);\n"
                                  "}\n";
// Pictur: where the paint changed in this step (advection moved it), for writing back only what the paint reached.
constexpr const char* kMarkChanged = "uniform sampler2D u_before, u_after;\n"
                                     "void main() {\n"
                                     "    vec2 p = gl_FragCoord.xy;\n"
                                     "    vec4 d = abs(fetch(u_after, p) - fetch(u_before, p));\n"
                                     "    if (max(max(d.r, d.g), max(d.b, d.a)) < 1.0 / 1024.0) discard;\n"
                                     "    color = vec4(1.0);\n"
                                     "}\n";
// Pictur: the paint made from the layer's pixels (RYB through the table; Digital stores 1 - rgb as Fluid Paint's
// RGB model reads it), no height.
constexpr const char* kInit = "uniform sampler2D u_layer;\n"
                              "uniform sampler3D u_lut;\n"
                              "uniform int u_natural;\n"
                              "void main() {\n"
                              "    vec3 c = texelFetch(u_layer, ivec2(gl_FragCoord.xy), 0).rgb;\n"
                              "    vec3 ryb = u_natural == 1 ? texture(u_lut, c * (32.0 / 33.0) + 0.5 / 33.0).rgb : vec3(1.0 - c.g, 1.0 - c.r, 1.0 - c.b);\n"
                              "    color = vec4(ryb, 0.0);\n"
                              "}\n";
// painting.frag: RYB to RGB on the cube, Sobel normals of the height, diffuse light and a GGX highlight. Pictur: only
// where paint went (alpha 0 elsewhere, else 1 + the paint's cover), lit relative to flat paint, which keeps its colour.
constexpr const char* kPainting = "uniform sampler2D u_paintTexture, u_marks;\n"
                                  "uniform float u_normalScale, u_roughness, u_F0, u_diffuseScale, u_specularScale;\n"
                                  "uniform vec3 u_lightDirection;\n"
                                  "uniform int u_natural;\n"
                                  "vec3 trilinearInterpolate(vec3 p, vec3 v000, vec3 v100, vec3 v010, vec3 v001, vec3 v101, vec3 v011, vec3 v110, vec3 v111) {\n"
                                  "    return v000 * (1.0 - p.x) * (1.0 - p.y) * (1.0 - p.z) + v100 * p.x * (1.0 - p.y) * (1.0 - p.z) +\n"
                                  "           v010 * (1.0 - p.x) * p.y * (1.0 - p.z) + v001 * (1.0 - p.x) * (1.0 - p.y) * p.z +\n"
                                  "           v101 * p.x * (1.0 - p.y) * p.z + v011 * (1.0 - p.x) * p.y * p.z +\n"
                                  "           v110 * p.x * p.y * (1.0 - p.z) + v111 * p.x * p.y * p.z;\n"
                                  "}\n"
                                  "vec3 rybToRgb(vec3 ryb) {\n"
                                  "    if (u_natural == 0) return 1.0 - ryb.yxz;\n"
                                  "    return trilinearInterpolate(clamp(ryb, 0.0, 1.0), vec3(1.0, 1.0, 1.0), vec3(1.0, 0.0, 0.0), vec3(0.163, 0.373, 0.6),\n"
                                  "        vec3(1.0, 1.0, 0.0), vec3(1.0, 0.5, 0.0), vec3(0.0, 0.66, 0.2), vec3(0.5, 0.0, 0.5), vec3(0.2, 0.094, 0.0));\n"
                                  "}\n"
                                  "float getHeight(vec2 p) { return fetch(u_paintTexture, p).a; }\n"
                                  "vec2 computeGradient(vec2 p) {\n"
                                  "    float topLeft = getHeight(p + vec2(-1.0, 1.0)), top = getHeight(p + vec2(0.0, 1.0)), topRight = getHeight(p + vec2(1.0, 1.0));\n"
                                  "    float left = getHeight(p + vec2(-1.0, 0.0)), right = getHeight(p + vec2(1.0, 0.0));\n"
                                  "    float bottomLeft = getHeight(p + vec2(-1.0, -1.0)), bottom = getHeight(p + vec2(0.0, -1.0)), bottomRight = getHeight(p + vec2(1.0, -1.0));\n"
                                  "    return vec2(1.0 * topLeft - 1.0 * topRight + 2.0 * left - 2.0 * right + 1.0 * bottomLeft - 1.0 * bottomRight,\n"
                                  "               -1.0 * topLeft + 1.0 * bottomLeft - 2.0 * top + 2.0 * bottom - 1.0 * topRight + 1.0 * bottomRight);\n"
                                  "}\n"
                                  "const float PI = 3.14159265;\n"
                                  "float square(float x) { return x * x; }\n"
                                  "float fresnel(float F0, float lDotH) { return (1.0 - F0) * pow(1.0 - lDotH, 5.0) + F0; }\n"
                                  "float GGX(float alpha, float nDotH) { float a2 = square(alpha); return a2 / (PI * square(square(nDotH) * (a2 - 1.0) + 1.0)); }\n"
                                  "float GGGX(float alpha, float nDotL, float nDotV) {\n"
                                  "    float a2 = square(alpha);\n"
                                  "    float gl = nDotL + sqrt(a2 + (1.0 - a2) * square(nDotL));\n"
                                  "    float gv = nDotV + sqrt(a2 + (1.0 - a2) * square(nDotV));\n"
                                  "    return 1.0 / (gl * gv);\n"
                                  "}\n"
                                  "float saturate(float x) { return clamp(x, 0.0, 1.0); }\n"
                                  "float specularBRDF(vec3 lightDirection, vec3 eyeDirection, vec3 normal, float roughness, float F0) {\n"
                                  "    vec3 halfVector = normalize(lightDirection + eyeDirection);\n"
                                  "    float nDotH = saturate(dot(normal, halfVector)), nDotL = saturate(dot(normal, lightDirection));\n"
                                  "    float nDotV = saturate(dot(normal, eyeDirection)), lDotH = saturate(dot(lightDirection, halfVector));\n"
                                  "    return GGX(roughness, nDotH) * GGGX(roughness, nDotL, nDotV) * fresnel(F0, lDotH);\n"
                                  "}\n"
                                  "void main() {\n"
                                  "    vec2 p = gl_FragCoord.xy;\n"
                                  "    if (fetch(u_marks, p).r < 0.5) { color = vec4(0.0); return; }\n"
                                  "    vec4 value = fetch(u_paintTexture, p);\n"
                                  "    vec2 gradient = computeGradient(p);\n"
                                  "    vec3 normal = normalize(vec3(gradient.x, gradient.y, u_normalScale));\n"
                                  "    vec3 lightDirection = normalize(u_lightDirection);\n"
                                  "    vec3 eyeDirection = vec3(0.0, 0.0, 1.0);\n"
                                  "    float diffuse = saturate(dot(lightDirection, normal)) * u_diffuseScale + (1.0 - u_diffuseScale);\n"
                                  "    float flatDiffuse = saturate(lightDirection.z) * u_diffuseScale + (1.0 - u_diffuseScale);\n"
                                  "    float specular = specularBRDF(lightDirection, eyeDirection, normal, u_roughness, u_F0);\n"
                                  "    float flatSpecular = specularBRDF(lightDirection, eyeDirection, vec3(0.0, 0.0, 1.0), u_roughness, u_F0);\n"
                                  "    vec3 surfaceColor = rybToRgb(value.rgb) * (diffuse / flatDiffuse) + (specular - flatSpecular) * u_specularScale;\n"
                                  "    color = vec4(clamp(surfaceColor, 0.0, 1.0), (1.0 + 254.0 * clamp(value.a * 3.0, 0.0, 1.0)) / 255.0);\n"
                                  "}\n";

// ---- GL helpers ---------------------------------------------------------------------------------------------------

std::thread::id g_thread = std::this_thread::get_id();

GLuint Compile(GLenum type, const std::string& source)
{
    const GLuint shader = glCreateShader(type);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        std::fprintf(stderr, "Oil brush shader: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint Link(const std::string& vs, const std::string& fs)
{
    const GLuint v = Compile(GL_VERTEX_SHADER, vs), f = v ? Compile(GL_FRAGMENT_SHADER, fs) : 0;
    GLuint program = 0;
    if (v && f) {
        program = glCreateProgram();
        glAttachShader(program, v);
        glAttachShader(program, f);
        glBindAttribLocation(program, 0, "a_splatCoordinates");
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            char log[2048] = {};
            glGetProgramInfoLog(program, sizeof log, nullptr, log);
            std::fprintf(stderr, "Oil brush program: %s\n", log);
            glDeleteProgram(program);
            program = 0;
        }
    }
    if (v)
        glDeleteShader(v);
    if (f)
        glDeleteShader(f);
    return program;
}

// The GL state the rest of Pictur (NanoVG) counts on, put back afterwards.
class SavedState {
public:
    SavedState()
    {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo_);
        glGetIntegerv(GL_VIEWPORT, viewport_);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program_);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao_);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer_);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_);
        for (size_t i = 0; i < caps_.size(); ++i)
            on_[i] = glIsEnabled(caps_[i]);
        for (GLenum cap : caps_)
            glDisable(cap);
    }
    ~SavedState()
    {
        glBlendEquation(GL_FUNC_ADD);
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fbo_));
        glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
        glUseProgram(GLuint(program_));
        glBindVertexArray(GLuint(vao_));
        glBindBuffer(GL_ARRAY_BUFFER, GLuint(buffer_));
        for (int unit = 3; unit >= 1; --unit) {
            glActiveTexture(GLenum(GL_TEXTURE0 + unit));
            glBindTexture(GL_TEXTURE_2D, 0);
            glBindTexture(GL_TEXTURE_3D, 0);
        }
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, GLuint(texture_));
        glActiveTexture(GLenum(unit_));
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        for (size_t i = 0; i < caps_.size(); ++i)
            on_[i] ? glEnable(caps_[i]) : glDisable(caps_[i]);
    }

private:
    GLint fbo_ = 0, viewport_[4] = {}, program_ = 0, vao_ = 0, unit_ = 0, texture_ = 0, buffer_ = 0;
    std::array<GLenum, 5> caps_{GL_BLEND, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE};
    std::array<GLboolean, 5> on_{};
};

GLuint MakeTexture(GLenum internal, GLenum format, GLenum type, int w, int h, GLenum filter, const void* data = nullptr)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(internal), w, h, 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GLint(filter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GLint(filter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

struct Rect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool Empty() const { return x1 <= x0 || y1 <= y0; }
    Rect Union(const Rect& o) const { return Empty() ? o : o.Empty() ? *this : Rect{std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)}; }
    Rect Intersect(const Rect& o) const { return {std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)}; }
};

struct SplatArea {
    Rect rect;
    int frame = 0;
};

// What the engine keeps: GL objects (made once, the canvas-sized ones remade for another size), the wet paint's
// session (which layer it is, and how that layer looked when the engine last wrote it), and the stroke.
struct Engine {
    bool programsTried = false, programsOk = false;
    std::map<std::string, GLuint> programs;
    GLuint emptyVao = 0, splatVao = 0, splatVbo = 0, splatIbo = 0, fbo = 0, lut = 0;
    int splatIndexCount = 0;
    // brush textures (kMaxBristles x kVertices, RGBA32F)
    GLuint positions = 0, previousPositions = 0, velocities = 0, previousVelocities = 0, projected = 0, projectedTemp = 0, randoms = 0;
    // canvas textures
    int w = 0, h = 0;
    GLuint paint = 0, paintTemp = 0, velocity = 0, velocityTemp = 0, divergence = 0, pressure = 0, pressureTemp = 0, marks = 0, output = 0;
    // session
    const doc::Document* sessionDoc = nullptr;
    int sessionLayer = -1;
    bool sessionNatural = true;
    uint64_t sessionSum = 0;
    bool sessionValid = false;
    // stroke
    doc::Document* doc = nullptr;
    OilSettings s;
    float scale = 50, alpha = 0.08f, fluidity = 0.8f, normalScale = kNormalScale;
    std::array<float, 3> splatColor{};
    int bristleCount = kMaxBristles;
    float mouseX = 0, mouseY = 0, brushX = 0, brushY = 0, brushZ = 0;
    std::deque<float> speeds;
    std::vector<SplatArea> areas;
    int frame = 0;
    double pending = 0;
    Rect drawn;  // to write back this frame
    doc::IRect changed;
    bool active = false;
} e;

uint64_t Checksum(const std::vector<doc::Rgba>& px)
{
    // FNV-1a over the pixels, 8 bytes at a time.
    uint64_t h = 1469598103934665603ULL;
    const size_t words = px.size() * sizeof(doc::Rgba) / 8;
    const auto* p = reinterpret_cast<const unsigned char*>(px.data());
    for (size_t i = 0; i < words; ++i) {
        uint64_t v;
        std::memcpy(&v, p + i * 8, 8);
        h = (h ^ v) * 1099511628211ULL;
    }
    for (size_t i = words * 8; i < px.size() * sizeof(doc::Rgba); ++i)
        h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}

bool ColorBufferFloat()
{
    static int has = -1;
    if (has < 0) {
        has = 0;
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &count);
        for (GLint i = 0; i < count; ++i)
            if (const char* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i))); ext && std::strcmp(ext, "GL_EXT_color_buffer_float") == 0)
                has = 1;
    }
    return has == 1;
}

bool MakePrograms()
{
    if (e.programsTried)
        return e.programsOk;
    e.programsTried = true;
    const std::string head = kHeader, fullscreen = head + kFullscreenVs, fluid = head + kFluidCommon;
    const std::pair<const char*, std::string> list[] = {
        {"project", head + kProject}, {"setbristles", head + kSetBristles}, {"distance", head + kDistance}, {"bending", head + kBending},
        {"plane", head + kPlane}, {"updatevelocity", head + kUpdateVelocity}, {"advect", fluid + kAdvect}, {"divergence", fluid + kDivergence},
        {"jacobi", fluid + kJacobi}, {"subtract", fluid + kSubtract}, {"markchanged", fluid + kMarkChanged}, {"init", fluid + kInit},
        {"painting", fluid + kPainting}};
    e.programsOk = true;
    for (const auto& [name, fs] : list) {
        const GLuint p = Link(fullscreen, fs);
        e.programs[name] = p;
        e.programsOk &= p != 0;
    }
    for (const auto& [name, define] : {std::pair{"splat", ""}, {"splatvelocity", "#define VELOCITY\n"}, {"splatmark", "#define MARK\n"}}) {
        const GLuint p = Link(head + define + kSplatVs, head + define + kSplatFs);
        e.programs[name] = p;
        e.programsOk &= p != 0;
    }
    if (!e.programsOk)
        return false;

    glGenVertexArrays(1, &e.emptyVao);
    glGenFramebuffers(1, &e.fbo);
    // The splat quads: for each bristle segment, 8 splats along it, each a quad (brush.js).
    std::vector<float> coordinates;
    std::vector<uint16_t> indices;
    uint16_t index = 0;
    for (int bristle = 0; bristle < kMaxBristles; ++bristle)
        for (int vertex = 0; vertex < kVertices - 1; ++vertex)
            for (int i = 0; i < kSplatsPerSegment; ++i) {
                const float t = (float(i) + 0.5f) / kSplatsPerSegment;
                for (const auto& [qx, qy] : {std::pair{-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}, {-1.f, 1.f}})
                    coordinates.insert(coordinates.end(), {float(bristle), float(vertex) + t, qx, qy});
                for (uint16_t k : {0, 1, 2, 2, 3, 0})
                    indices.push_back(uint16_t(index + k));
                index = uint16_t(index + 4);
            }
    e.splatIndexCount = int(indices.size());
    glGenVertexArrays(1, &e.splatVao);
    glBindVertexArray(e.splatVao);
    glGenBuffers(1, &e.splatVbo);
    glBindBuffer(GL_ARRAY_BUFFER, e.splatVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(coordinates.size() * sizeof(float)), coordinates.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
    glGenBuffers(1, &e.splatIbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, e.splatIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indices.size() * sizeof(uint16_t)), indices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);

    // Brush textures; the randoms fixed (Fluid Paint draws them once with Math.random).
    for (GLuint* t : {&e.positions, &e.previousPositions, &e.velocities, &e.previousVelocities, &e.projected, &e.projectedTemp})
        *t = MakeTexture(GL_RGBA32F, GL_RGBA, GL_FLOAT, kMaxBristles, kVertices, GL_NEAREST);
    std::mt19937 rng(20171010);
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    std::vector<float> randoms(size_t(kMaxBristles) * kVertices * 4);
    for (float& r : randoms)
        r = unit(rng);
    e.randoms = MakeTexture(GL_RGBA32F, GL_RGBA, GL_FLOAT, kMaxBristles, kVertices, GL_NEAREST, randoms.data());

    // RGB to RYB, in Fluid Paint's channel order (red, blue, yellow).
    std::vector<float> table(size_t(kLut) * kLut * kLut * 4);
    for (int b = 0; b < kLut; ++b)
        for (int g = 0; g < kLut; ++g)
            for (int r = 0; r < kLut; ++r) {
                const auto ryb = doc::RgbToRyb(float(r) / (kLut - 1), float(g) / (kLut - 1), float(b) / (kLut - 1));
                float* t = &table[((size_t(b) * kLut + g) * kLut + r) * 4];
                t[0] = ryb[0], t[1] = ryb[2], t[2] = ryb[1], t[3] = 1;
            }
    glGenTextures(1, &e.lut);
    glBindTexture(GL_TEXTURE_3D, e.lut);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, kLut, kLut, kLut, 0, GL_RGBA, GL_FLOAT, table.data());
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(GL_TEXTURE_3D, wrap, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_3D, 0);
    return true;
}

void FreeCanvas()
{
    for (GLuint* t : {&e.paint, &e.paintTemp, &e.velocity, &e.velocityTemp, &e.divergence, &e.pressure, &e.pressureTemp, &e.marks, &e.output})
        if (*t) {
            glDeleteTextures(1, t);
            *t = 0;
        }
    e.w = e.h = 0;
    e.sessionValid = false;
}

bool MakeCanvas(int w, int h)
{
    if (e.w == w && e.h == h && e.paint)
        return true;
    FreeCanvas();
    while (glGetError() != GL_NO_ERROR) {
    }
    e.paint = MakeTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
    e.paintTemp = MakeTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
    e.velocity = MakeTexture(GL_RG16F, GL_RG, GL_HALF_FLOAT, w, h, GL_LINEAR);
    e.velocityTemp = MakeTexture(GL_RG16F, GL_RG, GL_HALF_FLOAT, w, h, GL_LINEAR);
    e.divergence = MakeTexture(GL_R16F, GL_RED, GL_HALF_FLOAT, w, h, GL_NEAREST);
    e.pressure = MakeTexture(GL_R16F, GL_RED, GL_HALF_FLOAT, w, h, GL_NEAREST);
    e.pressureTemp = MakeTexture(GL_R16F, GL_RED, GL_HALF_FLOAT, w, h, GL_NEAREST);
    e.marks = MakeTexture(GL_R8, GL_RED, GL_UNSIGNED_BYTE, w, h, GL_NEAREST);
    e.output = MakeTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_NEAREST);
    if (glGetError() != GL_NO_ERROR) { // out of video memory
        FreeCanvas();
        return false;
    }
    e.w = w;
    e.h = h;
    return true;
}

void Target(GLuint texture)
{
    glBindFramebuffer(GL_FRAMEBUFFER, e.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
}

void Clear(GLuint texture)
{
    Target(texture);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
}

GLuint Use(const char* name)
{
    const GLuint p = e.programs[name];
    glUseProgram(p);
    return p;
}

void Bind(GLuint program, const char* uniform, int unit, GLuint texture, GLenum target = GL_TEXTURE_2D)
{
    glActiveTexture(GLenum(GL_TEXTURE0 + unit));
    glBindTexture(target, texture);
    glUniform1i(glGetUniformLocation(program, uniform), unit);
}

void Uniform(GLuint p, const char* name, float v) { glUniform1f(glGetUniformLocation(p, name), v); }
void Uniform(GLuint p, const char* name, int v) { glUniform1i(glGetUniformLocation(p, name), v); }
void Uniform(GLuint p, const char* name, float a, float b) { glUniform2f(glGetUniformLocation(p, name), a, b); }
void Uniform(GLuint p, const char* name, float a, float b, float c) { glUniform3f(glGetUniformLocation(p, name), a, b, c); }

void DrawFullscreen()
{
    glBindVertexArray(e.emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

// ---- brush (brush.js) ---------------------------------------------------------------------------------------------

void SetBristles(GLuint target, int rows)
{
    const GLuint p = Use("setbristles");
    Uniform(p, "u_brushPosition", e.brushX, e.brushY, e.brushZ);
    Uniform(p, "u_brushScale", e.scale);
    Uniform(p, "u_bristleCount", float(e.bristleCount));
    Uniform(p, "u_bristleLength", kBristleLength);
    Uniform(p, "u_verticesPerBristle", float(kVertices));
    Uniform(p, "u_jitter", kBristleJitter);
    Bind(p, "u_randomsTexture", 2, e.randoms);
    Target(target);
    glViewport(0, 0, e.bristleCount, rows);
    DrawFullscreen();
}

void BrushInitialize()
{
    e.speeds.assign(kPreviousSpeeds, 0.f);
    SetBristles(e.positions, kVertices);
    for (GLuint t : {e.previousPositions, e.velocities, e.previousVelocities})
        Clear(t);
    SetBristles(e.previousPositions, kVertices);
}

void BrushUpdate(float x, float y, float z)
{
    const float dx = x - e.brushX, dy = y - e.brushY, dz = z - e.brushZ;
    e.speeds.pop_front();
    e.speeds.push_back(std::sqrt(dx * dx + dy * dy + dz * dz));
    e.brushX = x, e.brushY = y, e.brushZ = z;

    GLuint p = Use("project");
    Bind(p, "u_positionsTexture", 0, e.positions);
    Bind(p, "u_velocitiesTexture", 1, e.velocities);
    Uniform(p, "u_gravity", kGravity);
    Uniform(p, "u_damping", kDamping);
    Target(e.projected);
    glViewport(0, 0, e.bristleCount, kVertices);
    DrawFullscreen();

    SetBristles(e.projected, 1);
    for (int i = 0; i < kIterations; ++i) {
        SetBristles(e.projected, 1);
        for (int pass = 0; pass < 2; ++pass) {
            p = Use("distance");
            Bind(p, "u_positionsTexture", 0, e.projected);
            Uniform(p, "u_pointCount", float(kVertices));
            Uniform(p, "u_targetDistance", e.scale * kBristleLength / float(kVertices - 1));
            Uniform(p, "u_pass", pass);
            Target(e.projectedTemp);
            glViewport(0, 0, e.bristleCount, kVertices);
            DrawFullscreen();
            std::swap(e.projected, e.projectedTemp);
        }
        for (int pass = 0; pass < 3; ++pass) {
            p = Use("bending");
            Bind(p, "u_positionsTexture", 0, e.projected);
            Bind(p, "u_randomsTexture", 1, e.randoms);
            Uniform(p, "u_pointCount", float(kVertices));
            Uniform(p, "u_stiffnessVariation", kStiffnessVariation);
            Uniform(p, "u_pass", pass);
            Target(e.projectedTemp);
            glViewport(0, 0, e.bristleCount, kVertices);
            DrawFullscreen();
            std::swap(e.projected, e.projectedTemp);
        }
        p = Use("plane");
        Bind(p, "u_positionsTexture", 0, e.projected);
        Target(e.projectedTemp);
        glViewport(0, 0, e.bristleCount, kVertices);
        DrawFullscreen();
        std::swap(e.projected, e.projectedTemp);
    }

    p = Use("updatevelocity");
    Bind(p, "u_positionsTexture", 0, e.positions);
    Bind(p, "u_projectedPositionsTexture", 1, e.projected);
    Target(e.previousVelocities);
    glViewport(0, 0, e.bristleCount, kVertices);
    DrawFullscreen();
    std::swap(e.velocities, e.previousVelocities);

    std::swap(e.previousPositions, e.positions);
    std::swap(e.positions, e.projected);
}

// ---- simulator (simulator.js) -----------------------------------------------------------------------------------

Rect SimulationArea()
{
    Rect area;
    for (const SplatArea& a : e.areas)
        area = area.Union(a.rect);
    return area.Intersect({0, 0, e.w, e.h});
}

void SplatDraw(const char* program, GLuint target, const Rect& area, auto&& setup)
{
    const GLuint p = Use(program);
    Uniform(p, "u_paintingDimensions", float(e.w), float(e.h));
    Uniform(p, "u_splatRadius", kSplatRadius * e.scale);
    Uniform(p, "u_zThreshold", kZThreshold * e.scale);
    Bind(p, "u_positionsTexture", 0, e.positions);
    Bind(p, "u_previousPositionsTexture", 1, e.previousPositions);
    setup(p);
    Target(target);
    glViewport(0, 0, e.w, e.h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(area.x0, area.y0, area.x1 - area.x0, area.y1 - area.y0);
    glEnable(GL_BLEND);
    glBindVertexArray(e.splatVao);
    glDrawElements(GL_TRIANGLES, e.splatIndexCount * e.bristleCount / kMaxBristles, GL_UNSIGNED_SHORT, nullptr);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
}

void Splat()
{
    float filtered = 0;
    for (float s : e.speeds)
        filtered = std::max(filtered, s);
    const int padding = int(std::ceil(e.scale * kSplatPadding)) + int(std::ceil(filtered * kSpeedPadding));
    Rect area{int(std::floor(e.brushX)) - padding, int(std::floor(e.brushY)) - padding, int(std::ceil(e.brushX)) + padding, int(std::ceil(e.brushY)) + padding};
    area = area.Intersect({0, 0, e.w, e.h});
    e.areas.insert(e.areas.begin(), SplatArea{area, e.frame});
    const Rect simulation = SimulationArea();
    if (simulation.Empty())
        return;

    // Paint: colour mixed in by alpha, height added.
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    SplatDraw("splat", e.paint, simulation, [&](GLuint p) {
        glUniform4f(glGetUniformLocation(p, "u_splatColor"), e.splatColor[0], e.splatColor[1], e.splatColor[2], e.alpha);
    });
    // Velocity: added.
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ZERO);
    SplatDraw("splatvelocity", e.velocity, simulation, [&](GLuint p) {
        Bind(p, "u_velocitiesTexture", 2, e.velocities);
        Bind(p, "u_previousVelocitiesTexture", 3, e.previousVelocities);
        Uniform(p, "u_velocityScale", kSplatVelocityScale * e.alpha);
    });
    // Pictur: where paint went.
    glBlendEquation(GL_MAX);
    glBlendFunc(GL_ONE, GL_ONE);
    SplatDraw("splatmark", e.marks, simulation, [](GLuint) {});
    glBlendEquation(GL_FUNC_ADD);
    e.drawn = e.drawn.Union(simulation);
}

void AreaPass(const char* program, GLuint target, const Rect& area, auto&& setup)
{
    const GLuint p = Use(program);
    Uniform(p, "u_resolution", float(e.w), float(e.h));
    setup(p);
    Target(target);
    glViewport(area.x0, area.y0, area.x1 - area.x0, area.y1 - area.y0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(area.x0, area.y0, area.x1 - area.x0, area.y1 - area.y0);
    DrawFullscreen();
    glDisable(GL_SCISSOR_TEST);
}

bool Simulate()
{
    if (e.areas.empty())
        return false;
    const Rect area = SimulationArea();
    if (area.Empty()) {
        e.areas.clear();
        return false;
    }
    constexpr float kDeltaTime = 1.f / 60;

    AreaPass("divergence", e.divergence, area, [](GLuint p) { Bind(p, "u_velocityTexture", 0, e.velocity); });
    Clear(e.pressure);
    for (int i = 0; i < kJacobiIterations; ++i) {
        AreaPass("jacobi", e.pressureTemp, area, [](GLuint p) {
            Bind(p, "u_pressureTexture", 0, e.pressure);
            Bind(p, "u_divergenceTexture", 1, e.divergence);
        });
        std::swap(e.pressure, e.pressureTemp);
    }
    AreaPass("subtract", e.velocityTemp, area, [](GLuint p) {
        Bind(p, "u_pressureTexture", 0, e.pressure);
        Bind(p, "u_velocityTexture", 1, e.velocity);
    });
    std::swap(e.velocity, e.velocityTemp);

    auto advect = [&](GLuint velocity, GLuint input, GLuint target, float dissipation) {
        AreaPass("advect", target, area, [&](GLuint p) {
            Uniform(p, "u_dissipation", dissipation);
            Uniform(p, "u_deltaTime", kDeltaTime);
            Bind(p, "u_velocityTexture", 0, velocity);
            Bind(p, "u_inputTexture", 1, input);
            Uniform(p, "u_min", float(area.x0), float(area.y0));
            Uniform(p, "u_max", float(area.x1), float(area.y1));
        });
    };
    advect(e.velocity, e.paint, e.paintTemp, 1.0f);
    std::swap(e.paint, e.paintTemp);
    // Pictur: mark where the paint moved (paintTemp now holds it as it was).
    glEnable(GL_BLEND);
    glBlendEquation(GL_MAX);
    glBlendFunc(GL_ONE, GL_ONE);
    AreaPass("markchanged", e.marks, area, [](GLuint p) {
        Bind(p, "u_before", 0, e.paintTemp);
        Bind(p, "u_after", 1, e.paint);
    });
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
    advect(e.velocity, e.velocity, e.velocityTemp, e.fluidity);
    std::swap(e.velocity, e.velocityTemp);
    {
        // Pictur: the area copied to the other texture of each pair, so both agree when the area moves on (the
        // advection only writes inside it).
        GLuint readFbo = 0;
        glGenFramebuffers(1, &readFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.paint, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.paintTemp, 0);
        glBlitFramebuffer(area.x0, area.y0, area.x1, area.y1, area.x0, area.y0, area.x1, area.y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &readFbo);
        // velocity likewise
        glGenFramebuffers(1, &readFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.velocity, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.velocityTemp, 0);
        glBlitFramebuffer(area.x0, area.y0, area.x1, area.y1, area.x0, area.y0, area.x1, area.y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &readFbo);
    }
    e.drawn = e.drawn.Union(area);
    e.frame += 1;
    std::erase_if(e.areas, [](const SplatArea& a) { return e.frame - a.frame > kFramesToSimulate; });
    if (e.areas.empty()) {
        Clear(e.velocity);
        Clear(e.velocityTemp);
    }
    return true;
}

// Lights the paint in 'area' and writes what the paint reached into the layer.
void Draw()
{
    const Rect area = e.drawn.Intersect({0, 0, e.w, e.h});
    e.drawn = {};
    if (area.Empty() || !e.doc)
        return;
    AreaPass("painting", e.output, area, [](GLuint p) {
        Bind(p, "u_paintTexture", 0, e.paint);
        Bind(p, "u_marks", 1, e.marks);
        Uniform(p, "u_normalScale", e.normalScale);
        Uniform(p, "u_roughness", kRoughness);
        Uniform(p, "u_F0", kF0);
        Uniform(p, "u_diffuseScale", kDiffuseScale);
        Uniform(p, "u_specularScale", kSpecularScale);
        // Fluid Paint's light (0, 1, 1) is from the top with y up; the textures here run down the image.
        Uniform(p, "u_lightDirection", 0.f, -1.f, 1.f);
        Uniform(p, "u_natural", e.s.natural ? 1 : 0);
    });
    const int aw = area.x1 - area.x0, ah = area.y1 - area.y0;
    std::vector<doc::Rgba> out(size_t(aw) * ah);
    Target(e.output);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(area.x0, area.y0, aw, ah, GL_RGBA, GL_UNSIGNED_BYTE, out.data());

    doc::Document& d = *e.doc;
    doc::Layer& layer = d.Current();
    const std::vector<doc::Rgba>& snap = d.EditSnapshot();
    const bool haveSnap = snap.size() == layer.px.size();
    const doc::IRect edit = d.EditArea();
    doc::IRect touched;
    for (int y = std::max(area.y0, edit.y0); y < std::min(area.y1, edit.y1); ++y)
        for (int x = std::max(area.x0, edit.x0); x < std::min(area.x1, edit.x1); ++x) {
            const doc::Rgba c = out[size_t(y - area.y0) * aw + (x - area.x0)];
            if (c.a == 0)
                continue;
            const size_t i = size_t(y) * e.w + x;
            const doc::Rgba base = haveSnap ? snap[i] : layer.px[i];
            if (layer.lockAlpha && base.a == 0)
                continue;
            const float k = d.SelectionAt(x, y) / 255.f;
            if (k <= 0)
                continue;
            const float cover = float(c.a - 1) / 254;
            const float outA = layer.background || layer.lockAlpha ? base.a : std::max(float(base.a), cover * 255);
            auto mix = [k](uint8_t from, float to) { return uint8_t(std::lround(from + (to - from) * k)); };
            layer.px[i] = {mix(base.r, c.r), mix(base.g, c.g), mix(base.b, c.b), layer.background ? uint8_t(255) : mix(base.a, outA)};
            touched = touched.Union({x, y, x + 1, y + 1});
        }
    if (!touched.Empty()) {
        e.changed = e.changed.Union(touched);
        d.Invalidate(touched);
    }
}

void Step(bool painting)
{
    BrushUpdate(e.mouseX, e.mouseY, kBrushHeight * e.scale);
    if (painting)
        Splat();
    Simulate();
}

} // namespace

bool OilAvailable(int width, int height)
{
    if (std::this_thread::get_id() != g_thread || width <= 0 || height <= 0)
        return false;
    GLint max = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    return width <= max && height <= max && ColorBufferFloat();
}

bool OilBegin(doc::Document& d, const OilSettings& s, float x, float y)
{
    if (!OilAvailable(d.Width(), d.Height()))
        return false;
    SavedState saved;
    if (!MakePrograms() || !MakeCanvas(d.Width(), d.Height()))
        return false;
    e.doc = &d;
    e.s = s;
    e.scale = float(std::clamp(s.size, 5, 75));
    e.bristleCount = std::clamp(s.bristles, 10, kMaxBristles);
    // paint.js: alpha from the colour's alpha, between limits set by how many bristles there are.
    const float bristleT = float(e.bristleCount - 10) / float(kMaxBristles - 10);
    const float minAlpha = kThinMinAlpha + (kThickMinAlpha - kThinMinAlpha) * bristleT, maxAlpha = kThinMaxAlpha + (kThickMaxAlpha - kThinMaxAlpha) * bristleT;
    e.alpha = minAlpha + (maxAlpha - minAlpha) * float(std::clamp(s.opacity, 0, 100)) / 100;
    e.fluidity = 0.6f + 0.3f * float(std::clamp(s.wetness, 0, 100)) / 100;
    e.normalScale = s.relief > 0 ? kNormalScale * 50 / float(s.relief) : 1e6f;
    const float r = s.color.r / 255.f, g = s.color.g / 255.f, b = s.color.b / 255.f;
    if (s.natural) {
        const auto ryb = doc::RgbToRyb(r, g, b);
        e.splatColor = {ryb[0], ryb[2], ryb[1]};
    } else {
        e.splatColor = {1 - g, 1 - r, 1 - b};
    }

    // The wet paint carries on from the last stroke if this is the same layer, as it was left; else it is made anew
    // from the layer's pixels.
    const doc::Layer& layer = d.Current();
    const uint64_t sum = Checksum(layer.px);
    if (!e.sessionValid || e.sessionDoc != &d || e.sessionLayer != d.CurrentIndex() || e.sessionNatural != s.natural || e.sessionSum != sum) {
        const GLuint upload = MakeTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, e.w, e.h, GL_NEAREST, layer.px.data());
        for (GLuint target : {e.paint, e.paintTemp}) {
            const GLuint p = Use("init");
            Uniform(p, "u_resolution", float(e.w), float(e.h));
            Bind(p, "u_layer", 0, upload);
            Bind(p, "u_lut", 1, e.lut, GL_TEXTURE_3D);
            Uniform(p, "u_natural", s.natural ? 1 : 0);
            Target(target);
            glViewport(0, 0, e.w, e.h);
            DrawFullscreen();
        }
        glDeleteTextures(1, &upload);
        for (GLuint t : {e.velocity, e.velocityTemp, e.pressure, e.pressureTemp, e.divergence, e.marks})
            Clear(t);
        e.areas.clear();
        e.sessionDoc = &d;
        e.sessionLayer = d.CurrentIndex();
        e.sessionNatural = s.natural;
        e.sessionValid = true;
    }

    e.changed = {};
    e.drawn = {};
    e.pending = 0;
    e.mouseX = x;
    e.mouseY = y;
    e.brushX = x, e.brushY = y, e.brushZ = kBrushHeight * e.scale;
    BrushInitialize();
    // The bristles fall onto the canvas before painting (in Fluid Paint they do while the pointer hovers).
    for (int i = 0; i < 20; ++i)
        BrushUpdate(x, y, kBrushHeight * e.scale);
    e.active = true;
    Step(true);
    Draw();
    return true;
}

void OilMove(float x, float y)
{
    e.mouseX = x;
    e.mouseY = y;
}

void OilAdvance(double seconds)
{
    if (!e.active)
        return;
    SavedState saved;
    e.pending += seconds;
    int steps = std::min(4, int(e.pending * 60));
    if (steps <= 0)
        return;
    e.pending = std::min(e.pending - steps / 60.0, 1.0 / 60);
    // The brush follows the pointer over this frame's steps.
    const float fromX = e.brushX, fromY = e.brushY, toX = e.mouseX, toY = e.mouseY;
    for (int i = 1; i <= steps; ++i) {
        const float t = float(i) / float(steps);
        const float mx = e.mouseX, my = e.mouseY;
        e.mouseX = fromX + (toX - fromX) * t;
        e.mouseY = fromY + (toY - fromY) * t;
        Step(true);
        e.mouseX = mx, e.mouseY = my;
    }
    Draw();
}

void OilEnd()
{
    if (!e.active)
        return;
    {
        SavedState saved;
        // Fluid Paint keeps simulating each splat's area for 60 frames.
        for (int i = 0; i < kFramesToSimulate + 1 && Simulate(); ++i) {
        }
        Draw();
    }
    e.active = false;
    if (e.doc) {
        e.sessionSum = Checksum(e.doc->Current().px);
    }
    e.doc = nullptr;
}

doc::IRect OilChanged() { return e.changed; }

void OilRelease()
{
    if (!e.programsTried)
        return;
    FreeCanvas();
    for (auto& [name, p] : e.programs)
        if (p)
            glDeleteProgram(p);
    e.programs.clear();
    for (GLuint* t : {&e.positions, &e.previousPositions, &e.velocities, &e.previousVelocities, &e.projected, &e.projectedTemp, &e.randoms})
        if (*t) {
            glDeleteTextures(1, t);
            *t = 0;
        }
    if (e.lut)
        glDeleteTextures(1, &e.lut);
    if (e.splatVbo)
        glDeleteBuffers(1, &e.splatVbo);
    if (e.splatIbo)
        glDeleteBuffers(1, &e.splatIbo);
    for (GLuint* v : {&e.splatVao, &e.emptyVao})
        if (*v)
            glDeleteVertexArrays(1, v);
    if (e.fbo)
        glDeleteFramebuffers(1, &e.fbo);
    e = Engine{};
}

} // namespace pictur::gpu
