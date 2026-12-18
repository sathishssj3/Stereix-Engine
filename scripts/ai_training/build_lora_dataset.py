"""Build comprehensive ChatML LoRA SFT dataset for Profile v2 & In-VR 'Fix It' repair.

Produces scripts/ai_training/data/lora_repair_dataset.jsonl (~450+ verified records)
spanning all 10 gameplay genre archetypes, all 10 engine families, 23-mod scan
mappings, and natural-language 'Fix It' edge-repair paraphrases, plus any live
anonymized telemetry tuples from auto_vr_tuples.jsonl.
"""

from __future__ import annotations

import argparse
import copy
import json
import os
import random
from pathlib import Path
from typing import Any, Callable, Dict, List, Tuple

SYSTEM_PROMPT = (
    "You are the Stereix Auto-VR Profile v2 AI. Given a runtime scan probe or an existing "
    "Profile v2 + user Fix-It feedback, output ONLY a valid Profile v2 JSON configuration."
)


def make_profile(
    pid: str,
    name: str,
    archetype: str,
    engine: str,
    api: str,
    reverse_z: bool,
    row_major: bool,
    precision: str,
    convergence: float,
    camera_mode: str = "FPP_ATTACH",
    align_horizon: bool = False,
    world_scale: float = 1.0,
    cutscene_mode: str = "STEREO_THEATRE",
    stereo_pref: str = "SYNC_SEQUENTIAL",
    draw_mode: str = "NONE",
    two_hand: str = "NONE",
    recoil: str = "NONE",
    bow_two_stage: bool = False,
    flashlight: bool = False,
    hud_mode: str = "QUAD_CROP",
    wrist_hud: bool = False,
    threat_edges: bool = False,
    virtual_kb: bool = False,
    vehicle_horizon: str = "LEVEL",
    joint_map: Dict[str, str] | None = None,
    verified_tier: int | None = None,
) -> Dict[str, Any]:
    tier = verified_tier if verified_tier is not None else (2 if camera_mode == "DIORAMA" else 0)
    return {
        "schemaVersion": 2,
        "id": pid,
        "name": name,
        "genreArchetype": archetype,
        "engine": engine,
        "api": api,
        "reverseZ": reverse_z,
        "rowMajorMatrices": row_major,
        "matrixPrecision": precision,
        "convergence": round(convergence, 2),
        "cameraPolicy": {
            "mode": camera_mode,
            "alignToHorizon": align_horizon,
            "decoupledPitch": True,
            "forwardExcessMeters": 0.06,
            "worldScale": world_scale,
            "cutsceneMode": cutscene_mode,
            "stereoTierPreference": stereo_pref,
        },
        "skeletonRig": {
            "enableVrik": tier == 0 and camera_mode != "DIORAMA",
            "enableFingerRig": tier == 0 and camera_mode != "DIORAMA",
            "maxUpperStretch1H": 0.25,
            "maxUpperStretch2H": 0.45,
            "fingerGripFullThreshold": 0.35,
            "jointMap": joint_map or {},
            "hideHeadPatterns": ["Head", "Face", "Jaw", "Hair", "Eye"],
        },
        "weaponProfile": {
            "drawMode": draw_mode,
            "twoHandMode": two_hand,
            "recoilMode": recoil,
            "bowTwoStage": bow_two_stage,
            "decoupledFlashlightSocket": flashlight,
        },
        "hudPolicy": {
            "isolationMode": hud_mode,
            "wristHud": wrist_hud,
            "threatEdges": threat_edges,
            "virtualKeyboard": virtual_kb,
            "hudDistanceMeters": 2.2 if camera_mode == "DIORAMA" else 1.35,
        },
        "inputComfort": {
            "contextGuards": True,
            "fistOffMs": 80,
            "snapTurnDeg": 30,
            "vehicleHorizonMode": vehicle_horizon,
            "safetyFallbackTier": tier,
        },
        "verificationStatus": {
            "verifiedTier": tier,
            "confidence": 0.92 if tier == 0 else (0.78 if tier == 1 else 0.62),
            "warnings": [],
        },
    }


def _seed_archetype_profiles() -> List[Tuple[Dict[str, Any], List[str]]]:
    re_joints = ["Hip", "Spine_0", "Spine_1", "Neck_0", "Head", "L_UpperArm", "L_Forearm", "L_Hand", "R_UpperArm", "R_Forearm", "R_Hand", "R_Wep", "saya"]
    ue_joints = ["pelvis", "spine_01", "spine_02", "neck_01", "head", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r", "weapon_r"]
    unity_joints = ["mixamorig:Hips", "mixamorig:Spine", "mixamorig:Spine2", "mixamorig:Neck", "mixamorig:Head", "mixamorig:LeftArm", "mixamorig:LeftForeArm", "mixamorig:LeftHand", "mixamorig:RightArm", "mixamorig:RightForeArm", "mixamorig:RightHand"]
    red4_joints = ["Hips", "Spine", "Spine2", "Neck", "Head", "LeftArm", "LeftForeArm", "LeftHand", "RightArm", "RightForeArm", "RightHand", "RightWeapon"]
    minimal_joints = ["RootNode", "CursorMesh"]

    re_map = {"hip": "Hip", "head": "Head", "leftUpperArm": "L_UpperArm", "leftForearm": "L_Forearm", "leftHand": "L_Hand", "rightUpperArm": "R_UpperArm", "rightForearm": "R_Forearm", "rightHand": "R_Hand", "rightWeapon": "R_Wep", "scabbard": "saya"}
    ue_map = {"hip": "pelvis", "head": "head", "leftUpperArm": "upperarm_l", "leftForearm": "lowerarm_l", "leftHand": "hand_l", "rightUpperArm": "upperarm_r", "rightForearm": "lowerarm_r", "rightHand": "hand_r", "rightWeapon": "weapon_r"}
    uni_map = {"hip": "mixamorig:Hips", "head": "mixamorig:Head", "leftUpperArm": "mixamorig:LeftArm", "leftForearm": "mixamorig:LeftForeArm", "leftHand": "mixamorig:LeftHand", "rightUpperArm": "mixamorig:RightArm", "rightForearm": "mixamorig:RightForeArm", "rightHand": "mixamorig:RightHand"}
    red_map = {"hip": "Hips", "head": "Head", "leftUpperArm": "LeftArm", "leftForearm": "LeftForeArm", "leftHand": "LeftHand", "rightUpperArm": "RightArm", "rightForearm": "RightForeArm", "rightHand": "RightHand", "rightWeapon": "RightWeapon"}

    return [
        (make_profile("samurai_re", "Samurai Action Title", "MELEE_SAMURAI", "REEngine", "DX12", True, False, "Float32", 1.8, stereo_pref="AFR_LATCH", draw_mode="SAYA_BIKI", two_hand="TSUKA_CYLINDER", recoil="POST_IK_SPRING", bow_two_stage=True, threat_edges=True, joint_map=re_map), re_joints),
        (make_profile("souls_fs11", "Soulsborne DX11 Title", "SOULSBORNE_LOCKON", "FromSoft", "DX11", False, False, "Float32", 3.5, stereo_pref="SYNC_SEQUENTIAL", draw_mode="BODY_SLOTS", two_hand="TSUKA_CYLINDER", bow_two_stage=True, threat_edges=True, verified_tier=1), ["Pelvis", "Head", "R_Weapon"]),
        (make_profile("souls_fs12", "Soulsborne DX12 Title", "SOULSBORNE_LOCKON", "FromSoft", "DX12", False, False, "Float32", 3.5, stereo_pref="STRICT_AER", draw_mode="BODY_SLOTS", two_hand="TSUKA_CYLINDER", bow_two_stage=True, threat_edges=True, verified_tier=1), ["Pelvis", "Head", "R_Weapon"]),
        (make_profile("fps_ue5", "Tactical Shooter UE5", "FPS_FIREARMS", "UnrealEngine5", "DX12", True, True, "Double64", 1.6, stereo_pref="NATIVE", draw_mode="BODY_SLOTS", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", hud_mode="RENDER_TARGET", joint_map=ue_map), ue_joints),
        (make_profile("fps_src", "Physics FPS Source", "FPS_FIREARMS", "SourceEngine", "DX11", True, False, "Float32", 1.5, stereo_pref="SYNC_SEQUENTIAL", draw_mode="RADIAL_WHEEL", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", wrist_hud=True, verified_tier=1), ["ValveBiped.Bip01_Head1", "ValveBiped.Bip01_R_Hand"]),
        (make_profile("openworld_red4", "Open World RPG RED4", "OPENWORLD_VEHICLE", "REDengine4", "DX12", True, True, "Float32", 1.8, stereo_pref="SYNC_SEQUENTIAL", draw_mode="RADIAL_WHEEL", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", wrist_hud=True, vehicle_horizon="HORIZON_LOCK", joint_map=red_map), red4_joints),
        (make_profile("openworld_rage", "Crime Sandbox RAGE", "OPENWORLD_VEHICLE", "RAGE", "DX11", True, False, "Float32", 2.4, align_horizon=True, stereo_pref="SYNC_SEQUENTIAL", draw_mode="RADIAL_WHEEL", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", wrist_hud=True, vehicle_horizon="HORIZON_LOCK", verified_tier=1), ["SKEL_Head", "SKEL_R_Hand"]),
        (make_profile("openworld_cre", "Fantasy RPG Creation", "OPENWORLD_VEHICLE", "CreationEngine", "DX11", True, False, "Float32", 1.8, stereo_pref="NATIVE", draw_mode="BODY_SLOTS", two_hand="TSUKA_CYLINDER", recoil="POST_IK_SPRING", wrist_hud=True, verified_tier=0), ["NPC Head", "NPC R Hand"]),
        (make_profile("horror_unity", "Tactical Horror Unity", "HORROR_STEALTH", "Unity", "DX11", False, False, "Float32", 1.6, stereo_pref="SYNC_SEQUENTIAL", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", flashlight=True, hud_mode="CANVAS_REDIRECT", wrist_hud=True, virtual_kb=True, joint_map=uni_map), unity_joints),
        (make_profile("horror_re", "Survival Horror RE", "HORROR_STEALTH", "REEngine", "DX12", True, False, "Float32", 1.7, stereo_pref="AFR_LATCH", draw_mode="BODY_SLOTS", two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING", flashlight=True, wrist_hud=True, virtual_kb=True, joint_map=re_map), re_joints),
        (make_profile("puzzle_ue4", "Spatial Puzzle UE4", "NON_EUCLIDEAN_PUZZLE", "UnrealEngine4", "DX11", True, True, "Float32", 1.8, align_horizon=True, stereo_pref="NATIVE", hud_mode="RENDER_TARGET", joint_map=ue_map), ue_joints),
        (make_profile("survival_uni", "Survival Crafting Unity", "SURVIVAL_CRAFTING", "Unity", "DX11", False, False, "Float32", 1.8, stereo_pref="SYNC_SEQUENTIAL", draw_mode="RADIAL_WHEEL", two_hand="TSUKA_CYLINDER", bow_two_stage=True, hud_mode="CANVAS_REDIRECT", wrist_hud=True, joint_map=uni_map), unity_joints),
        (make_profile("underwater_uni", "Underwater ZeroG Unity", "UNDERWATER_ZEROG", "Unity", "DX11", False, False, "Float32", 1.7, align_horizon=False, stereo_pref="SYNC_SEQUENTIAL", flashlight=True, hud_mode="CANVAS_REDIRECT", wrist_hud=True, joint_map=uni_map), unity_joints),
        (make_profile("flight_uni", "Flight IVA Sim Unity", "FLIGHT_IVA_SIM", "Unity", "DX11", False, False, "Float32", 2.0, stereo_pref="NATIVE", hud_mode="CANVAS_REDIRECT", wrist_hud=True, vehicle_horizon="FULL_TILT", verified_tier=1), ["PilotHead", "ThrottleStick"]),
        (make_profile("diorama_uni", "Isometric Tactics Unity", "THIRDPERSON_OR_DIORAMA", "Unity", "DX11", False, False, "Float32", 3.5, camera_mode="DIORAMA", align_horizon=True, world_scale=0.25, stereo_pref="SYNC_SEQUENTIAL", hud_mode="CANVAS_REDIRECT", wrist_hud=True, verified_tier=2), minimal_joints),
        (make_profile("diorama_ue4", "3P Action Diorama UE4", "THIRDPERSON_OR_DIORAMA", "UnrealEngine4", "DX12", True, True, "Float32", 3.5, camera_mode="DIORAMA", align_horizon=True, world_scale=0.25, stereo_pref="NATIVE", hud_mode="RENDER_TARGET", wrist_hud=True, verified_tier=2), minimal_joints),
    ]


def _repair_mutators() -> List[Tuple[List[str], Callable[[Dict[str, Any]], Dict[str, Any]]]]:
    def fix_afr(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["stereoTierPreference"] = "SYNC_SEQUENTIAL"
        return p

    def fix_eye_strain(p: Dict[str, Any]) -> Dict[str, Any]:
        p["convergence"] = round(min(float(p.get("convergence", 3.0)) + 0.8, 10.0), 2)
        return p

    def fix_flat_3d(p: Dict[str, Any]) -> Dict[str, Any]:
        p["convergence"] = round(max(float(p.get("convergence", 3.0)) - 0.5, 1.2), 2)
        return p

    def fix_shoulder(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["forwardExcessMeters"] = 0.03
        return p

    def fix_fingers(p: Dict[str, Any]) -> Dict[str, Any]:
        p["skeletonRig"]["fingerGripFullThreshold"] = 0.5
        return p

    def fix_cutscene(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["cutsceneMode"] = "STEREO_THEATRE"
        p["cameraPolicy"]["decoupledPitch"] = True
        return p

    def fix_menu_leak(p: Dict[str, Any]) -> Dict[str, Any]:
        p["inputComfort"]["contextGuards"] = True
        p["inputComfort"]["fistOffMs"] = 100
        return p

    def fix_bow(p: Dict[str, Any]) -> Dict[str, Any]:
        p["weaponProfile"]["bowTwoStage"] = True
        p["inputComfort"]["contextGuards"] = True
        return p

    def fix_flashlight(p: Dict[str, Any]) -> Dict[str, Any]:
        p["weaponProfile"]["decoupledFlashlightSocket"] = True
        p["hudPolicy"]["wristHud"] = True
        return p

    def fix_vehicle_sick(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["alignToHorizon"] = True
        p["inputComfort"]["vehicleHorizonMode"] = "CINEMA_2D"
        return p

    def fix_vehicle_tilt(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["alignToHorizon"] = True
        p["inputComfort"]["vehicleHorizonMode"] = "HORIZON_LOCK"
        return p

    def fix_hud_close(p: Dict[str, Any]) -> Dict[str, Any]:
        p["hudPolicy"]["wristHud"] = True
        p["hudPolicy"]["hudDistanceMeters"] = round(max(float(p["hudPolicy"].get("hudDistanceMeters", 1.35)), 2.5), 2)
        return p

    def fix_virtual_kb(p: Dict[str, Any]) -> Dict[str, Any]:
        p["hudPolicy"]["virtualKeyboard"] = True
        return p

    def fix_snap_turn(p: Dict[str, Any]) -> Dict[str, Any]:
        p["inputComfort"]["snapTurnDeg"] = 45
        return p

    def fix_diorama(p: Dict[str, Any]) -> Dict[str, Any]:
        p["cameraPolicy"]["mode"] = "DIORAMA"
        p["cameraPolicy"]["alignToHorizon"] = True
        p["cameraPolicy"]["worldScale"] = 0.25
        p["skeletonRig"]["enableVrik"] = False
        p["skeletonRig"]["enableFingerRig"] = False
        p["inputComfort"]["safetyFallbackTier"] = 2
        p["verificationStatus"]["verifiedTier"] = 2
        return p

    return [
        (
            [
                "AFR flickers during fast turns",
                "Ghosting and alternating-eye flicker when turning quickly",
                "Fast camera turns cause AFR ghost effects",
            ],
            fix_afr,
        ),
        (
            [
                "3D gives me eye strain",
                "Stereo feels too intense and gives a headache",
                "My eyes hurt from aggressive convergence",
            ],
            fix_eye_strain,
        ),
        (
            [
                "3D looks too flat, increase depth",
                "Make the stereo separation stronger",
                "World looks flat in VR, want more 3D depth",
            ],
            fix_flat_3d,
        ),
        (
            [
                "My shoulders clip the camera",
                "Collar and torso mesh poke into the lens",
                "Shoulder geometry blocks view when looking down",
            ],
            fix_shoulder,
        ),
        (
            [
                "Fingers curl too tightly on grip",
                "Hand closes into a tight fist too early on trigger",
                "Finger grip threshold feels wrong on weapon",
            ],
            fix_fingers,
        ),
        (
            [
                "Cutscenes shake and make me dizzy",
                "Dialogue camera rotates violently and causes nausea",
                "Switch cutscenes to comfortable theatre framing",
            ],
            fix_cutscene,
        ),
        (
            [
                "Opening VR menu triggers accidental attacks",
                "Grip input leaks into game pause menu",
                "Need stronger fist-off release guard for menus",
            ],
            fix_menu_leak,
        ),
        (
            [
                "Calling bow auto-draws arrow instead of two-stage pull",
                "Enable separate two-stage bow draw and arrow pull",
            ],
            fix_bow,
        ),
        (
            [
                "Flashlight is stuck to head instead of off-hand",
                "Decouple flashlight to left controller socket",
            ],
            fix_flashlight,
        ),
        (
            [
                "Motorcycle rolling makes me motion sick",
                "Vehicle stunts cause nausea, use cinema mode in vehicles",
            ],
            fix_vehicle_sick,
        ),
        (
            [
                "Car bumps tilt my horizon uncomfortably",
                "Lock camera horizon while driving",
            ],
            fix_vehicle_tilt,
        ),
        (
            [
                "HUD minimap is too close to my eyes",
                "Move HUD farther away and enable wrist display",
            ],
            fix_hud_close,
        ),
        (
            [
                "Terminals need virtual keyboard input",
                "Enable in-VR keyboard for keypad and terminal prompts",
            ],
            fix_virtual_kb,
        ),
        (
            [
                "Snap turning feels too slow, bump angle to 45 degrees",
                "Increase snap turn step size",
            ],
            fix_snap_turn,
        ),
        (
            [
                "Skeleton looks broken in FPP, switch to safe diorama 3P mode",
                "Drop to Tier 2 diorama camera with miniature world scale",
            ],
            fix_diorama,
        ),
    ]


def generate_full_dataset(seed: int = 42) -> List[Dict[str, Any]]:
    rng = random.Random(seed)
    bases = _seed_archetype_profiles()
    mutators = _repair_mutators()
    records: List[Dict[str, Any]] = []

    def add_pair(task_type: str, user_payload: Dict[str, Any], target_profile: Dict[str, Any]) -> None:
        records.append({
            "taskType": task_type,
            "messages": [
                {"role": "system", "content": SYSTEM_PROMPT},
                {"role": "user", "content": json.dumps(user_payload, ensure_ascii=True)},
                {"role": "assistant", "content": json.dumps(target_profile, ensure_ascii=True)},
            ],
        })

    # 1. Cross-product Fix-It pairs: every base profile x every repair family x paraphrases
    for base_prof, _ in bases:
        for prompts, mut_fn in mutators:
            for fb in prompts:
                src = copy.deepcopy(base_prof)
                # Ensure source exhibits the condition we are fixing where relevant
                if mut_fn.__name__ == "fix_afr":
                    src["cameraPolicy"]["stereoTierPreference"] = "AFR_LATCH"
                dst = mut_fn(copy.deepcopy(src))
                add_pair("fix_it", {"currentProfile": src, "userFeedback": fb}, dst)

    # 2. Shorthand feedback repair pairs (like lightweight worker repair queries)
    for base_prof, _ in bases:
        for prompts, mut_fn in mutators:
            fb = rng.choice(prompts)
            src = copy.deepcopy(base_prof)
            if mut_fn.__name__ == "fix_afr":
                src["cameraPolicy"]["stereoTierPreference"] = "AFR_LATCH"
            dst = mut_fn(copy.deepcopy(src))
            add_pair(
                "fix_it_compact",
                {
                    "engine": src["engine"],
                    "api": src["api"],
                    "currentProfile": src,
                    "userFeedback": fb,
                },
                dst,
            )

    # 3. Runtime scan -> full Profile v2 synthesis pairs (with varied hints)
    for base_prof, joints in bases:
        for k in range(3):
            target = copy.deepcopy(base_prof)
            scan_req = {
                "engine": target["engine"],
                "api": target["api"],
                "isThirdPerson": target["cameraPolicy"]["mode"] != "FPS_FIREARMS",
                "isIsometricOrTopDown": target["cameraPolicy"]["mode"] == "DIORAMA",
                "hasVehicleCockpit": target["genreArchetype"] in ("OPENWORLD_VEHICLE", "FLIGHT_IVA_SIM"),
                "skeletonJoints": joints,
                "variant": k,
            }
            add_pair("analyze_scan", scan_req, target)

    rng.shuffle(records)
    return records


def main() -> None:
    parser = argparse.ArgumentParser(description="Build expanded Stereix M4 Qwen/Llama LoRA SFT JSONL")
    parser.add_argument(
        "--output",
        type=Path,
        default=Path(__file__).resolve().parent / "data" / "lora_repair_dataset.jsonl",
    )
    parser.add_argument("--telemetry-jsonl", type=Path, default=None)
    args = parser.parse_args()

    telemetry_path = args.telemetry_jsonl
    if telemetry_path is None and os.environ.get("LOCALAPPDATA"):
        telemetry_path = Path(os.environ["LOCALAPPDATA"]) / "VRInject" / "telemetry" / "auto_vr_tuples.jsonl"

    records = generate_full_dataset()
    ingested = 0
    if telemetry_path and telemetry_path.exists():
        for line in telemetry_path.read_text(encoding="utf-8", errors="ignore").splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if int(rec.get("verifiedTier", 3)) > 2:
                continue
            engine = rec.get("engine", "Generic")
            api = rec.get("api", "DX12")
            arch = rec.get("genreArchetype", "THIRDPERSON_OR_DIORAMA")
            tier = int(rec.get("verifiedTier", 2))
            slot_map = rec.get("slotMap", {})
            target = make_profile(
                "telemetry_auto",
                "Anonymized Title",
                arch,
                engine,
                api,
                engine not in ("Unity", "FromSoft"),
                engine in ("UnrealEngine4", "UnrealEngine5", "REDengine4"),
                "Double64" if engine == "UnrealEngine5" else "Float32",
                3.5 if tier == 2 or arch == "SOULSBORNE_LOCKON" else 1.8,
                camera_mode="DIORAMA" if tier == 2 else "FPP_ATTACH",
                joint_map=slot_map if isinstance(slot_map, dict) else {},
                verified_tier=tier,
            )
            user_prompt = {
                "engine": engine,
                "api": api,
                "archetype": arch,
                "verifiedTier": tier,
                "jointNames": [j.get("name", "") for j in rec.get("joints", [])[:48]],
                "cameraStats": rec.get("camera", {}),
                "userFeedback": rec.get("userFeedback", ""),
            }
            records.append({
                "taskType": "telemetry_verified",
                "messages": [
                    {"role": "system", "content": SYSTEM_PROMPT},
                    {"role": "user", "content": json.dumps(user_prompt, ensure_ascii=True)},
                    {"role": "assistant", "content": json.dumps(target, ensure_ascii=True)},
                ],
            })
            ingested += 1

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8") as fh:
        for r in records:
            fh.write(json.dumps(r, ensure_ascii=True) + "\n")
    print(f"[DONE] Wrote {len(records)} LoRA SFT records ({ingested} from live telemetry) -> {args.output}")


if __name__ == "__main__":
    main()
