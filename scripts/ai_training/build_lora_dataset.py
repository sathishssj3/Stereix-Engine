"""Build ChatML LoRA SFT dataset for Profile v2 scan mapping & In-VR 'Fix It' edge repair.

Produces scripts/ai_training/data/lora_repair_dataset.jsonl combining:
  1. Distilled 23-mod / 10-genre archetype & edge-repair rules.
  2. Live anonymized telemetry tuples from auto_vr_tuples.jsonl (when present).
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
from typing import Any, Dict, List

SYSTEM_PROMPT = (
    "You are the Stereix Auto-VR Profile v2 AI. Given a runtime scan probe or an existing "
    "Profile v2 + user Fix-It feedback, output ONLY a valid Profile v2 JSON configuration."
)


def _base_profile(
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
) -> Dict[str, Any]:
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
        "convergence": convergence,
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
            "enableVrik": camera_mode != "DIORAMA",
            "enableFingerRig": camera_mode != "DIORAMA",
            "maxUpperStretch1H": 0.25,
            "maxUpperStretch2H": 0.45,
            "fingerGripFullThreshold": 0.35,
            "jointMap": {},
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
            "safetyFallbackTier": 2 if camera_mode == "DIORAMA" else 0,
        },
    }


def _seed_repair_scenarios() -> List[Dict[str, Any]]:
    samurai = _base_profile(
        "samurai_01", "Samurai Action Title", "MELEE_SAMURAI", "REEngine", "DX12",
        True, False, "Float32", 1.8, stereo_pref="AFR_LATCH",
        draw_mode="SAYA_BIKI", two_hand="TSUKA_CYLINDER", recoil="POST_IK_SPRING",
        bow_two_stage=True, threat_edges=True,
    )
    souls = _base_profile(
        "souls_01", "Soulsborne Action Title", "SOULSBORNE_LOCKON", "FromSoft", "DX11",
        False, False, "Float32", 3.5, stereo_pref="STRICT_AER",
        draw_mode="BODY_SLOTS", two_hand="TSUKA_CYLINDER", bow_two_stage=True, threat_edges=True,
    )
    unity_iso = _base_profile(
        "tactics_01", "Tactics Diorama Title", "THIRDPERSON_OR_DIORAMA", "Unity", "DX11",
        False, False, "Float32", 3.5, camera_mode="DIORAMA", align_horizon=True,
        world_scale=0.25, hud_mode="CANVAS_REDIRECT", wrist_hud=True,
    )
    horror = _base_profile(
        "horror_01", "Co-op Horror Title", "HORROR_STEALTH", "Unity", "DX11",
        False, False, "Float32", 1.6, two_hand="RIFLE_STOCK", recoil="POST_IK_SPRING",
        flashlight=True, hud_mode="CANVAS_REDIRECT", wrist_hud=True, virtual_kb=True,
    )
    vehicle = _base_profile(
        "openworld_01", "Open World Vehicle Title", "OPENWORLD_VEHICLE", "REDengine4", "DX12",
        True, True, "Float32", 1.8, draw_mode="RADIAL_WHEEL", two_hand="RIFLE_STOCK",
        recoil="POST_IK_SPRING", wrist_hud=True, vehicle_horizon="HORIZON_LOCK",
    )

    pairs: List[Dict[str, Any]] = []

    def add_pair(task_type: str, user_payload: Dict[str, Any], target_profile: Dict[str, Any]) -> None:
        pairs.append({
            "taskType": task_type,
            "messages": [
                {"role": "system", "content": SYSTEM_PROMPT},
                {"role": "user", "content": json.dumps(user_payload, ensure_ascii=True)},
                {"role": "assistant", "content": json.dumps(target_profile, ensure_ascii=True)},
            ],
        })

    # Edge-repair examples across 10 genres
    fixed_shoulder = json.loads(json.dumps(samurai))
    fixed_shoulder["cameraPolicy"]["forwardExcessMeters"] = 0.03
    add_pair("fix_it", {"currentProfile": samurai, "userFeedback": "Shoulders clip the camera when moving"}, fixed_shoulder)

    fixed_strain = json.loads(json.dumps(souls))
    fixed_strain["convergence"] = 4.3
    add_pair("fix_it", {"currentProfile": souls, "userFeedback": "3D gives me eye strain"}, fixed_strain)

    fixed_fingers = json.loads(json.dumps(samurai))
    fixed_fingers["skeletonRig"]["fingerGripFullThreshold"] = 0.5
    add_pair("fix_it", {"currentProfile": samurai, "userFeedback": "Fingers curl too tightly on katana grip"}, fixed_fingers)

    fixed_vehicle = json.loads(json.dumps(vehicle))
    fixed_vehicle["inputComfort"]["vehicleHorizonMode"] = "CINEMA_2D"
    fixed_vehicle["cameraPolicy"]["alignToHorizon"] = True
    add_pair("fix_it", {"currentProfile": vehicle, "userFeedback": "Motorcycle rolling makes me motion sick"}, fixed_vehicle)

    fixed_hud = json.loads(json.dumps(unity_iso))
    fixed_hud["hudPolicy"]["wristHud"] = True
    fixed_hud["hudPolicy"]["hudDistanceMeters"] = 2.5
    add_pair("fix_it", {"currentProfile": unity_iso, "userFeedback": "Minimap too close to my eyes in diorama mode"}, fixed_hud)

    fixed_horror = json.loads(json.dumps(horror))
    fixed_horror["weaponProfile"]["decoupledFlashlightSocket"] = True
    fixed_horror["hudPolicy"]["virtualKeyboard"] = True
    add_pair("fix_it", {"currentProfile": horror, "userFeedback": "Flashlight stuck to head and terminals need typing"}, fixed_horror)

    fixed_flicker = json.loads(json.dumps(samurai))
    fixed_flicker["cameraPolicy"]["stereoTierPreference"] = "SYNC_SEQUENTIAL"
    add_pair("fix_it", {"currentProfile": samurai, "userFeedback": "AFR ghosts and flickers during fast turns"}, fixed_flicker)

    fixed_bow = json.loads(json.dumps(samurai))
    fixed_bow["weaponProfile"]["bowTwoStage"] = True
    fixed_bow["inputComfort"]["contextGuards"] = True
    add_pair("fix_it", {"currentProfile": samurai, "userFeedback": "Calling bow draws arrow automatically instead of two-stage"}, fixed_bow)

    # Scan -> Profile v2 examples
    add_pair(
        "analyze_scan",
        {"engine": "REEngine", "api": "DX12", "isThirdPerson": True, "hasMeleeSocket": True, "joints": ["Hip", "Spine_1", "Head", "R_Wep", "saya"]},
        samurai,
    )
    add_pair(
        "analyze_scan",
        {"engine": "FromSoft", "api": "DX11", "isThirdPerson": True, "hasMeleeSocket": True, "joints": ["Pelvis", "Head", "R_Weapon"]},
        souls,
    )
    add_pair(
        "analyze_scan",
        {"engine": "Unity", "api": "DX11", "isIsometricOrTopDown": True, "joints": ["RootNode", "CursorMesh"]},
        unity_iso,
    )
    return pairs


def main() -> None:
    parser = argparse.ArgumentParser(description="Build Stereix M4 Qwen/Llama LoRA fine-tuning JSONL")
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

    records = _seed_repair_scenarios()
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
            user_prompt = {
                "engine": rec.get("engine", "Generic"),
                "api": rec.get("api", "DX12"),
                "archetype": rec.get("genreArchetype", "THIRDPERSON_OR_DIORAMA"),
                "verifiedTier": rec.get("verifiedTier", 2),
                "jointNames": [j.get("name", "") for j in rec.get("joints", [])[:48]],
                "cameraStats": rec.get("camera", {}),
                "userFeedback": rec.get("userFeedback", ""),
            }
            assistant_target = {
                "schemaVersion": 2,
                "genreArchetype": rec.get("genreArchetype", "THIRDPERSON_OR_DIORAMA"),
                "engine": rec.get("engine", "Generic"),
                "api": rec.get("api", "DX12"),
                "skeletonRig": {"jointMap": rec.get("slotMap", {})},
                "verificationStatus": {"verifiedTier": rec.get("verifiedTier", 2)},
            }
            records.append({
                "taskType": "telemetry_verified",
                "messages": [
                    {"role": "system", "content": SYSTEM_PROMPT},
                    {"role": "user", "content": json.dumps(user_prompt, ensure_ascii=True)},
                    {"role": "assistant", "content": json.dumps(assistant_target, ensure_ascii=True)},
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
