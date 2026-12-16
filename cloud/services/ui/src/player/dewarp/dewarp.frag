#version 300 es
// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform mat3 uView;
uniform mat3 uUnproject;
uniform mat3 uSphereRot;
uniform mat3 uCameraImage;
uniform mat3 uHorizon;
uniform int uProjection;
uniform bool uPanoramic;
uniform sampler2D uTex;
const int MAX_BLUR_RECTS = 32;
uniform vec4 uBlurRects[MAX_BLUR_RECTS];
uniform int uBlurCount;
const float PI = 3.14159265358979;
const float BLUR_SIGMA_SHARE = 0.04;
const float MIN_BLUR_SIGMA_PX = 4.0;
const int BLUR_GRID_REACH = 2;

vec3 applyMatrix(mat3 m, vec3 v) {
    return vec3(dot(m[0], v), dot(m[1], v), dot(m[2], v));
}

vec2 cameraProject(vec3 p) {
    vec2 xz = vec2(p.x, p.z);
    float y = p.y;
    if (uProjection == 0) {
        float theta = acos(clamp(y, -1.0, 1.0));
        return normalize(xz) * theta / (PI / 2.0);
    } else if (uProjection == 1) {
        return xz / (1.0 + y);
    } else if (uProjection == 2) {
        return xz / sqrt(1.0 + y);
    }
    vec3 pc = applyMatrix(uHorizon, p);
    return vec2(atan(pc.x, pc.y), asin(clamp(pc.z, -1.0, 1.0)));
}

// Gaussian taps on a mip level near sigma: each tap is already a low-pass, so no sharp detail.
vec4 sampleBlurred(vec2 img, vec4 rect) {
    vec2 sizePx = vec2(textureSize(uTex, 0));
    float sidePx = min((rect.z - rect.x) * sizePx.x, (rect.w - rect.y) * sizePx.y);
    float sigmaPx = max(BLUR_SIGMA_SHARE * sidePx, MIN_BLUR_SIGMA_PX);
    vec2 stepUv = vec2(sigmaPx) / sizePx;
    float level = log2(sigmaPx);
    vec4 colorSum = vec4(0.0);
    float weightSum = 0.0;
    for (int dy = -BLUR_GRID_REACH; dy <= BLUR_GRID_REACH; dy++) {
        for (int dx = -BLUR_GRID_REACH; dx <= BLUR_GRID_REACH; dx++) {
            vec2 offset = vec2(float(dx), float(dy));
            float weight = exp(-0.5 * dot(offset, offset));
            colorSum += weight * textureLod(uTex, img + offset * stepUv, level);
            weightSum += weight;
        }
    }
    return colorSum / weightSum;
}

void main() {
    vec2 viewCoords = applyMatrix(uView, vec3(vUv, 1.0)).xy;
    vec3 dir;
    if (uPanoramic) {
        float cosT = cos(viewCoords.x);
        float sinT = sin(viewCoords.x);
        float cosP = cos(viewCoords.y);
        float sinP = sin(viewCoords.y);
        dir = applyMatrix(uSphereRot, vec3(cosP * sinT, cosP * cosT, sinP));
    } else {
        dir = applyMatrix(uUnproject, vec3(viewCoords, 1.0));
    }
    vec3 s = normalize(dir);
    vec2 proj = cameraProject(s);
    vec2 img = applyMatrix(uCameraImage, vec3(proj, 1.0)).xy;
    if (img.x < 0.0 || img.x > 1.0 || img.y < 0.0 || img.y > 1.0) {
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    for (int i = 0; i < MAX_BLUR_RECTS; i++) {
        if (i >= uBlurCount) {
            break;
        }
        vec4 rect = uBlurRects[i];
        if (all(greaterThanEqual(img, rect.xy)) && all(lessThanEqual(img, rect.zw))) {
            fragColor = sampleBlurred(img, rect);
            return;
        }
    }
    fragColor = textureLod(uTex, img, 0.0);
}
