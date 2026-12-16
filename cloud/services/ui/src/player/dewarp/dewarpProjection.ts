// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

// The dewarp projection of a fisheye camera, ported from the NX media server's symmetric
// QnDewarpingImageFilter so the live view matches a server-side export. One projection gives the
// shader's uniforms (window -> sphere -> source) and their inverse (source -> window) for the
// overlay. The matrices are row-major number[9], uploaded untransposed.

import { clamp } from '@/lib/utils';
import { CameraProjection, type DewarpOptics, FisheyeMount } from '@/types/devices';
import type {
    DewarpProjection, DewarpUniforms, Mat3, ViewParams, WindowPoint,
} from '@/types/dewarp';
import type { Rect } from '@/types/events';

export const PROJECTION_INDEX = {
    [CameraProjection.Equidistant]: 0,
    [CameraProjection.Stereographic]: 1,
    [CameraProjection.Equisolid]: 2,
    [CameraProjection.Equirectangular360]: 3,
} as const;

export const DEFAULT_VIEW: ViewParams = {
    xAngle: 0,
    yAngle: 0,
    fov: (70 * Math.PI) / 180,
    panoramaFactor: 1,
};

const IDENTITY: Mat3 = [1, 0, 0, 0, 1, 0, 0, 0, 1];

type Vec3 = readonly [number, number, number];

export function isSphericalProjection(projection: CameraProjection): boolean {
    return projection === CameraProjection.Equirectangular360;
}

// A wall or a 360 view looks along the horizon; a ceiling or a table dome looks along its axis.
export function isHorizontalMount(optics?: DewarpOptics): boolean {
    return optics !== undefined &&
        (isSphericalProjection(optics.cameraProjection) || optics.viewMode === FisheyeMount.Wall);
}

// A table lens looks up: its views are the ceiling ones turned a half turn.
export function getFaceSign(optics?: DewarpOptics): number {
    return optics?.viewMode === FisheyeMount.Table ? 1 : -1;
}

export function getDewarpWindowAspect(
    optics: DewarpOptics, panoramaFactor: number, sourceAspect: number,
): number {
    const isSpherical = isSphericalProjection(optics.cameraProjection);
    if (panoramaFactor === 1 && !isSpherical) {
        return sourceAspect;
    }
    if (isSpherical && panoramaFactor === 1) {
        return 1.0;
    }
    return panoramaFactor;
}

/* eslint-disable occurra/no-magic-numbers, occurra/no-single-letter-names -- the matrices keep
   the coefficients and the letters of their algebra. */
function mul(a: Mat3, b: Mat3): Mat3 {
    const [b0, b1, b2, b3, b4, b5, b6, b7, b8] = b;
    const [c0, c3, c6] = applyMatrix(a, [b0, b3, b6]);
    const [c1, c4, c7] = applyMatrix(a, [b1, b4, b7]);
    const [c2, c5, c8] = applyMatrix(a, [b2, b5, b8]);
    return [c0, c1, c2, c3, c4, c5, c6, c7, c8];
}

// Rotation of a 3D point about an axis, for the 360 horizon correction (QMatrix4x4::rotate).
function rotate(axis: 'x' | 'z', degrees: number): Mat3 {
    const a = (degrees * Math.PI) / 180;
    const s = Math.sin(a);
    const c = Math.cos(a);
    if (axis === 'z') {
        return [c, -s, 0, s, c, 0, 0, 0, 1];
    }
    return [1, 0, 0, 0, c, -s, 0, s, c];
}

function applyMatrix(m: Mat3, v: Vec3): Vec3 {
    const [a, b, c, d, e, f, g, h, i] = m;
    return [
        a * v[0] + b * v[1] + c * v[2],
        d * v[0] + e * v[1] + f * v[2],
        g * v[0] + h * v[1] + i * v[2],
    ];
}

function invert3(m: Mat3): Mat3 | null {
    const [a, b, c, d, e, f, g, h, i] = m;
    const aCof = e * i - f * h;
    const bCof = -(d * i - f * g);
    const cCof = d * h - e * g;
    const det = a * aCof + b * bCof + c * cCof;
    if (det === 0) {
        return null;
    }
    const k = 1 / det;
    return [
        aCof * k, (c * h - b * i) * k, (b * f - c * e) * k,
        bCof * k, (a * i - c * g) * k, (c * d - a * f) * k,
        cCof * k, (b * g - a * h) * k, (a * e - b * d) * k,
    ];
}

// Port of QnDewarpingImageFilter::updateDewarpingParameters (source vs window aspect).
function computeUniforms(
    optics: DewarpOptics, view: ViewParams, aspectRatio: number, viewAspect: number,
): DewarpUniforms {
    const { hStretch, radius, xCenter, yCenter, fovRot, sphereAlpha, sphereBeta } = optics;
    const isSpherical = isSphericalProjection(optics.cameraProjection);
    const isHorizontal = isHorizontalMount(optics);
    const isPanoramic = view.panoramaFactor > 1;

    // The GL texture is uploaded flipped (UNPACK_FLIP_Y); the horizontal view flips y here.
    const yFlip = isHorizontal ? -1 : 1;
    const scaledAspectRatio = viewAspect / hStretch;
    const sourceScaledAspect = aspectRatio / hStretch;
    const maxX = 1.0;
    const maxY = 1.0;

    let cameraImageTransform: Mat3;
    let horizonTransform: Mat3 = IDENTITY;
    let viewTransform: Mat3;
    let unprojectionTransform: Mat3 = IDENTITY;
    let sphereRotationTransform: Mat3 = IDENTITY;

    if (isSpherical) {
        const centerX = maxX * 0.5;
        const centerY = maxY * 0.5;
        cameraImageTransform = [
            centerX / Math.PI, 0, centerX,
            0, (centerY / Math.PI) * aspectRatio, centerY,
            0, 0, 1,
        ];
        horizonTransform = mul(
            mul(rotate('z', -sphereAlpha), rotate('x', -sphereBeta)),
            rotate('z', sphereAlpha),
        );
    } else {
        const cameraRoll = (fovRot * Math.PI) / 180;
        const rollSin = Math.sin(cameraRoll);
        const rollCos = Math.cos(cameraRoll);
        const cameraRollMatrix: Mat3 = [rollCos, -rollSin, 0, rollSin, rollCos, 0, 0, 0, 1];
        const cameraImageBase: Mat3 = [
            maxX * radius, 0, maxX * xCenter,
            // yCenter runs down from the top of the frame; the flipped texture's y runs up.
            0, maxY * radius * sourceScaledAspect, maxY * (1 - yCenter),
            0, 0, 1,
        ];
        cameraImageTransform = mul(cameraImageBase, cameraRollMatrix);
    }

    if (isPanoramic && isHorizontal) {
        viewTransform = [
            view.fov / maxX, 0, -0.5 * view.fov + view.xAngle,
            0, yFlip * view.fov / view.panoramaFactor / maxY,
            yFlip * -0.5 * view.fov / view.panoramaFactor - view.yAngle,
            0, 0, 1,
        ];
    } else if (isPanoramic) {
        // A ceiling band puts the rim on top; a table turns the band a half turn.
        const turn = -getFaceSign(optics);
        const bandHeight = view.fov / view.panoramaFactor;
        viewTransform = [
            turn * view.fov, 0, -turn * 0.5 * view.fov + view.xAngle,
            0, -turn * bandHeight, -view.yAngle - (turn < 0 ? bandHeight : 0),
            0, 0, 1,
        ];
        sphereRotationTransform = [1, 0, 0, 0, 0, -1, 0, 1, 0];
    } else {
        const kx = 2.0 * Math.tan(view.fov / 2.0);
        const ky = kx / hStretch;
        if (isHorizontal) {
            const sinX = Math.sin(view.xAngle);
            const cosX = Math.cos(view.xAngle);
            const sinY = Math.sin(view.yAngle);
            const cosY = Math.cos(view.yAngle);
            unprojectionTransform = [
                cosX * kx, sinX * sinY * ky, sinX * cosY,
                -sinX * kx, cosX * sinY * ky, cosX * cosY,
                0, cosY * ky, -sinY,
            ];
        } else {
            const faceSign = getFaceSign(optics);
            const sinP = Math.sin(view.xAngle);
            const cosP = Math.cos(view.xAngle);
            const sinT = Math.sin(view.yAngle);
            const cosT = Math.cos(view.yAngle);
            // A half turn about the view axis turns both window axes, so a table is not mirrored.
            unprojectionTransform = [
                -faceSign * cosP * kx, faceSign * cosT * sinP * ky, sinT * sinP,
                0, -faceSign * sinT * ky, cosT,
                faceSign * sinP * kx, faceSign * cosT * cosP * ky, sinT * cosP,
            ];
        }
        viewTransform = [
            1.0 / maxX, 0, -0.5,
            0, yFlip / (maxY * scaledAspectRatio), yFlip * -0.5 / scaledAspectRatio,
            0, 0, 1,
        ];
    }

    return {
        viewTransform,
        unprojectionTransform,
        sphereRotationTransform,
        cameraImageTransform,
        horizonTransform,
        projection: PROJECTION_INDEX[optics.cameraProjection],
        isPanoramic,
    };
}

// Camera projection -> unit sphere direction, the inverse of cameraProject in dewarp.frag.
function cameraUnproject(
    projection: number, planePoint: Vec3, inverseHorizon: Mat3 | null,
): Vec3 | null {
    const px = planePoint[0];
    const py = planePoint[1];
    switch (projection) {
        case PROJECTION_INDEX[CameraProjection.Equidistant]: {
            const r = Math.hypot(px, py);
            if (r === 0) {
                return [0, 1, 0];
            }
            const theta = r * Math.PI / 2;
            const sinTheta = Math.sin(theta);
            return [px / r * sinTheta, Math.cos(theta), py / r * sinTheta];
        }
        case PROJECTION_INDEX[CameraProjection.Stereographic]: {
            const d = px * px + py * py;
            const y = (1 - d) / (1 + d);
            const scale = 1 + y;
            return [px * scale, y, py * scale];
        }
        case PROJECTION_INDEX[CameraProjection.Equisolid]: {
            const d = px * px + py * py;
            const y = 1 - d;
            const scale = Math.sqrt(Math.max(0, 1 + y));
            return [px * scale, y, py * scale];
        }
        default: {
            const lon = px;
            const lat = py;
            const p: Vec3 = [
                Math.sin(lon) * Math.cos(lat),
                Math.cos(lon) * Math.cos(lat),
                Math.sin(lat),
            ];
            if (!inverseHorizon) {
                return null;
            }
            return applyMatrix(inverseHorizon, p);
        }
    }
}
/* eslint-enable occurra/no-magic-numbers, occurra/no-single-letter-names */

const PERIMETER_STEPS = 4;

// The projection bends edges and can hide a corner, so sample the perimeter, not the corners.
function projectRectToWindow(
    projectPoint: (x: number, y: number) => WindowPoint | null, view: ViewParams, rect: Rect,
): Rect | null {
    // A panorama wraps at +-pi; unwrap each sample to the nearest period to avoid a seam span.
    const uPeriod = view.panoramaFactor > 1 ? (2 * Math.PI) / view.fov : 0;
    let anchorU: number | null = null;
    let minU = Number.POSITIVE_INFINITY;
    let minV = Number.POSITIVE_INFINITY;
    let maxU = Number.NEGATIVE_INFINITY;
    let maxV = Number.NEGATIVE_INFINITY;
    let hasSample = false;
    for (let step = 0; step < PERIMETER_STEPS; step++) {
        const nearShare = step / PERIMETER_STEPS;
        const farShare = 1 - nearShare;
        const samples: [number, number][] = [
            [rect.x + nearShare * rect.width, rect.y],
            [rect.x + rect.width, rect.y + nearShare * rect.height],
            [rect.x + farShare * rect.width, rect.y + rect.height],
            [rect.x, rect.y + farShare * rect.height],
        ];
        for (const [cx, cy] of samples) {
            const uv = projectPoint(cx, cy);
            if (!uv) {
                continue;
            }
            hasSample = true;
            let sampleU = uv.u;
            if (uPeriod > 0) {
                if (anchorU === null) {
                    anchorU = sampleU;
                } else {
                    sampleU -= uPeriod * Math.round((sampleU - anchorU) / uPeriod);
                }
            }
            minU = Math.min(minU, sampleU);
            minV = Math.min(minV, uv.v);
            maxU = Math.max(maxU, sampleU);
            maxV = Math.max(maxV, uv.v);
        }
    }
    if (!hasSample) {
        return null;
    }
    // An unwrapped box can land periods off the window; show it at the period nearest the centre.
    if (uPeriod > 0) {
        const VIEW_CENTER_U = 0.5;
        const shift = uPeriod * Math.round(((minU + maxU) / 2 - VIEW_CENTER_U) / uPeriod);
        minU -= shift;
        maxU -= shift;
    }
    if (maxU < 0 || minU > 1 || maxV < 0 || minV > 1) {
        return null;
    }
    return { x: minU, y: minV, width: maxU - minU, height: maxV - minV };
}

export function createDewarpProjection(
    optics: DewarpOptics, view: ViewParams, sourceAspect: number,
): DewarpProjection {
    const windowAspect = getDewarpWindowAspect(optics, view.panoramaFactor, sourceAspect);
    const uniforms = computeUniforms(optics, view, sourceAspect, windowAspect);
    const inverseCameraImage = invert3(uniforms.cameraImageTransform);
    const inverseHorizon = invert3(uniforms.horizonTransform);
    const inverseSphere = invert3(uniforms.sphereRotationTransform);
    const inverseUnproject = invert3(uniforms.unprojectionTransform);
    const inverseView = invert3(uniforms.viewTransform);

    // The view uv can run outside 0..1: a corner that left the screen still shapes its box.
    const projectPoint = (x: number, y: number): WindowPoint | null => {
        if (!inverseCameraImage) {
            return null;
        }
        // The GL texture is flipped (UNPACK_FLIP_Y), so y mirrors.
        const planePoint = applyMatrix(inverseCameraImage, [x, 1 - y, 1]);
        const direction = cameraUnproject(uniforms.projection, planePoint, inverseHorizon);
        if (!direction) {
            return null;
        }
        let viewX: number;
        let viewY: number;
        if (uniforms.isPanoramic) {
            if (!inverseSphere) {
                return null;
            }
            const bandDirection = applyMatrix(inverseSphere, direction);
            viewX = Math.atan2(bandDirection[0], bandDirection[1]);
            viewY = Math.asin(clamp(bandDirection[2], -1, 1));
        } else {
            if (!inverseUnproject) {
                return null;
            }
            const viewPoint = applyMatrix(inverseUnproject, direction);
            if (viewPoint[2] <= 0) {
                return null; //< Behind the camera.
            }
            viewX = viewPoint[0] / viewPoint[2];
            viewY = viewPoint[1] / viewPoint[2];
        }
        if (!inverseView) {
            return null;
        }
        const uvh = applyMatrix(inverseView, [viewX, viewY, 1]);
        return { u: uvh[0] / uvh[2], v: uvh[1] / uvh[2] };
    };

    return {
        uniforms,
        windowAspect,
        projectPoint,
        projectRect: (rect: Rect): Rect | null => projectRectToWindow(projectPoint, view, rect),
    };
}
