"""Rasterize animated LCD faces and pack per-row color changes."""
import argparse
from collections import Counter
from dataclasses import dataclass, replace
from math import ceil
from pathlib import Path

import numpy as np
from PIL import Image

FPS = 30
SCALE = 4
STAGE = 64
SHARED_ROW = 32
ROW_SEQUENCE = 255
COVERAGE_LEVELS = (2, 8, 14)
RGB = np.array([[0, 0, 0], [24, 68, 85], [65, 152, 185], [135, 232, 255]], dtype=np.uint16)
AMBER_RGB = np.array([[0, 0, 0], [76, 54, 21], [169, 122, 50], [255, 185, 77]], dtype=np.uint16)
FAILURE_RGB = np.array([AMBER_RGB[0], [80, 30, 24], [171, 54, 48], [252, 73, 72]], dtype=np.uint16)
BLUSH_RGB = np.array([AMBER_RGB[0], [147, 63, 42], [245, 128, 108]], dtype=np.uint16)
BLUSH_X = (90, 204)
BLUSH_Y, BLUSH_WIDTH, BLUSH_HEIGHT = 139, 26, 7
BLUSH_ROWS = tuple(sum(3 << (start + (BLUSH_HEIGHT - row - 1) // 2) for start in (3, 10, 17))
                   for row in range(BLUSH_HEIGHT))

# Static accents sit beyond the moving parts so they never need to be redrawn.
AMBER_CHROME = (
    (24, 40, 272, 1, (64, 32, 8)), (24, 199, 272, 1, (64, 32, 8)),
    (23, 41, 1, 158, (64, 32, 8)), (296, 41, 1, 158, (64, 32, 8)),
    (28, 40, 25, 1, (173, 83, 16)), (267, 40, 25, 1, (173, 83, 16)),
    (28, 199, 25, 1, (173, 83, 16)), (267, 199, 25, 1, (173, 83, 16)),
    (36, 54, 8, 3, (255, 167, 56)), (48, 54, 4, 3, (143, 63, 8)),
    (268, 184, 3, 2, (116, 55, 8)), (274, 184, 3, 2, (155, 73, 8)),
    (280, 184, 3, 2, (196, 96, 16)),
)


@dataclass(frozen=True)
class Glyph:
    width: float
    height: float
    bend: float
    slant: float = 0
    hollow: float = 0
    lid: float = 0
    chevron: float = 0
    ellipse: float = 0
    angry_lid: float = 0


@dataclass(frozen=True)
class Face:
    left: Glyph
    right: Glyph
    mouth: Glyph
    gaze: int = 0
    rise: int = 0
    mouth_lift: int = 0
    eye_tilt: int = 0
    blush: int = 0
    tint: int = 0


REST = Face(Glyph(17, 16, -1, -2.5), Glyph(17, 15, -1, 2.5), Glyph(9, 2, 3))
BLINK = Face(Glyph(17, 1.6, 2, -1), Glyph(17, 1.6, 2, 1), REST.mouth)
LEFT = Face(Glyph(16, 15, -1, -3), Glyph(17, 20, 0, 1), Glyph(8, 2.1, 1), -8, 0)
RIGHT = Face(Glyph(16, 20, -1, -1), Glyph(17, 15, -1, 3), Glyph(8, 2.1, 1), 8, -1)
HAPPY = Face(Glyph(19, 3, -8, -.5), Glyph(19, 3, -8, .5), Glyph(17, 7, 5, 0, 0.48), 0, -3)
LAUGH = Face(HAPPY.left, HAPPY.right, Glyph(18, 10, 5, 0, .54), 0, -5)
STARTLED = Face(Glyph(15, 22, 0, -1), Glyph(16, 23, 0, 1), Glyph(8, 12, 0, 0, .59), 0, -5)
DOUBT = Face(Glyph(18, 6, 1, -4), Glyph(16, 19, -1, -3), Glyph(8, 2, -2, 4), 5, 0)
SLEEP = Face(Glyph(17, 2, 3, -1), Glyph(17, 2, 3, 1), Glyph(4, 3, 0, 0, .30), -1, 5)

# Key poses include the anticipation and the rebound after a move.
TUCK = Face(Glyph(20, 11, 1, -2), Glyph(20, 11, 1, 2), Glyph(10, 2, 1), 0, 4)
STRETCH = Face(Glyph(15, 20, -2, -3), Glyph(16, 19, -2, 3), Glyph(9, 3, 4), 0, -4)
LEFT_CUE = replace(TUCK, gaze=4, rise=2)
LEFT_PAST = Face(Glyph(15, 15, -2, -4), Glyph(15, 22, -1, 2), Glyph(9, 2, 1), -14, -2)
RIGHT_PAST = Face(Glyph(15, 22, -1, -2), Glyph(15, 15, -2, 4), Glyph(9, 2, 1), 14, -2)
LAUGH_TOP = Face(Glyph(22, 2.6, -10, -.5), Glyph(21, 2.8, -10, .5),
                 Glyph(18, 13, 6, 0, .60), 0, -11)
LAUGH_DOWN = replace(HAPPY, mouth=Glyph(21, 5, 6, 0, .42), rise=1)
GASP_PREP = replace(TUCK, mouth=Glyph(7, 2, -1), rise=6)
GASP_PEAK = Face(Glyph(13, 25, -1, -2), Glyph(14, 25, -1, 2),
                 Glyph(8, 16, 0, 0, .62), 0, -11)
DROWSY_DIP = replace(SLEEP, mouth=Glyph(5, 4, 0, 0, .40), rise=9)

KEYS = (
    (0, REST, "soft"), (25, REST, "soft"), (32, STRETCH, "in"),
    (38, BLINK, "out"), (40, BLINK, "soft"), (46, STRETCH, "out"), (52, REST, "soft"),
    (56, REST, "soft"), (62, LEFT_CUE, "soft"), (70, LEFT_PAST, "out"), (77, LEFT, "out"),
    (84, LEFT, "soft"), (98, RIGHT_PAST, "soft"), (106, RIGHT, "out"), (112, RIGHT, "soft"),
    (121, REST, "soft"),
    (128, REST, "soft"), (136, TUCK, "in"), (145, LAUGH_TOP, "out"),
    (154, LAUGH_DOWN, "soft"), (163, LAUGH, "out"), (171, HAPPY, "out"), (182, REST, "soft"),
    (191, REST, "soft"), (199, GASP_PREP, "in"), (208, GASP_PEAK, "out"),
    (220, STARTLED, "out"), (228, STARTLED, "soft"), (242, DOUBT, "soft"),
    (251, DOUBT, "soft"), (264, REST, "out"),
    (273, REST, "soft"), (291, SLEEP, "in"), (307, DROWSY_DIP, "soft"),
    (317, SLEEP, "out"), (325, SLEEP, "soft"), (337, REST, "out"), (360, REST, "soft"),
)

AMBER_REST_EYE = Glyph(20.8, 15, 0)
AMBER_REST = Face(AMBER_REST_EYE, AMBER_REST_EYE, Glyph(7.75, 1, 0), rise=2)
AMBER_NARROW_EYE = replace(AMBER_REST_EYE, height=14)
AMBER_LEFT = replace(AMBER_REST, gaze=-8, left=AMBER_NARROW_EYE)
AMBER_RIGHT = replace(AMBER_REST, gaze=8, right=AMBER_NARROW_EYE)


def amber_lid_pose(lid):
    eye = replace(AMBER_REST_EYE, lid=lid)
    return replace(AMBER_REST, left=eye, right=eye)


AMBER_CLIPS = (
    (
        (0, AMBER_REST, "soft"),
        (6, amber_lid_pose(.82), "in-cubic"), (8, amber_lid_pose(1), "out"),
        (15, amber_lid_pose(1), "soft"), (19, amber_lid_pose(.22), "out"),
        (26, AMBER_REST, "out"), (29, amber_lid_pose(.055), "soft"),
        (35, AMBER_REST, "out"), (36, AMBER_REST, "soft"),
    ),
    (
        (0, AMBER_REST, "soft"), (16, replace(AMBER_LEFT, gaze=-9), "soft"), (24, AMBER_LEFT, "out"),
        (40, AMBER_LEFT, "soft"), (62, AMBER_REST, "soft"), (64, AMBER_REST, "soft"),
    ),
    (
        (0, AMBER_REST, "soft"), (16, replace(AMBER_RIGHT, gaze=9), "soft"), (24, AMBER_RIGHT, "out"),
        (38, AMBER_RIGHT, "soft"), (59, AMBER_REST, "soft"), (61, AMBER_REST, "soft"),
    ),
)

LOGIN_REST = replace(AMBER_REST, mouth=Glyph(12, 1.55, 5))
LOGIN_WELCOME_EYE = replace(AMBER_REST_EYE, lid=.14)
LOGIN_CLOSED_EYE = replace(AMBER_REST_EYE, lid=1)
LOGIN_SMILING_EYE = Glyph(18, 2.5, -6.5)
LOGIN_BROAD_SMILE = replace(LOGIN_REST, mouth=Glyph(16, 1.8, 7.2), mouth_lift=3)
LOGIN_NOD = replace(LOGIN_REST, rise=8, left=LOGIN_WELCOME_EYE, right=LOGIN_WELCOME_EYE)
LOGIN_FROM_LOGOUT = replace(AMBER_REST, mouth_lift=-12)
LOGIN_WIDE_EYE = replace(AMBER_REST_EYE, height=18.25)
LOGIN_SURPRISE = replace(LOGIN_REST, left=LOGIN_WIDE_EYE, right=LOGIN_WIDE_EYE,
                         mouth=Glyph(15, 11, 0, ellipse=1), rise=0, mouth_lift=2, blush=2)
LOGIN_GREETING_SMILE = replace(LOGIN_BROAD_SMILE, mouth_lift=6, blush=2)
LOGIN_LIP_STROKE = 2.5
LOGIN_KEYS = (
    (0, LOGIN_FROM_LOGOUT, "soft"), (10, LOGIN_FROM_LOGOUT, "soft"),
    (23, LOGIN_SURPRISE, "out"), (38, LOGIN_SURPRISE, "soft"),
    (55, LOGIN_GREETING_SMILE, "soft"), (72, LOGIN_GREETING_SMILE, "soft"),
    (95, LOGIN_REST, "soft"), (108, LOGIN_REST, "soft"),
)
FAREWELL_DIP = replace(LOGIN_REST, left=Glyph(19.8, 8.7, 0, -2.1),
                       right=Glyph(19.8, 9.2, 0, 2.1), mouth=Glyph(8.8, 1.25, -3.4),
                       gaze=-3, rise=10, mouth_lift=-3)
LOGOUT_FAREWELL_KEYS = (
    (0, LOGIN_REST, "soft"), (28, LOGIN_REST, "soft"),
    (36, replace(LOGIN_REST, rise=0, mouth=Glyph(9.5, 1.45, 2)), "out"),
    (54, FAREWELL_DIP, "soft"), (60, replace(FAREWELL_DIP, rise=9), "out"),
    (78, replace(FAREWELL_DIP, rise=9), "soft"),
    (99, LOGIN_FROM_LOGOUT, "soft"), (120, LOGIN_FROM_LOGOUT, "soft"),
)
SLEEPING_EYE = Glyph(15, 1.0, 1.5)
BOOT_SLEEP = replace(LOGIN_FROM_LOGOUT, left=SLEEPING_EYE, right=SLEEPING_EYE, mouth=Glyph(4.5, .9, 0))
WAKING_EYE = Glyph(18.5, 6.0, .6)
WAKE_PEEK = replace(BOOT_SLEEP, left=WAKING_EYE, right=WAKING_EYE)
WAKE_OPENING = (
    (0, BOOT_SLEEP, "soft"), (3, BOOT_SLEEP, "soft"),
    (13, WAKE_PEEK, "in"), (27, LOGIN_FROM_LOGOUT, "out"),
)
WAKE_SETTLED_AT = 31
PASSWORD_WAKE_KEYS = (*WAKE_OPENING, (WAKE_SETTLED_AT, LOGIN_FROM_LOGOUT, "soft"))
WAKE_KEYS = (
    *WAKE_OPENING,
    *((tick + WAKE_SETTLED_AT, pose, curve) for tick, pose, curve in LOGIN_KEYS[1:]),
)
LOGIN_ANGRY = replace(LOGIN_FROM_LOGOUT, left=replace(AMBER_REST_EYE, angry_lid=1),
                      right=replace(AMBER_REST_EYE, angry_lid=-1),
                      mouth=Glyph(12, 1.45, -6), tint=3)
LOGIN_FAILURE_KEYS = (
    (0, LOGIN_FROM_LOGOUT, "soft"), (12, LOGIN_FROM_LOGOUT, "soft"),
    (20, replace(LOGIN_ANGRY, rise=0), "out"), (23, replace(LOGIN_ANGRY, rise=3), "soft"),
    (27, LOGIN_ANGRY, "soft"), (49, LOGIN_ANGRY, "soft"),
    (64, LOGIN_FROM_LOGOUT, "soft"), (78, LOGIN_FROM_LOGOUT, "soft"),
)

LOGIN_SLOW_BLINK = replace(LOGIN_REST, left=LOGIN_CLOSED_EYE, right=LOGIN_CLOSED_EYE)
LOGIN_WINK = replace(LOGIN_REST, left=LOGIN_CLOSED_EYE, mouth=Glyph(13, 1.65, 6), mouth_lift=3)
LOGIN_TILT = replace(LOGIN_REST, gaze=4, eye_tilt=5,
                     mouth=replace(LOGIN_REST.mouth, slant=-2.5))
LOGIN_EYE_SMILE = replace(LOGIN_BROAD_SMILE, left=LOGIN_SMILING_EYE, right=LOGIN_SMILING_EYE)
LOGIN_UPWARD_EYE = replace(AMBER_REST_EYE, height=16.5)
LOGIN_LOOK_UP = replace(LOGIN_REST, left=LOGIN_UPWARD_EYE, right=LOGIN_UPWARD_EYE, rise=-9, mouth_lift=-3)
LOGIN_IDLE_VARIANTS = {
    "Slow-Blink": (
        (0, LOGIN_REST, "soft"), (15, LOGIN_REST, "soft"), (30, LOGIN_SLOW_BLINK, "in"),
        (34, LOGIN_SLOW_BLINK, "soft"), (51, LOGIN_REST, "out"), (82, LOGIN_REST, "soft"),
    ),
    "Wink": (
        (0, LOGIN_REST, "soft"), (13, LOGIN_REST, "soft"), (23, LOGIN_WINK, "in-cubic"),
        (30, LOGIN_WINK, "soft"), (42, LOGIN_REST, "out"), (75, LOGIN_REST, "soft"),
    ),
    "Smile": (
        (0, LOGIN_REST, "soft"), (15, LOGIN_REST, "soft"), (31, LOGIN_BROAD_SMILE, "soft"),
        (48, LOGIN_BROAD_SMILE, "soft"), (69, LOGIN_REST, "soft"), (84, LOGIN_REST, "soft"),
    ),
    "Head-Tilt": (
        (0, LOGIN_REST, "soft"), (12, LOGIN_REST, "soft"), (31, LOGIN_TILT, "soft"),
        (48, LOGIN_TILT, "soft"), (69, LOGIN_REST, "soft"), (86, LOGIN_REST, "soft"),
    ),
    "Side-Look": (
        (0, LOGIN_REST, "soft"), (12, LOGIN_REST, "soft"), (28, replace(LOGIN_REST, gaze=-11), "soft"),
        (42, replace(LOGIN_REST, gaze=-11), "soft"), (59, replace(LOGIN_REST, gaze=11), "soft"),
        (71, replace(LOGIN_REST, gaze=11), "soft"), (88, LOGIN_REST, "soft"), (98, LOGIN_REST, "soft"),
    ),
    "Nod": (
        (0, LOGIN_REST, "soft"), (14, LOGIN_REST, "soft"), (31, LOGIN_NOD, "soft"),
        (36, LOGIN_NOD, "soft"), (51, replace(LOGIN_REST, rise=-2), "out"),
        (62, LOGIN_REST, "soft"), (78, LOGIN_REST, "soft"),
    ),
    "Eye-Smile": (
        (0, LOGIN_REST, "soft"), (12, LOGIN_REST, "soft"), (33, LOGIN_EYE_SMILE, "soft"),
        (52, LOGIN_EYE_SMILE, "soft"), (74, LOGIN_REST, "soft"), (88, LOGIN_REST, "soft"),
    ),
    "Look-Up": (
        (0, LOGIN_REST, "soft"), (14, LOGIN_REST, "soft"), (32, LOGIN_LOOK_UP, "soft"),
        (51, LOGIN_LOOK_UP, "soft"), (70, LOGIN_REST, "soft"), (84, LOGIN_REST, "soft"),
    ),
}

EXCITED_EYE_SCALE = 0.9
EXCITED_EYE = Glyph(13.75 * EXCITED_EYE_SCALE, 12.65 * EXCITED_EYE_SCALE, 0)
EXCITED_SQUEEZED_EYE = replace(EXCITED_EYE, lid=1)
EXCITED_SQUEEZE = replace(LOGIN_REST, left=EXCITED_SQUEEZED_EYE, right=EXCITED_SQUEEZED_EYE,
                          mouth=Glyph(9.5, 1.5, 0), rise=3, mouth_lift=6)
EXCITED_FACE = replace(EXCITED_SQUEEZE, left=replace(EXCITED_EYE, chevron=1),
                       right=replace(EXCITED_EYE, chevron=-1), rise=0, mouth_lift=25)
EXCITED_KEYS = (
    (0, LOGIN_REST, "soft"), (12, LOGIN_REST, "soft"), (19, EXCITED_SQUEEZE, "in-cubic"),
    (26, replace(EXCITED_FACE, rise=-7), "out"), (34, replace(EXCITED_FACE, rise=2), "soft"),
    (41, replace(EXCITED_FACE, rise=-3), "out"), (52, EXCITED_FACE, "soft"),
    (72, EXCITED_FACE, "soft"), (80, replace(EXCITED_SQUEEZE, rise=0), "in"),
    (91, LOGIN_REST, "out"), (108, LOGIN_REST, "soft"),
)

CURIOUS_FACE = replace(LOGIN_REST, left=replace(AMBER_REST_EYE, height=17.5),
                       mouth=Glyph(1.6, 1.6, 0), gaze=11)
CURIOUS_KEYS = (
    (0, LOGIN_REST, "soft"), (8, LOGIN_REST, "soft"),
    (14, replace(LOGIN_REST, gaze=-2), "in"),
    (25, replace(CURIOUS_FACE, gaze=13), "out"), (33, CURIOUS_FACE, "out"),
    (66, CURIOUS_FACE, "soft"), (89, LOGIN_REST, "soft"), (108, LOGIN_REST, "soft"),
)


def mix(a, b, t):
    return a + (b - a) * t


def blend_glyph(a, b, t):
    return Glyph(*(mix(getattr(a, name), getattr(b, name), t) for name in vars(a)))


def eased(t, curve):
    if curve == "in":
        return t * t
    if curve == "in-cubic":
        return t ** 3
    if curve == "out":
        return 1 - (1 - t) ** 2
    return t * t * (3 - 2 * t)


def motion_frames(shape_steps, keys=KEYS, *, fixed_mouth=False, mouth_y=156, smooth_until=0):
    poses = []
    for (start, a, _), (end, b, curve) in zip(keys, keys[1:]):
        eyelid_motion = any(eye.lid for eye in (a.left, a.right, b.left, b.right))
        for tick in range(start, end):
            t = eased((tick - start) / (end - start), curve)
            shape_step = t if eyelid_motion or tick < smooth_until else round(t * shape_steps) / shape_steps
            poses.append(Face(
                left=blend_glyph(a.left, b.left, shape_step),
                right=blend_glyph(a.right, b.right, shape_step),
                mouth=blend_glyph(a.mouth, b.mouth, shape_step),
                gaze=round(mix(a.gaze, b.gaze, t)),
                rise=round(mix(a.rise, b.rise, t)),
                mouth_lift=round(mix(a.mouth_lift, b.mouth_lift, t)),
                eye_tilt=round(mix(a.eye_tilt, b.eye_tilt, t)),
                blush=round(mix(a.blush, b.blush, t)),
                tint=round(mix(a.tint, b.tint, t)),
            ))
    for t, left in enumerate(poses):
        right = poses[max(0, t - 1)]
        if left.right.lid or right.right.lid:
            right = left
        mouth = poses[0] if fixed_mouth else poses[max(0, t - 2)]
        mouth_center = mouth_y + mouth.rise * 2 // 3 - mouth.mouth_lift
        yield ((left.left, 103 + left.gaze, 104 + left.rise + left.eye_tilt),
               (right.right, 217 + right.gaze, 104 + right.rise - right.eye_tilt),
               (mouth.mouth, 160 + mouth.gaze // 3, mouth_center)), left.blush, left.tint


def clip_frames(clips, shape_steps, logout_count, amber, *, firmware=False):
    for index, keys in enumerate(clips):
        logout = index < logout_count
        waking = keys is WAKE_KEYS or keys is PASSWORD_WAKE_KEYS
        failure = keys is LOGIN_FAILURE_KEYS
        farewell = keys is LOGOUT_FAREWELL_KEYS
        lip_stroke = LOGIN_LIP_STROKE if keys is LOGIN_KEYS or waking else 0
        smooth_until = 0
        if waking:
            smooth_until = WAKE_SETTLED_AT
        elif failure or (farewell and not firmware):
            smooth_until = keys[-1][0]
        # Keep the farewell contour changes within the UNO's 8-bit glyph index.
        clip_steps = 10 if farewell and firmware else shape_steps
        poses = motion_frames(clip_steps, keys, fixed_mouth=logout,
                              mouth_y=144 if amber and not logout else 156,
                              smooth_until=smooth_until)
        for tick, (positions, blush, tint) in enumerate(poses):
            yield tick, positions, blush, tint, lip_stroke, failure


def quantize_coverage(filled):
    height, width = (extent // SCALE for extent in filled.shape)
    coverage = filled.reshape(height, SCALE, width, SCALE).sum(axis=(1, 3))
    return np.digitize(coverage, COVERAGE_LEVELS).astype(np.uint8)


def raster(shape, lower_curve_power=4.0, upper_curve_power=4.0, *,
           output_scale=1.0, center=STAGE / 2, stroke=0, straight_bend=False):
    y, x = np.mgrid[:STAGE * SCALE, :STAGE * SCALE]
    x = ((x + 0.5) / SCALE - center) / output_scale
    y = ((y + 0.5) / SCALE - center) / output_scale
    nx = x / shape.width
    bend = np.minimum(1, 1.7 * (1 - np.abs(nx))) if straight_bend else 1 - nx**2
    midline = shape.bend * bend + shape.slant * nx
    top = np.abs(nx) < 1
    if shape.ellipse:
        lower_curve_power = mix(lower_curve_power, 2, shape.ellipse)
        upper_curve_power = mix(upper_curve_power, 2, shape.ellipse)
    curve_power = np.where(y > midline, lower_curve_power, upper_curve_power)
    height_at_x = shape.height * np.sqrt(np.clip(1 - np.abs(nx)**curve_power, 0, 1))
    filled = top & (np.abs(y - midline) <= height_at_x)
    if shape.angry_lid:
        inner_x = nx * np.sign(shape.angry_lid)
        cut = .58 * abs(shape.angry_lid) * (1 + inner_x) - 1
        filled &= y >= shape.height * cut
    if stroke and min(shape.width, shape.height) > stroke:
        inner_x = np.abs(x / (shape.width - stroke))
        void_height = (shape.height - stroke) * np.sqrt(np.clip(1 - inner_x**curve_power, 0, 1))
        filled &= ~((inner_x < 1) & (np.abs(y - midline) < void_height))
    elif shape.hollow > 0.06:
        inner = np.abs(nx) < shape.hollow
        void_height = shape.height * shape.hollow * np.sqrt(np.clip(1 - (nx / shape.hollow)**2, 0, 1))
        filled &= ~(inner & (np.abs(y - midline) < void_height))
    return quantize_coverage(filled)


def raster_eye(shape):
    # Keep the closed and smiling silhouettes, then introduce the larger,
    # softer shape progressively as the eye opens.
    openness = min(max((shape.height - 4) / (15 - 4), 0.0), 1.0)
    scaled = replace(shape, width=shape.width * 1.16 * (1 + 0.05 * openness),
                     height=shape.height * 1.06 * (1 + 0.12 * openness))
    return raster(scaled, lower_curve_power=4.0 - 0.55 * openness)


def raster_chevron(shape, output_scale):
    radius = 2.15 * EXCITED_EYE_SCALE
    arm_y = shape.height * abs(shape.chevron)
    half_stage = max(STAGE // 2, ceil((max(shape.width, arm_y) + radius) * output_scale) + 1)
    samples = 2 * half_stage * SCALE
    y, x = np.mgrid[:samples, :samples]
    x = ((x + .5) / SCALE - half_stage) / output_scale * np.sign(shape.chevron)
    y = np.abs((y + .5) / SCALE - half_stage) / output_scale
    # Fold the two arms across the horizontal center and draw the distance to one segment.
    x -= shape.width
    arm_x = -2 * shape.width
    along = np.clip((x * arm_x + y * arm_y) / (arm_x ** 2 + arm_y ** 2), 0, 1)
    return quantize_coverage((x - along * arm_x) ** 2 + (y - along * arm_y) ** 2 <= radius ** 2)


def raster_amber_eye(shape, output_scale):
    if shape.chevron:
        return raster_chevron(shape, output_scale)
    if shape.lid:
        # Keep the lower contour fixed and shade the fractional edge of the moving eyelid.
        open_eye = raster_amber_eye(AMBER_REST_EYE, output_scale)
        rows = np.flatnonzero(open_eye.any(axis=1))
        boundary = mix(rows[0], rows[-1] + 1, shape.lid)
        top = int(boundary)
        shade = np.digitize((top + 1 - boundary) * SCALE ** 2, COVERAGE_LEVELS)
        open_eye[:top] = 0
        open_eye[top] = np.minimum(open_eye[top], shade)
        return open_eye

    openness = min(max((shape.height - 4) / 10, 0.0), 1.0)
    curve_power = mix(4.0, 8.0, openness)
    # The final column must be empty because packed rows reserve it for the closing edge.
    center = (STAGE - 1) / 2 if output_scale > 1 else STAGE / 2
    return raster(shape, lower_curve_power=curve_power, upper_curve_power=curve_power,
                  output_scale=output_scale, center=center)


def raster_amber_mouth(shape):
    # Fractional width softens the ends of the bar without changing its height.
    distance = np.abs((np.arange(STAGE * SCALE) + 0.5) / SCALE - STAGE / 2)
    return quantize_coverage((distance[:, None] < shape.height) & (distance[None, :] < shape.width))


def glyph_rows(pixels):
    active = np.flatnonzero(np.any(pixels, axis=1))
    if not len(active):
        return 0, [b"\x00"]
    top = int(active[0])
    bottom = int(active[-1]) + 1
    rows = []
    for row in pixels[top:bottom]:
        changes = np.flatnonzero(np.diff(np.r_[0, row, 0]))
        assert len(changes) < SHARED_ROW and changes.max(initial=0) < STAGE
        rows.append(bytes([len(changes), *((int(x) << 2) | int(row[x]) for x in changes)]))
    return top, rows


def best_row_sequence(glyphs):
    # A reference costs two bytes; a dictionary entry adds a length and a 16-bit offset.
    counts = Counter()
    for rows in glyphs:
        next_start = {}
        for start in range(len(rows)):
            for end in range(start + 1, min(start + 22, len(rows)) + 1):
                if rows[end - 1][0] == ROW_SEQUENCE:
                    break  # Keep references one level deep on the UNO.
                if end == start + 1:
                    continue
                sequence = tuple(rows[start:end])
                if start >= next_start.get(sequence, 0):
                    counts[sequence] += 1
                    next_start[sequence] = end
    best, best_saving = (), 0
    for sequence, count in counts.items():
        if count > 1:
            size = sum(map(len, sequence))
            saving = count * (size - 2) - size - 3
            if saving > best_saving:
                best, best_saving = sequence, saving
    return best


def pack_row_sequences(glyphs):
    offsets, data = [], bytearray()
    while len(offsets) < 256:
        sequence = best_row_sequence(glyphs)
        if not sequence:
            break
        reference = bytes((ROW_SEQUENCE, len(offsets)))
        offsets.append(len(data))
        data.append(len(sequence))
        data.extend(b"".join(sequence))
        for rows in glyphs:
            packed = []
            i = 0
            while i < len(rows):
                if tuple(rows[i:i + len(sequence)]) == sequence:
                    packed.append(reference)
                    i += len(sequence)
                else:
                    packed.append(rows[i])
                    i += 1
            rows[:] = packed
    assert len(data) < 65536
    return offsets, data


def pack_atlas(atlas, *, sequences=False):
    frequencies = Counter(row for _, rows in atlas for row in rows)
    profitable = [(count * (len(row) - 1) - len(row) - 2, row)
                  for row, count in frequencies.items()]
    row_limit = ROW_SEQUENCE if sequences else 256
    frequent = [row for saving, row in sorted(profitable, reverse=True)[:row_limit - SHARED_ROW] if saving > 0]
    offsets, dictionary = [], bytearray()
    for row in frequent:
        offsets.append(len(dictionary))
        dictionary.extend(row)
    row_ids = {row: bytes((SHARED_ROW + i,)) for i, row in enumerate(frequent)}
    tokens = [[row_ids.get(row, row) for row in rows] for _, rows in atlas]
    sequence_offsets, sequence_data = pack_row_sequences(tokens) if sequences else ([], b"")
    entries, stream = [], bytearray()
    for (top, rows), encoded in zip(atlas, tokens):
        entries.append((len(stream), top, len(rows)))
        stream.extend(b"".join(encoded))
    return entries, stream, offsets, dictionary, sequence_offsets, sequence_data


def pack_steps(frames, clip_starts):
    # Each clip is independently seekable. Its first step is absolute, the rest are deltas.
    starts = set(clip_starts)
    offsets, stream = [], bytearray()
    for index, frame in enumerate(frames):
        if index in starts:
            offsets.append(len(stream))
            stream.extend(frame)
            continue
        previous = frames[index - 1]
        fields = [field for field in range(1, len(frame)) if frame[field] != previous[field]]
        ticks = frame[0]
        mask = sum(1 << (field - 1) for field in fields)
        record = mask | ((ticks if ticks <= 31 else 0) << 11)
        stream.extend(record.to_bytes(2, "little"))
        if ticks > 31:
            stream.append(ticks)
        stream.extend(frame[field] for field in fields)
    offsets.append(len(stream))
    assert offsets[-1] < 65536
    return offsets, stream


def game_poses(frames, clip_starts):
    # Each pair selects a clip and a 30 FPS tick, in game pose ID order.
    locations = (
        (0, 6), (0, 0),          # Reaction: wait, go
        (0, 4), (1, 20),         # Math: number, answer
        (4, 0), (5, 16), (8, 0), # Charge: empty, half, full
        (14, 31), (6, 50),       # Win, lose
    )
    poses = []
    for clip, tick in locations:
        start = clip_starts[clip]
        end = clip_starts[clip + 1]
        for frame in frames[start:end]:
            if tick < frame[0]:
                poses.append([*frame[:-1], 0])  # Keep game poses in the amber palette.
                break
            tick -= frame[0]
        else:
            raise ValueError(f"Game pose is outside clip {clip}")
    return poses


def palette565(colors):
    return ((colors[:, 0] >> 3) << 11) | ((colors[:, 1] >> 2) << 5) | (colors[:, 2] >> 3)


def expand565(colors):
    red, green, blue = (colors >> 11) & 31, (colors >> 5) & 63, colors & 31
    return np.stack(((red << 3) | (red >> 2), (green << 2) | (green >> 4),
                     (blue << 3) | (blue >> 2)), axis=-1).astype(np.uint8)


def cpp_array(name, kind, values):
    lines = [", ".join(str(v) for v in values[i:i + 20]) for i in range(0, len(values), 20)]
    return f"const {kind} {name}[] PROGMEM = {{\n  " + ",\n  ".join(lines) + "\n};\n"


def cpp_steps(name, frames):
    rows = []
    for frame in frames:
        parts = ", ".join("{" + ", ".join(map(str, frame[i:i + 3])) + "}" for i in (1, 4, 7))
        effects = "".join(f", {value}" for value in frame[10:])
        rows.append(f"  {{{frame[0]}, {{{parts}}}{effects}}}")
    return f"const Step {name}[] PROGMEM = {{\n" + ",\n".join(rows) + "\n};\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--header", type=Path, help="Write packed firmware data in addition to preview frames")
    parser.add_argument("--preview", type=Path, required=True)
    parser.add_argument("--shape-steps", type=int, default=5)
    parser.add_argument("--eye-scale", type=float, choices=(1.0, 1.5, 2.0), default=1.0)
    parser.add_argument("--theme",
                        choices=("blue", "amber", "amber-login", "amber-login-variations",
                                 "amber-logout-farewell", "amber-excited", "amber-curious", "amber-firmware"),
                        default="blue")
    args = parser.parse_args()
    firmware = args.theme == "amber-firmware"
    greeting_only = args.theme == "amber-login"
    has_blush = firmware or greeting_only
    logout_count = len(AMBER_CLIPS) if args.theme == "amber" or firmware else 0
    login_failure_clip = logout_count + 3
    logout_farewell_clip = login_failure_clip + 1
    login_idle_first = logout_farewell_clip + 1 if firmware else logout_count
    amber = args.theme != "blue"
    colors = AMBER_RGB if amber else RGB
    clips = AMBER_CLIPS if amber else (KEYS,)
    if greeting_only:
        clips = (LOGIN_KEYS,)
    elif args.theme == "amber-login-variations":
        clips = tuple(LOGIN_IDLE_VARIANTS.values())
    elif args.theme == "amber-logout-farewell":
        if args.header:
            parser.error("Omit --header to render the logout farewell preview.")
        clips = (LOGOUT_FAREWELL_KEYS,)
    elif args.theme == "amber-excited":
        clips = (EXCITED_KEYS,)
    elif args.theme == "amber-curious":
        clips = (CURIOUS_KEYS,)
    elif firmware:
        clips += (LOGIN_KEYS, WAKE_KEYS, PASSWORD_WAKE_KEYS, LOGIN_FAILURE_KEYS, LOGOUT_FAREWELL_KEYS,
                  *LOGIN_IDLE_VARIANTS.values())
    palette = palette565(colors)
    preview_palette = expand565(palette) if amber else colors.astype(np.uint8)
    failure_palettes = np.array([palette565(np.rint(mix(AMBER_RGB.astype(float), FAILURE_RGB, step / 3))
                                           .astype(np.uint16)) for step in (1, 2, 3)])
    failure_preview_colors = expand565(failure_palettes)
    chrome = AMBER_CHROME if amber else ()
    chrome_colors = palette565(np.array([rect[4] for rect in chrome], dtype=np.uint16)) if chrome else ()
    blush_palette = palette565(BLUSH_RGB)
    blush_colors = expand565(blush_palette)
    blush_mask = (np.array(BLUSH_ROWS)[:, None] & (1 << np.arange(BLUSH_WIDTH))) != 0
    # The 1.5x amber eye fits within the existing 6-bit edge coordinates.
    native_amber_eye = amber and args.eye_scale == 1.5
    raster_eye_scale = args.eye_scale if native_amber_eye else 1.0
    eye_scale_twice = 2 if native_amber_eye else int(args.eye_scale * 2)
    frames = []
    clip_starts = []
    atlas = []
    pointers = {}
    preview = args.preview
    preview.mkdir(parents=True, exist_ok=True)
    poses = clip_frames(clips, args.shape_steps, logout_count, amber, firmware=firmware)
    for frame_index, (clip_tick, positions, blush, tint, lip_stroke, failure) in enumerate(poses):
        parts = []
        screen = np.zeros((240, 320), dtype=np.uint8)
        for part_index, (glyph, cx, cy) in enumerate(positions):
            is_eye = part_index < 2
            if is_eye:
                pixels = raster_amber_eye(glyph, raster_eye_scale) if amber else raster_eye(glyph)
            else:
                pixels = (raster_amber_mouth(glyph) if amber and glyph == AMBER_REST.mouth
                          else raster(glyph, stroke=lip_stroke, straight_bend=failure))
            assert not any(np.any(edge) for edge in (pixels[0], pixels[-1], pixels[:, -1]))
            assert (native_amber_eye and is_eye) or not np.any(pixels[:, 0])
            if is_eye and eye_scale_twice != 2:
                repeats = np.diff(np.arange(len(pixels) + 1) * eye_scale_twice // 2)
            size = len(pixels) * eye_scale_twice // 2 if is_eye else len(pixels)
            x, y = cx - size // 2, cy - size // 2
            assert 0 <= x and x + size <= 320 and 0 <= y and y + size <= 240
            if args.header:
                if pixels.shape != (STAGE, STAGE):
                    parser.error("This expression exceeds the packed glyph size. Omit --header to render a preview.")
                key = pixels.tobytes()
                if key not in pointers:
                    pointers[key] = len(atlas)
                    atlas.append(glyph_rows(pixels))
                parts.extend((pointers[key], x, y))
            if is_eye and eye_scale_twice != 2:
                pixels = pixels.repeat(repeats, axis=0).repeat(repeats, axis=1)
            patch = screen[y:y + size, x:x + size]
            assert not np.any(patch[pixels != 0])
            patch[pixels != 0] = pixels[pixels != 0]
        if args.header:
            if has_blush:
                parts.append(blush)
            if firmware:
                parts.append(tint)
            if clip_tick == 0:
                clip_starts.append(len(frames))
            if clip_tick and frames[-1][1:] == parts:
                frames[-1][0] += 1
            else:
                frames.append([1, *parts])
        colors_at_tick = failure_preview_colors[tint - 1] if tint else preview_palette
        rendered = colors_at_tick[screen]
        if has_blush:
            for x in BLUSH_X:
                assert not np.any(screen[BLUSH_Y:BLUSH_Y + BLUSH_HEIGHT, x:x + BLUSH_WIDTH])
                if blush:
                    patch = rendered[BLUSH_Y:BLUSH_Y + BLUSH_HEIGHT, x:x + BLUSH_WIDTH]
                    patch[blush_mask] = blush_colors[blush]
        for (x, y, width, height, _), color in zip(chrome, chrome_colors):
            assert not np.any(screen[y:y + height, x:x + width])
            rendered[y:y + height, x:x + width] = expand565(color)
        Image.fromarray(rendered).save(preview / f"frame-{frame_index:03}.png")
    if not args.header:
        return
    glyphs, stream, offsets, dictionary, sequence_offsets, sequence_data = pack_atlas(atlas, sequences=firmware)
    step_bytes = len(frames) * (10 + has_blush)
    if firmware:
        # Sleep plays the password wake poses backward, packed in playback order.
        sleep_start = clip_starts[logout_count + 2]
        sleep_end = clip_starts[login_failure_clip]
        sleep_frames = frames[sleep_start:sleep_end][::-1]
        step_offsets, step_data = pack_steps(frames + sleep_frames, [*clip_starts, len(frames)])
        game_pose_data = game_poses(frames, clip_starts)
        step_lines = [f"constexpr uint8_t kRowSequence = {ROW_SEQUENCE};\n",
                      cpp_array("kRowSequenceOffsets", "uint16_t", sequence_offsets),
                      cpp_array("kRowSequences", "uint8_t", list(sequence_data)),
                      cpp_array("kClipOffsets", "uint16_t", step_offsets),
                      cpp_array("kStepData", "uint8_t", list(step_data)),
                      cpp_steps("kGamePoses", game_pose_data)]
        step_bytes = len(step_data) + 2 * len(step_offsets) + sum(map(len, game_pose_data))
    else:
        step_lines = [cpp_steps("kSteps", frames)]
    lines = ["#pragma once\n#include <avr/pgmspace.h>\n#include <stdint.h>\n",
             f"constexpr uint16_t kFramePeriodUs = {1000000 // FPS};\nconstexpr uint8_t kStage = {STAGE};\n",
             f"constexpr uint8_t kEyeScaleTwice = {eye_scale_twice};\n",
             f"constexpr uint8_t kSharedRow = {SHARED_ROW};\n",
             "struct GlyphEntry { uint16_t offset; uint8_t top, height; };\n",
             "struct Part { uint8_t glyph, x, y; };\n",
             "struct Step { uint8_t ticks; Part parts[3];"
             + (" uint8_t blush;" if has_blush else "")
             + (" uint8_t tint;" if firmware else "") + " };\n",
             "const GlyphEntry kGlyphs[] PROGMEM = {\n" + ",\n".join(
                 f"  {{{offset}, {top}, {height}}}" for offset, top, height in glyphs) + "\n};\n",
             *step_lines,
             cpp_array("kGlyphData", "uint8_t", list(stream)),
             cpp_array("kFrequentRowOffsets", "uint16_t", offsets),
             cpp_array("kFrequentRows", "uint8_t", list(dictionary)),
             cpp_array("kPalette", "uint16_t", palette.tolist())]
    if chrome:
        lines += ["struct ChromeRect { uint16_t x; uint8_t y; uint16_t width; uint8_t height; uint16_t color; };\n",
                  "const ChromeRect kChrome[] PROGMEM = {\n" + ",\n".join(
                      f"  {{{x}, {y}, {width}, {height}, {color}}}"
                      for (x, y, width, height, _), color in zip(chrome, chrome_colors)
                  ) + "\n};\n"]
    if amber:
        clip_ranges = list(zip(clip_starts, clip_starts[1:] + [len(frames)]))
        if not greeting_only:
            for index, (first, end) in enumerate(clip_ranges):
                if firmware and logout_count <= index < login_failure_clip:
                    assert (frames[first][1:] == frames[0][1:]) == (index == logout_count)
                    sleep = clip_starts[logout_count + 1]
                    if index != logout_count:
                        assert frames[first][1:] == frames[sleep][1:]
                    rest = 0 if index == logout_count + 2 else clip_starts[login_idle_first]
                    assert frames[end - 1][1:] == frames[rest][1:]
                    continue
                if firmware and index == logout_farewell_clip:
                    assert frames[first][1:] == frames[clip_starts[login_idle_first]][1:]
                    assert frames[end - 1][1:] == frames[0][1:]
                    continue
                rest = clip_starts[login_idle_first if index >= logout_count and index != login_failure_clip else 0]
                assert frames[first][1:] == frames[end - 1][1:] == frames[rest][1:]
        if not firmware:
            lines += ["struct Clip { uint16_t first, end; };\n",
                      "const Clip kClips[] PROGMEM = {\n" + ",\n".join(
                          f"  {{{first}, {end}}}" for first, end in clip_ranges
                      ) + "\n};\n"]
        if firmware:
            lines.append(f"constexpr uint8_t kLoginGreetingClip = {logout_count};\n"
                         f"constexpr uint8_t kWakeGreetingClip = {logout_count + 1};\n"
                         f"constexpr uint8_t kPasswordWakeClip = {logout_count + 2};\n"
                         f"constexpr uint8_t kLoginFailureClip = {login_failure_clip};\n"
                         f"constexpr uint8_t kLogoutFarewellClip = {logout_farewell_clip};\n"
                         f"constexpr uint8_t kLoginClipFirst = {login_idle_first};\n"
                         f"constexpr uint8_t kSleepClip = {len(clips)};\n")
            lines.append(cpp_array("kFailurePalettes", "uint16_t", failure_palettes.ravel().tolist()))
    if has_blush:
        lines += [f"constexpr uint8_t kBlushY = {BLUSH_Y}, kBlushWidth = {BLUSH_WIDTH}, "
                  f"kBlushHeight = {BLUSH_HEIGHT};\n",
                  cpp_array("kBlushX", "uint16_t", list(BLUSH_X)),
                  cpp_array("kBlushRows", "uint32_t", list(BLUSH_ROWS)),
                  cpp_array("kBlushPalette", "uint16_t", blush_palette.tolist())]
    if eye_scale_twice % 2 == 0:
        lines.insert(3, f"constexpr uint8_t kEyeScale = {eye_scale_twice // 2};\n")
    assert len(glyphs) <= 256 and len(stream) < 65536 and all(0 < entry[0] < 256 for entry in frames)
    args.header.write_text("\n".join(lines), encoding="ascii")
    size = (len(glyphs)*4 + step_bytes + len(stream) + 2*len(offsets)
            + len(sequence_data) + 2*len(sequence_offsets) + len(dictionary)
            + len(colors)*2 + len(chrome)*8 + (len(clips)*4 if amber and not firmware else 0))
    print(f"{len(glyphs)} glyphs, {len(frames)} steps, {size} bytes of packed animation")


if __name__ == "__main__":
    main()
