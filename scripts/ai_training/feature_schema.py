"""Shared feature extractors mirrored 1:1 in C++ (AutoRigClassifier & AutoVrOnnxRuntime).

Keeping Python training feature extraction mathematically identical to the C++
runtime extractors guarantees zero train/serve skew when compact .onnx
classifiers are loaded via NexVR::AI::AiModelLoader.
"""

from __future__ import annotations

import math
import re
from dataclasses import dataclass
from typing import Dict, List, Sequence, Tuple

JOINT_FEATURE_DIM = 48
CAMERA_FEATURE_DIM = 8
HUD_FEATURE_DIM = 8

# Class 0 = NONE; Classes 1..27 mirror vrinject::CanonicalJointSlot (0..26) + 1.
CANONICAL_JOINT_CLASSES: List[str] = [
    "NONE",
    "HEAD",
    "LEFT_EYE",
    "RIGHT_EYE",
    "NECK",
    "SPINE_0",
    "SPINE_1",
    "SPINE_2",
    "HIP",
    "L_CLAVICLE",
    "R_CLAVICLE",
    "L_UPPER_ARM",
    "R_UPPER_ARM",
    "L_FOREARM",
    "R_FOREARM",
    "L_FOREARM_TWIST",
    "R_FOREARM_TWIST",
    "L_HAND",
    "R_HAND",
    "L_INDEX_1",
    "L_MIDDLE_1",
    "L_PINKY_1",
    "R_INDEX_1",
    "R_MIDDLE_1",
    "R_PINKY_1",
    "R_WEAPON",
    "L_WEAPON",
    "SCABBARD",
]

SLOT_TO_CLASS_ID: Dict[str, int] = {name: i for i, name in enumerate(CANONICAL_JOINT_CLASSES)}

HUD_CLASSES: List[str] = [
    "WORLD_3D",
    "HUD_NEAR_PLANE",
    "HUD_FAR_PLANE",
    "FULLSCREEN_OVERLAY",
]

_AUX_OR_CLOTH_TOKENS = {
    "aux", "end", "tip", "ik", "pole", "target", "helper", "cloth", "cape", "skirt",
    "coat", "ribbon", "ponytail", "bangs", "hair", "leaf", "sim", "dummy", "ctrl",
    "control", "meta", "carpal", "metacarpal", "nub",
}
_TWIST_TOKENS = {"twist", "roll", "sup", "pron"}
_WEAPON_TOKENS = {
    "wep", "weapon", "sword", "blade", "gun", "rifle",
    "scabbard", "saya", "sheath", "holster",
}


@dataclass
class JointProbe:
    name: str
    parent_index: int = -1
    wx: float = 0.0
    wy: float = 0.0
    wz: float = 0.0
    has_world_pos: bool = True


def tokenize_joint_name(raw: str) -> List[str]:
    """Mirrors TokenizeJointName() in stereix-client/src/vr/auto_rig_classifier.cpp."""
    tokens: List[str] = []
    cur: List[str] = []

    def flush() -> None:
        if cur:
            tokens.append("".join(cur))
            cur.clear()

    for i, ch in enumerate(raw):
        if not ch.isalnum():
            flush()
            continue
        if cur:
            prev = raw[i - 1]
            camel_boundary = (
                (prev.islower() and ch.isupper())
                or (prev.isalpha() and ch.isdigit())
                or (prev.isdigit() and ch.isalpha())
            )
            if camel_boundary:
                flush()
        cur.append(ch.lower())
    flush()
    return tokens


def detect_joint_side(tokens: Sequence[str], lower_raw: str) -> int:
    """Returns -1=none/unknown, 0=left, 1=right."""
    saw_left = any(t in ("l", "left", "lf", "lft") for t in tokens)
    saw_right = any(t in ("r", "right", "rt", "rht") for t in tokens)
    if saw_left and not saw_right:
        return 0
    if saw_right and not saw_left:
        return 1
    if "left" in lower_raw and "right" not in lower_raw:
        return 0
    if "right" in lower_raw and "left" not in lower_raw:
        return 1
    return -1


def extract_joint_features(joints: Sequence[JointProbe], idx: int) -> List[float]:
    """Produces the exact 48-float feature vector mirrored by AutoRigClassifier::ExtractJointFeatures."""
    j = joints[idx]
    lower_raw = j.name.lower()
    tokens = tokenize_joint_name(j.name)
    tok_set = set(tokens)
    side = detect_joint_side(tokens, lower_raw)

    f = [0.0] * JOINT_FEATURE_DIM

    # [0..2] side one-hot
    f[0] = 1.0 if side == 0 else 0.0
    f[1] = 1.0 if side == 1 else 0.0
    f[2] = 1.0 if side == -1 else 0.0

    # [3..5] structural guards
    is_aux = bool(tok_set & _AUX_OR_CLOTH_TOKENS) or ("_end" in lower_raw) or ("_ik" in lower_raw)
    f[3] = 1.0 if is_aux else 0.0
    f[4] = 1.0 if (tok_set & _TWIST_TOKENS) else 0.0
    f[5] = 1.0 if (tok_set & _WEAPON_TOKENS) else 0.0

    # [6..40] 35 canonical token-group flags
    f[6] = 1.0 if ("head" in tok_set or "cranium" in tok_set) else 0.0
    f[7] = 1.0 if ("eye" in tok_set or "eyeball" in tok_set) else 0.0
    f[8] = 1.0 if ("neck" in tok_set) else 0.0
    f[9] = 1.0 if bool(tok_set & {"pelvis", "hips", "hip"}) else 0.0
    f[10] = 1.0 if bool(tok_set & {"spine", "torso"}) else 0.0
    f[11] = 1.0 if bool(tok_set & {"waist", "0", "01", "1"}) else 0.0
    f[12] = 1.0 if bool(tok_set & {"chest", "02", "2"}) else 0.0
    f[13] = 1.0 if bool(tok_set & {"upperchest", "03", "3"}) else 0.0
    f[14] = 1.0 if bool(tok_set & {"clavicle", "collar"}) else 0.0
    f[15] = 1.0 if ("shoulder" in tok_set) else 0.0
    f[16] = 1.0 if ("upperarm" in tok_set or "upper" in tok_set or "upperarm" in lower_raw) else 0.0
    f[17] = 1.0 if ("arm" in tok_set) else 0.0
    f[18] = 1.0 if (
        bool(tok_set & {"forearm", "lowerarm", "elbow"})
        or "forearm" in lower_raw
        or "lowerarm" in lower_raw
    ) else 0.0
    f[19] = 1.0 if bool(tok_set & {"fore", "lower"}) else 0.0
    f[20] = 1.0 if bool(tok_set & {"hand", "wrist", "palm"}) else 0.0
    f[21] = 1.0 if ("thumb" in tok_set) else 0.0
    f[22] = 1.0 if ("index" in tok_set) else 0.0
    f[23] = 1.0 if ("middle" in tok_set) else 0.0
    f[24] = 1.0 if ("ring" in tok_set) else 0.0
    f[25] = 1.0 if bool(tok_set & {"pinky", "little"}) else 0.0
    f[26] = 1.0 if bool(tok_set & {"1", "01", "prox", "proximal"}) else 0.0
    f[27] = 1.0 if bool(tok_set & {"2", "02", "inter", "intermediate"}) else 0.0
    f[28] = 1.0 if bool(tok_set & {"3", "03", "dist", "distal"}) else 0.0
    f[29] = 1.0 if bool(tok_set & {"wep", "weapon"}) else 0.0
    f[30] = 1.0 if bool(tok_set & {"sword", "katana", "blade"}) else 0.0
    f[31] = 1.0 if bool(tok_set & {"gun", "rifle"}) else 0.0
    f[32] = 1.0 if bool(tok_set & {"scabbard", "saya", "sheath", "holster"}) else 0.0
    f[33] = 1.0 if bool(tok_set & {"lid", "eyelid", "brow", "lash"}) else 0.0
    f[34] = 1.0 if bool(tok_set & {"face", "jaw", "mouth", "ear", "nose"}) else 0.0
    f[35] = 1.0 if bool(tok_set & {"hair", "bangs", "ponytail", "helmet", "mask"}) else 0.0
    f[36] = 1.0 if bool(tok_set & {"leg", "thigh", "calf", "shin", "foot", "toe", "ankle", "knee"}) else 0.0
    f[37] = 1.0 if bool(tok_set & {"root", "mesh", "bip", "mixamorig", "j"}) else 0.0
    f[38] = 1.0 if bool(tok_set & {"shield", "quiver", "bow", "arrow"}) else 0.0
    f[39] = 1.0 if bool(tok_set & {"cape", "cloak", "mantle", "skirt", "cloth"}) else 0.0
    f[40] = 1.0 if re.search(r"(?:^|[^0-9])0?1$", lower_raw) else 0.0

    # [41..47] Kinematic / tree topology priors
    f[41] = 1.0 if j.has_world_pos else 0.0
    if j.has_world_pos:
        f[42] = max(-1.0, min(2.0, j.wy / 2.0))
        f[43] = max(0.0, min(1.5, abs(j.wx)))
        f[44] = max(-1.5, min(1.5, j.wz))

    parent_dist = 0.0
    if j.has_world_pos and 0 <= j.parent_index < len(joints):
        p = joints[j.parent_index]
        if p.has_world_pos:
            dx, dy, dz = j.wx - p.wx, j.wy - p.wy, j.wz - p.wz
            parent_dist = min(1.5, math.sqrt(dx * dx + dy * dy + dz * dz))
    f[45] = parent_dist

    depth = 0
    cur = idx
    for _ in range(32):
        p_idx = joints[cur].parent_index
        if p_idx < 0 or p_idx >= len(joints) or p_idx == cur:
            break
        depth += 1
        cur = p_idx
    f[46] = min(1.0, depth / 16.0)

    children = sum(1 for k in joints if k.parent_index == idx)
    f[47] = min(1.0, children / 8.0)

    return f


def extract_camera_features(
    aspect_ratio: float,
    fov_deg: float,
    reverse_z: bool,
    left_handed: bool,
    orthonormal: bool,
    draw_calls: int,
    frame_motion_energy: float,
) -> List[float]:
    """Exact 8-float vector mirrored by AutoRigClassifier::ExtractCameraFeatures."""
    return [
        max(0.0, min(2.0, aspect_ratio / 4.0)),
        max(0.0, min(1.5, fov_deg / 180.0)),
        1.0 if reverse_z else 0.0,
        1.0 if left_handed else 0.0,
        1.0 if orthonormal else 0.0,
        max(0.0, min(1.0, math.log1p(max(0, draw_calls)) / 8.0)),
        max(0.0, min(1.0, max(0.0, frame_motion_energy) / 2.0)),
        max(0.0, min(2.0, abs(aspect_ratio - 1.777778))),
    ]


def extract_hud_features(
    depth_mean: float,
    depth_std: float,
    frac_near_zero: float,
    frac_near_one: float,
    flat_depth_ratio: float,
    edge_density: float,
    region_aspect_norm: float,
    reverse_z: bool,
) -> List[float]:
    """Exact 8-float vector mirrored by AutoVrOnnxRuntime::ExtractHudFeatures."""
    return [
        max(0.0, min(1.0, depth_mean)),
        max(0.0, min(1.0, depth_std)),
        max(0.0, min(1.0, frac_near_zero)),
        max(0.0, min(1.0, frac_near_one)),
        max(0.0, min(1.0, flat_depth_ratio)),
        max(0.0, min(1.0, edge_density)),
        max(0.0, min(2.0, region_aspect_norm)),
        1.0 if reverse_z else 0.0,
    ]
