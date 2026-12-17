"""Train & export compact M4 Auto-VR ONNX classifiers into models/*.onnx.

Models trained & verified:
  1. models/bone_slot_classifier.onnx    [N, 48] -> logits [N, 28]
  2. models/camera_candidate_scorer.onnx [N, 8]  -> score  [N, 1] in [0, 1]
  3. models/hud_plane_classifier.onnx    [N, 8]  -> logits [N, 4]

Also optionally ingests anonymized verified telemetry tuples from
%LOCALAPPDATA%/VRInject/telemetry/auto_vr_tuples.jsonl (or --telemetry-jsonl).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import random
import time
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np
import onnx
import onnxruntime as ort
import torch
import torch.nn as nn
from torch.utils.data import DataLoader, TensorDataset

from feature_schema import (
    CAMERA_FEATURE_DIM,
    CANONICAL_JOINT_CLASSES,
    HUD_CLASSES,
    HUD_FEATURE_DIM,
    JOINT_FEATURE_DIM,
    SLOT_TO_CLASS_ID,
    JointProbe,
    extract_camera_features,
    extract_hud_features,
    extract_joint_features,
)

# Map Profile v2 jointMap keys -> CanonicalJointSlot class names
PROFILE_SLOT_KEY_TO_ENUM: Dict[str, str] = {
    "head": "HEAD",
    "leftEye": "LEFT_EYE",
    "rightEye": "RIGHT_EYE",
    "neck": "NECK",
    "spine0": "SPINE_0",
    "spine1": "SPINE_1",
    "spine2": "SPINE_2",
    "hip": "HIP",
    "leftClavicle": "L_CLAVICLE",
    "rightClavicle": "R_CLAVICLE",
    "leftUpperArm": "L_UPPER_ARM",
    "rightUpperArm": "R_UPPER_ARM",
    "leftForearm": "L_FOREARM",
    "rightForearm": "R_FOREARM",
    "leftForearmTwist": "L_FOREARM_TWIST",
    "rightForearmTwist": "R_FOREARM_TWIST",
    "leftHand": "L_HAND",
    "rightHand": "R_HAND",
    "leftIndex1": "L_INDEX_1",
    "leftMiddle1": "L_MIDDLE_1",
    "leftPinky1": "L_PINKY_1",
    "rightIndex1": "R_INDEX_1",
    "rightMiddle1": "R_MIDDLE_1",
    "rightPinky1": "R_PINKY_1",
    "rightWeapon": "R_WEAPON",
    "leftWeapon": "L_WEAPON",
    "scabbard": "SCABBARD",
}


class BoneSlotMLP(nn.Module):
    def __init__(self, in_dim: int = JOINT_FEATURE_DIM, num_classes: int = len(CANONICAL_JOINT_CLASSES)) -> None:
        super().__init__()
        self.net = nn.Sequential(
            nn.Linear(in_dim, 96),
            nn.ReLU(),
            nn.Linear(96, 64),
            nn.ReLU(),
            nn.Linear(64, num_classes),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.net(x)


class CameraScorerMLP(nn.Module):
    def __init__(self, in_dim: int = CAMERA_FEATURE_DIM) -> None:
        super().__init__()
        self.net = nn.Sequential(
            nn.Linear(in_dim, 32),
            nn.ReLU(),
            nn.Linear(32, 16),
            nn.ReLU(),
            nn.Linear(16, 1),
            nn.Sigmoid(),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.net(x)


class HudPlaneMLP(nn.Module):
    def __init__(self, in_dim: int = HUD_FEATURE_DIM, num_classes: int = len(HUD_CLASSES)) -> None:
        super().__init__()
        self.net = nn.Sequential(
            nn.Linear(in_dim, 32),
            nn.ReLU(),
            nn.Linear(32, 16),
            nn.ReLU(),
            nn.Linear(16, num_classes),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.net(x)


def _skeleton_templates() -> List[Dict[str, List[str]]]:
    """Cross-engine naming conventions distilled from 23 reverse-engineered VR mods."""
    return [
        # 1. RE Engine (Onimusha, RE2/3/7/8, DMC5, MH)
        {
            "HIP": ["Hip", "Pelvis_Root"],
            "SPINE_0": ["Spine_0", "Waist", "Spine01"],
            "SPINE_1": ["Spine_1", "Chest", "Spine02"],
            "SPINE_2": ["Spine_2", "UpperChest"],
            "NECK": ["Neck_0", "Neck", "Neck_01"],
            "HEAD": ["Head", "Head_01"],
            "LEFT_EYE": ["L_Eye", "Eye_L", "LeftEye"],
            "RIGHT_EYE": ["R_Eye", "Eye_R", "RightEye"],
            "L_CLAVICLE": ["L_Shoulder", "L_Clavicle", "L_Collar"],
            "R_CLAVICLE": ["R_Shoulder", "R_Clavicle", "R_Collar"],
            "L_UPPER_ARM": ["L_UpperArm", "L_Arm_Upper"],
            "R_UPPER_ARM": ["R_UpperArm", "R_Arm_Upper"],
            "L_FOREARM": ["L_Forearm", "L_LowerArm", "L_Elbow"],
            "R_FOREARM": ["R_Forearm", "R_LowerArm", "R_Elbow"],
            "L_FOREARM_TWIST": ["L_Forearm_Twist", "L_LowerArm_Twist", "L_Wrist_Roll"],
            "R_FOREARM_TWIST": ["R_Forearm_Twist", "R_LowerArm_Twist", "R_Wrist_Roll"],
            "L_HAND": ["L_Hand", "L_Wrist", "L_Palm"],
            "R_HAND": ["R_Hand", "R_Wrist", "R_Palm"],
            "L_INDEX_1": ["L_Index1", "L_Index_01", "L_IndexProximal"],
            "L_MIDDLE_1": ["L_Middle1", "L_Middle_01"],
            "L_PINKY_1": ["L_Pinky1", "L_Little1", "L_Pinky_01"],
            "R_INDEX_1": ["R_Index1", "R_Index_01", "R_IndexProximal"],
            "R_MIDDLE_1": ["R_Middle1", "R_Middle_01"],
            "R_PINKY_1": ["R_Pinky1", "R_Little1", "R_Pinky_01"],
            "R_WEAPON": ["R_Wep", "R_Weapon", "R_Katana", "R_Sword"],
            "L_WEAPON": ["L_Wep", "L_Weapon", "L_Gun"],
            "SCABBARD": ["scabbard_root", "saya", "L_Sheath", "Saya_Hip"],
            "NONE": [
                "Hair_Front", "Hair_Back", "Cape_Back", "Cloth_Skirt_01", "L_Thumb1", "R_Thumb2",
                "L_Index2", "L_Index3", "R_Index2", "R_Index3", "L_Ring1", "R_Ring2",
                "L_Thigh", "R_Thigh", "L_Calf", "R_Calf", "L_Foot", "R_Foot",
                "L_Hand_End", "R_Hand_IK", "R_Eye_Lid", "Jaw", "Bip01_Aux", "Root", "Dummy_Ctrl"
            ],
        },
        # 2. Unreal Engine 4/5 Mannequin & REDengine 4
        {
            "HIP": ["pelvis", "Hips", "Pelvis"],
            "SPINE_0": ["spine_01", "Spine_01"],
            "SPINE_1": ["spine_02", "Spine_02"],
            "SPINE_2": ["spine_03", "chest", "Spine_03"],
            "NECK": ["neck_01", "Neck"],
            "HEAD": ["head", "Head", "cranium"],
            "LEFT_EYE": ["eye_l", "LeftEyeball"],
            "RIGHT_EYE": ["eye_r", "RightEyeball"],
            "L_CLAVICLE": ["clavicle_l", "LeftCollar", "l_clavicle"],
            "R_CLAVICLE": ["clavicle_r", "RightCollar", "r_clavicle"],
            "L_UPPER_ARM": ["upperarm_l", "LeftUpperArm", "l_upperarm"],
            "R_UPPER_ARM": ["upperarm_r", "RightUpperArm", "r_upperarm"],
            "L_FOREARM": ["lowerarm_l", "LeftForeArm", "forearm_l"],
            "R_FOREARM": ["lowerarm_r", "RightForeArm", "forearm_r"],
            "L_FOREARM_TWIST": ["lowerarm_twist_01_l", "forearm_twist_l"],
            "R_FOREARM_TWIST": ["lowerarm_twist_01_r", "forearm_twist_r"],
            "L_HAND": ["hand_l", "LeftHand", "l_hand"],
            "R_HAND": ["hand_r", "RightHand", "r_hand"],
            "L_INDEX_1": ["index_01_l", "LeftHandIndex1"],
            "L_MIDDLE_1": ["middle_01_l", "LeftHandMiddle1"],
            "L_PINKY_1": ["pinky_01_l", "LeftHandPinky1", "little_01_l"],
            "R_INDEX_1": ["index_01_r", "RightHandIndex1"],
            "R_MIDDLE_1": ["middle_01_r", "RightHandMiddle1"],
            "R_PINKY_1": ["pinky_01_r", "RightHandPinky1", "little_01_r"],
            "R_WEAPON": ["weapon_r", "RightWeapon", "gun_r", "sword_r"],
            "L_WEAPON": ["weapon_l", "LeftWeapon", "gun_l"],
            "SCABBARD": ["sheath_l", "holster_hip", "scabbard_01"],
            "NONE": [
                "thigh_l", "calf_l", "foot_l", "thigh_r", "calf_r", "foot_r",
                "thumb_01_l", "thumb_02_r", "index_02_l", "index_03_r", "ring_01_l", "ring_02_r",
                "ik_hand_r", "ik_foot_l", "cloak_sim_01", "ponytail_01", "upperarm_twist_01_l",
                "clavicle_pec_l", "index_metacarpal_l", "jaw_ctrl", "eyelid_upper_r", "shield_back"
            ],
        },
        # 3. Unity / Mixamo / VRM Humanoid
        {
            "HIP": ["mixamorig:Hips", "J_Bip_C_Hips", "Hips"],
            "SPINE_0": ["mixamorig:Spine", "J_Bip_C_Spine"],
            "SPINE_1": ["mixamorig:Spine1", "J_Bip_C_Chest"],
            "SPINE_2": ["mixamorig:Spine2", "J_Bip_C_UpperChest"],
            "NECK": ["mixamorig:Neck", "J_Bip_C_Neck"],
            "HEAD": ["mixamorig:Head", "J_Bip_C_Head"],
            "LEFT_EYE": ["J_Adj_L_Eye", "LeftEye"],
            "RIGHT_EYE": ["J_Adj_R_Eye", "RightEye"],
            "L_CLAVICLE": ["mixamorig:LeftShoulder", "J_Bip_L_Shoulder"],
            "R_CLAVICLE": ["mixamorig:RightShoulder", "J_Bip_R_Shoulder"],
            "L_UPPER_ARM": ["mixamorig:LeftArm", "J_Bip_L_UpperArm", "LeftUpperArm"],
            "R_UPPER_ARM": ["mixamorig:RightArm", "J_Bip_R_UpperArm", "RightUpperArm"],
            "L_FOREARM": ["mixamorig:LeftForeArm", "J_Bip_L_LowerArm"],
            "R_FOREARM": ["mixamorig:RightForeArm", "J_Bip_R_LowerArm"],
            "L_FOREARM_TWIST": ["LeftForeArm_Twist", "L_LowerArm_Sup"],
            "R_FOREARM_TWIST": ["RightForeArm_Twist", "R_LowerArm_Pron"],
            "L_HAND": ["mixamorig:LeftHand", "J_Bip_L_Hand"],
            "R_HAND": ["mixamorig:RightHand", "J_Bip_R_Hand"],
            "L_INDEX_1": ["mixamorig:LeftHandIndex1", "J_Bip_L_Index1"],
            "L_MIDDLE_1": ["mixamorig:LeftHandMiddle1", "J_Bip_L_Middle1"],
            "L_PINKY_1": ["mixamorig:LeftHandPinky1", "J_Bip_L_Little1"],
            "R_INDEX_1": ["mixamorig:RightHandIndex1", "J_Bip_R_Index1"],
            "R_MIDDLE_1": ["mixamorig:RightHandMiddle1", "J_Bip_R_Middle1"],
            "R_PINKY_1": ["mixamorig:RightHandPinky1", "J_Bip_R_Little1"],
            "R_WEAPON": ["RightHand_Weapon", "RightBladeSocket"],
            "L_WEAPON": ["LeftHand_Weapon", "LeftRifleSocket"],
            "SCABBARD": ["Katana_Scabbard", "Hip_Holster"],
            "NONE": [
                "mixamorig:LeftUpLeg", "mixamorig:RightLeg", "mixamorig:LeftFoot",
                "J_Bip_L_Thumb1", "J_Bip_R_Thumb2", "J_Bip_L_Index2", "J_Bip_R_Little2",
                "J_Bip_L_Little3", "J_Sec_Hair1_01", "mixamorig:HeadTop_End", "Bow_String_Ctrl"
            ],
        },
    ]


_SLOT_APPROX_POS: Dict[str, Tuple[float, float, float, int]] = {
    "HIP": (0.0, 0.92, 0.0, -1),
    "SPINE_0": (0.0, 1.05, 0.0, 0),
    "SPINE_1": (0.0, 1.22, 0.0, 1),
    "SPINE_2": (0.0, 1.38, 0.0, 2),
    "NECK": (0.0, 1.48, 0.0, 3),
    "HEAD": (0.0, 1.62, 0.0, 4),
    "LEFT_EYE": (-0.032, 1.66, -0.08, 5),
    "RIGHT_EYE": (0.032, 1.66, -0.08, 5),
    "L_CLAVICLE": (-0.09, 1.41, 0.0, 3),
    "R_CLAVICLE": (0.09, 1.41, 0.0, 3),
    "L_UPPER_ARM": (-0.20, 1.40, 0.0, 8),
    "R_UPPER_ARM": (0.20, 1.40, 0.0, 9),
    "L_FOREARM": (-0.20, 1.12, 0.0, 10),
    "R_FOREARM": (0.20, 1.12, 0.0, 11),
    "L_FOREARM_TWIST": (-0.20, 1.12, -0.13, 12),
    "R_FOREARM_TWIST": (0.20, 1.12, -0.13, 13),
    "L_HAND": (-0.20, 1.12, -0.26, 12),
    "R_HAND": (0.20, 1.12, -0.26, 13),
    "L_INDEX_1": (-0.20, 1.12, -0.31, 16),
    "L_MIDDLE_1": (-0.20, 1.12, -0.31, 16),
    "L_PINKY_1": (-0.20, 1.12, -0.31, 16),
    "R_INDEX_1": (0.20, 1.12, -0.31, 17),
    "R_MIDDLE_1": (0.20, 1.12, -0.31, 17),
    "R_PINKY_1": (0.20, 1.12, -0.31, 17),
    "R_WEAPON": (0.20, 1.12, -0.33, 17),
    "L_WEAPON": (-0.20, 1.12, -0.33, 16),
    "SCABBARD": (-0.22, 0.90, 0.04, 0),
    "NONE": (0.0, 0.80, 0.10, 0),
}


def build_bone_dataset(
    telemetry_path: Optional[Path],
    seed: int = 42,
    samples_per_template: int = 180,
) -> Tuple[np.ndarray, np.ndarray, int]:
    rng = random.Random(seed)
    templates = _skeleton_templates()
    features: List[List[float]] = []
    labels: List[int] = []
    telemetry_count = 0

    for _ in range(samples_per_template):
        for tmpl in templates:
            probes: List[JointProbe] = []
            probe_labels: List[int] = []
            ordered_slots = [s for s in CANONICAL_JOINT_CLASSES if s != "NONE"]
            slot_to_probe_idx: Dict[str, int] = {}

            for slot_name in ordered_slots:
                candidates = tmpl.get(slot_name, [])
                if not candidates:
                    continue
                chosen = rng.choice(candidates)
                if rng.random() < 0.20 and ":" not in chosen:
                    chosen = rng.choice(["Bip01_", "ValveBiped_", "Char_"]) + chosen
                wx, wy, wz, _ = _SLOT_APPROX_POS[slot_name]
                scale = rng.uniform(0.88, 1.14)
                has_pos = rng.random() > 0.12
                slot_to_probe_idx[slot_name] = len(probes)
                probes.append(
                    JointProbe(
                        name=chosen,
                        parent_index=-1,
                        wx=wx * scale + rng.uniform(-0.02, 0.02),
                        wy=wy * scale + rng.uniform(-0.03, 0.03),
                        wz=wz * scale + rng.uniform(-0.02, 0.02),
                        has_world_pos=has_pos,
                    )
                )
                probe_labels.append(SLOT_TO_CLASS_ID[slot_name])

            # Wire parent indices realistically
            parent_links = {
                "SPINE_0": "HIP", "SPINE_1": "SPINE_0", "SPINE_2": "SPINE_1",
                "NECK": "SPINE_2", "HEAD": "NECK", "LEFT_EYE": "HEAD", "RIGHT_EYE": "HEAD",
                "L_CLAVICLE": "SPINE_2", "R_CLAVICLE": "SPINE_2",
                "L_UPPER_ARM": "L_CLAVICLE", "R_UPPER_ARM": "R_CLAVICLE",
                "L_FOREARM": "L_UPPER_ARM", "R_FOREARM": "R_UPPER_ARM",
                "L_FOREARM_TWIST": "L_FOREARM", "R_FOREARM_TWIST": "R_FOREARM",
                "L_HAND": "L_FOREARM", "R_HAND": "R_FOREARM",
                "L_INDEX_1": "L_HAND", "L_MIDDLE_1": "L_HAND", "L_PINKY_1": "L_HAND",
                "R_INDEX_1": "R_HAND", "R_MIDDLE_1": "R_HAND", "R_PINKY_1": "R_HAND",
                "R_WEAPON": "R_HAND", "L_WEAPON": "L_HAND", "SCABBARD": "HIP",
            }
            for sname, pname in parent_links.items():
                if sname in slot_to_probe_idx and pname in slot_to_probe_idx:
                    probes[slot_to_probe_idx[sname]].parent_index = slot_to_probe_idx[pname]

            # Add decoy NONE joints so NONE class is well calibrated
            none_pool = tmpl["NONE"]
            for dec in rng.sample(none_pool, k=min(len(none_pool), 12)):
                p_idx = slot_to_probe_idx.get("HIP", 0)
                if "Hair" in dec or "Jaw" in dec or "Lid" in dec:
                    p_idx = slot_to_probe_idx.get("HEAD", 0)
                elif "Index" in dec or "Thumb" in dec or "Ring" in dec or "Little" in dec:
                    p_idx = slot_to_probe_idx.get("R_HAND" if ("R_" in dec or "_r" in dec.lower() or "Right" in dec) else "L_HAND", 0)
                probes.append(
                    JointProbe(
                        name=dec,
                        parent_index=p_idx,
                        wx=rng.uniform(-0.35, 0.35),
                        wy=rng.uniform(0.10, 1.75),
                        wz=rng.uniform(-0.35, 0.35),
                        has_world_pos=rng.random() > 0.15,
                    )
                )
                probe_labels.append(0)

            for i in range(len(probes)):
                features.append(extract_joint_features(probes, i))
                labels.append(probe_labels[i])

    # Ingest real anonymized verified telemetry tuples if present
    if telemetry_path and telemetry_path.exists():
        for raw_line in telemetry_path.read_text(encoding="utf-8", errors="ignore").splitlines():
            raw_line = raw_line.strip()
            if not raw_line:
                continue
            try:
                rec = json.loads(raw_line)
            except json.JSONDecodeError:
                continue
            if int(rec.get("verifiedTier", 3)) > 1:
                continue
            raw_joints = rec.get("joints", [])
            slot_map = rec.get("slotMap", {})
            if not isinstance(raw_joints, list) or not isinstance(slot_map, dict):
                continue
            probes = [
                JointProbe(
                    name=str(j.get("name", "")),
                    parent_index=int(j.get("parentIndex", -1)),
                    wx=float(j.get("wx", 0.0)),
                    wy=float(j.get("wy", 0.0)),
                    wz=float(j.get("wz", 0.0)),
                    has_world_pos=bool(j.get("hasWorldPos", False)),
                )
                for j in raw_joints
            ]
            name_to_class: Dict[str, int] = {}
            for prof_key, enum_name in PROFILE_SLOT_KEY_TO_ENUM.items():
                jname = slot_map.get(prof_key)
                if isinstance(jname, str) and enum_name in SLOT_TO_CLASS_ID:
                    name_to_class[jname] = SLOT_TO_CLASS_ID[enum_name]
            for idx, jp in enumerate(probes):
                cls_id = name_to_class.get(jp.name, 0)
                features.append(extract_joint_features(probes, idx))
                labels.append(cls_id)
                telemetry_count += 1

    return np.asarray(features, dtype=np.float32), np.asarray(labels, dtype=np.int64), telemetry_count


def _oracle_camera_score(
    aspect: float, fov: float, reverse_z: bool, left_handed: bool, orthonormal: bool, draw_calls: int, motion: float
) -> float:
    if not orthonormal or aspect < 1.08 or aspect > 3.60 or fov < 20.0 or fov > 140.0:
        return 0.02
    score = 0.25
    score += max(0.0, 0.25 - abs(aspect - 1.7778) * 0.20)
    score += 0.20 if (40.0 <= fov <= 105.0) else 0.05
    dc_norm = min(1.0, max(0.0, draw_calls / 300.0))
    score += 0.25 * dc_norm
    if reverse_z:
        score += 0.05
    if motion > 0.02:
        score = min(1.0, score + 0.03)
    return max(0.0, min(1.0, score))


def build_camera_dataset(n: int = 8000, seed: int = 42) -> Tuple[np.ndarray, np.ndarray]:
    rng = random.Random(seed)
    x_list: List[List[float]] = []
    y_list: List[float] = []
    for i in range(n):
        kind = i % 5
        if kind in (0, 1):  # Main gameplay camera (16:9 / 21:9, rich draws)
            aspect = rng.choice([1.7778, 1.6, 2.3889, 1.3333]) + rng.uniform(-0.04, 0.04)
            fov = rng.uniform(48.0, 96.0)
            ortho = True
            dc = rng.randint(140, 1200)
            motion = rng.uniform(0.02, 0.9)
            rev_z = rng.random() > 0.25
        elif kind == 2:  # Shadow / reflection cubemap (aspect ~1.0)
            aspect = rng.uniform(0.95, 1.04)
            fov = rng.uniform(85.0, 95.0)
            ortho = True
            dc = rng.randint(150, 900)
            motion = rng.uniform(0.0, 0.8)
            rev_z = True
        elif kind == 3:  # Bad / non-orthonormal / ortho UI matrix
            aspect = rng.uniform(0.5, 4.2)
            fov = rng.choice([rng.uniform(5.0, 18.0), rng.uniform(142.0, 175.0), rng.uniform(55.0, 75.0)])
            ortho = rng.random() > 0.75
            dc = rng.randint(1, 300)
            motion = rng.uniform(0.0, 0.1)
            rev_z = rng.random() > 0.5
        else:  # Low draw-call UI / post-process pass
            aspect = rng.uniform(1.65, 1.85)
            fov = rng.uniform(55.0, 75.0)
            ortho = True
            dc = rng.randint(1, 24)
            motion = rng.uniform(0.0, 0.01)
            rev_z = rng.random() > 0.5

        lh = rng.random() > 0.65
        x_list.append(extract_camera_features(aspect, fov, rev_z, lh, ortho, dc, motion))
        y_list.append(_oracle_camera_score(aspect, fov, rev_z, lh, ortho, dc, motion))
    return np.asarray(x_list, dtype=np.float32), np.asarray(y_list, dtype=np.float32).reshape(-1, 1)


def build_hud_dataset(n: int = 6000, seed: int = 42) -> Tuple[np.ndarray, np.ndarray]:
    rng = random.Random(seed)
    x_list: List[List[float]] = []
    y_list: List[int] = []
    for i in range(n):
        cls = i % 4
        rev_z = rng.random() > 0.35
        if cls == 0:  # WORLD_3D
            mean = rng.uniform(0.18, 0.85)
            std = rng.uniform(0.08, 0.32)
            nz = rng.uniform(0.0, 0.08)
            no = rng.uniform(0.0, 0.12)
            flat = rng.uniform(0.02, 0.25)
            edge = rng.uniform(0.05, 0.45)
            aspect = rng.uniform(0.4, 1.6)
        elif cls == 1:  # HUD_NEAR_PLANE (Reverse-Z: ~1.0, Standard-Z: ~0.0)
            mean = rng.uniform(0.95, 1.0) if rev_z else rng.uniform(0.0, 0.05)
            std = rng.uniform(0.0, 0.025)
            nz = rng.uniform(0.0, 0.03) if rev_z else rng.uniform(0.82, 1.0)
            no = rng.uniform(0.82, 1.0) if rev_z else rng.uniform(0.0, 0.03)
            flat = rng.uniform(0.80, 1.0)
            edge = rng.uniform(0.25, 0.85)
            aspect = rng.uniform(0.5, 1.8)
        elif cls == 2:  # HUD_FAR_PLANE (Reverse-Z: ~0.0, Standard-Z: ~1.0)
            mean = rng.uniform(0.0, 0.05) if rev_z else rng.uniform(0.95, 1.0)
            std = rng.uniform(0.0, 0.025)
            nz = rng.uniform(0.82, 1.0) if rev_z else rng.uniform(0.0, 0.03)
            no = rng.uniform(0.0, 0.03) if rev_z else rng.uniform(0.82, 1.0)
            flat = rng.uniform(0.80, 1.0)
            edge = rng.uniform(0.20, 0.75)
            aspect = rng.uniform(0.6, 1.8)
        else:  # FULLSCREEN_OVERLAY
            mean = rng.uniform(0.985, 1.0) if rng.random() > 0.5 else rng.uniform(0.0, 0.015)
            std = rng.uniform(0.0, 0.005)
            nz = 0.99 if mean < 0.1 else 0.0
            no = 0.99 if mean > 0.9 else 0.0
            flat = rng.uniform(0.96, 1.0)
            edge = rng.uniform(0.0, 0.06)
            aspect = rng.uniform(1.6, 1.9)
        x_list.append(extract_hud_features(mean, std, nz, no, flat, edge, aspect, rev_z))
        y_list.append(cls)
    return np.asarray(x_list, dtype=np.float32), np.asarray(y_list, dtype=np.int64)


def _split_train_val(x: np.ndarray, y: np.ndarray, val_frac: float = 0.15, seed: int = 42):
    idx = np.arange(len(x))
    rng = np.random.default_rng(seed)
    rng.shuffle(idx)
    split = int(len(idx) * (1.0 - val_frac))
    tr, va = idx[:split], idx[split:]
    return x[tr], y[tr], x[va], y[va]


def _train_classifier(model: nn.Module, x_tr: np.ndarray, y_tr: np.ndarray, x_va: np.ndarray, y_va: np.ndarray, epochs: int, lr: float):
    opt = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=1e-4)
    loss_fn = nn.CrossEntropyLoss()
    ds = TensorDataset(torch.from_numpy(x_tr), torch.from_numpy(y_tr))
    dl = DataLoader(ds, batch_size=128, shuffle=True)
    model.train()
    for _ in range(epochs):
        for bx, by in dl:
            opt.zero_grad()
            loss = loss_fn(model(bx), by)
            loss.backward()
            opt.step()
    model.eval()
    with torch.no_grad():
        preds = model(torch.from_numpy(x_va)).argmax(dim=-1).numpy()
    acc = float((preds == y_va).mean())
    return acc


def _train_regressor(model: nn.Module, x_tr: np.ndarray, y_tr: np.ndarray, x_va: np.ndarray, y_va: np.ndarray, epochs: int, lr: float):
    opt = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=1e-4)
    loss_fn = nn.MSELoss()
    ds = TensorDataset(torch.from_numpy(x_tr), torch.from_numpy(y_tr))
    dl = DataLoader(ds, batch_size=128, shuffle=True)
    model.train()
    for _ in range(epochs):
        for bx, by in dl:
            opt.zero_grad()
            loss = loss_fn(model(bx), by)
            loss.backward()
            opt.step()
    model.eval()
    with torch.no_grad():
        preds = model(torch.from_numpy(x_va)).numpy()
    mae = float(np.abs(preds - y_va).mean())
    return mae


def _export_and_verify_onnx(
    model: nn.Module,
    dummy_input: torch.Tensor,
    out_path: Path,
    input_name: str,
    output_name: str,
) -> Dict[str, object]:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    torch.onnx.export(
        model,
        dummy_input,
        str(out_path),
        input_names=[input_name],
        output_names=[output_name],
        dynamic_axes={input_name: {0: "batch"}, output_name: {0: "batch"}},
        opset_version=13,
        do_constant_folding=True,
        dynamo=False,
    )
    onnx_model = onnx.load(str(out_path))
    onnx.checker.check_model(onnx_model)

    sess = ort.InferenceSession(str(out_path), providers=["CPUExecutionProvider"])
    np_in = dummy_input.numpy()
    t0 = time.perf_counter()
    for _ in range(200):
        ort_out = sess.run([output_name], {input_name: np_in})[0]
    elapsed_ms = (time.perf_counter() - t0) * 1000.0 / 200.0

    with torch.no_grad():
        pt_out = model(dummy_input).numpy()
    max_diff = float(np.max(np.abs(pt_out - ort_out)))
    if max_diff > 1e-4:
        raise RuntimeError(f"ONNX parity check failed for {out_path.name}: max_diff={max_diff}")

    sha256 = hashlib.sha256(out_path.read_bytes()).hexdigest().upper()
    return {
        "file": out_path.name,
        "bytes": out_path.stat().st_size,
        "sha256": sha256,
        "avgLatencyMs": round(elapsed_ms, 4),
        "maxParityDiff": round(max_diff, 8),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Train compact Stereix M4 ONNX classifiers")
    parser.add_argument("--models-dir", type=Path, default=Path(__file__).resolve().parents[2] / "models")
    parser.add_argument("--telemetry-jsonl", type=Path, default=None)
    parser.add_argument("--epochs", type=int, default=28)
    args = parser.parse_args()

    default_telemetry = None
    if args.telemetry_jsonl is not None:
        default_telemetry = args.telemetry_jsonl
    elif os.environ.get("LOCALAPPDATA"):
        default_telemetry = Path(os.environ["LOCALAPPDATA"]) / "VRInject" / "telemetry" / "auto_vr_tuples.jsonl"

    torch.manual_seed(42)
    np.random.seed(42)

    print("[1/3] Training bone_slot_classifier.onnx ...")
    bx, by, tel_n = build_bone_dataset(default_telemetry)
    bx_tr, by_tr, bx_va, by_va = _split_train_val(bx, by)
    bone_model = BoneSlotMLP()
    bone_acc = _train_classifier(bone_model, bx_tr, by_tr, bx_va, by_va, epochs=args.epochs, lr=3e-3)
    bone_info = _export_and_verify_onnx(
        bone_model, torch.randn(1, JOINT_FEATURE_DIM), args.models_dir / "bone_slot_classifier.onnx", "features", "logits"
    )
    bone_info["valAccuracy"] = round(bone_acc, 4)
    bone_info["telemetrySamples"] = tel_n
    print(f"  -> val_acc={bone_acc:.4f}, size={bone_info['bytes']}B, latency={bone_info['avgLatencyMs']}ms")

    print("[2/3] Training camera_candidate_scorer.onnx ...")
    cx, cy = build_camera_dataset()
    cx_tr, cy_tr, cx_va, cy_va = _split_train_val(cx, cy)
    cam_model = CameraScorerMLP()
    cam_mae = _train_regressor(cam_model, cx_tr, cy_tr, cx_va, cy_va, epochs=args.epochs, lr=3e-3)
    cam_info = _export_and_verify_onnx(
        cam_model, torch.randn(1, CAMERA_FEATURE_DIM), args.models_dir / "camera_candidate_scorer.onnx", "features", "score"
    )
    cam_info["valMae"] = round(cam_mae, 4)
    print(f"  -> val_mae={cam_mae:.4f}, size={cam_info['bytes']}B, latency={cam_info['avgLatencyMs']}ms")

    print("[3/3] Training hud_plane_classifier.onnx ...")
    hx, hy = build_hud_dataset()
    hx_tr, hy_tr, hx_va, hy_va = _split_train_val(hx, hy)
    hud_model = HudPlaneMLP()
    hud_acc = _train_classifier(hud_model, hx_tr, hy_tr, hx_va, hy_va, epochs=args.epochs, lr=3e-3)
    hud_info = _export_and_verify_onnx(
        hud_model, torch.randn(1, HUD_FEATURE_DIM), args.models_dir / "hud_plane_classifier.onnx", "features", "logits"
    )
    hud_info["valAccuracy"] = round(hud_acc, 4)
    print(f"  -> val_acc={hud_acc:.4f}, size={hud_info['bytes']}B, latency={hud_info['avgLatencyMs']}ms")

    manifest = {
        "schemaVersion": 1,
        "milestone": "M4",
        "models": {
            "boneSlotClassifier": bone_info,
            "cameraCandidateScorer": cam_info,
            "hudPlaneClassifier": hud_info,
        },
    }
    manifest_path = args.models_dir / "auto_vr_onnx_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"[DONE] Wrote manifest: {manifest_path}")


if __name__ == "__main__":
    main()
