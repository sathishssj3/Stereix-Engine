# Capability matrix and decision guide

Use this matrix to describe what is actually delivered for a game. One feature's presence does not imply the next one.

| Capability | Generic core can often provide | Usually needs engine/game integration | Evidence required to claim it |
| --- | --- | --- | --- |
| Headset presentation | Flat screen in an HMD | — | Runtime session and stable image |
| Stereo appearance | Depth reprojection from mono color/depth | Two camera renders for correct parallax | Distinct valid left/right images; parallax and geometry checks |
| Head tracking | Head-locked view rotation in a compositor | Game camera and aim synchronization | Controlled head motion changes intended camera and gameplay correctly |
| 6DOF gameplay camera | Limited depth warp/translation | Camera rig, collision, player controller | Translation test without unacceptable holes, clipping, or decoupling |
| Controller support | Button/axis emulation | Tracked hand pose and action logic | Report bindings and whether pose affects game world |
| Weapon alignment | Overlay or reticle adjustment | Weapon sockets, animation, recoil/reload | Aim, recoil, reload, holster, and two-hand tests |
| Physics/grabbing | Usually unavailable generically | Authoritative game interaction/physics hooks | Collision and gameplay state remain consistent |
| Spatial audio | Head pose/listener adjustments if exposed | Source positions and audio engine access | Direction/distance perception and source tracking test |
| HUD/menu adaptation | Flat overlay | UI pass/layer detection or engine UI access | World/flat placement, readable scale, occlusion/input tests |
| Comfort locomotion | Turn/vignette options in overlay layer | Player movement/collision/teleport semantics | Comfort settings and gameplay movement tests |

## Selection rules

- Missing depth or uncertain depth convention → mono/overlay fallback.
- Stable depth but no safe camera control → depth-assisted stereo with limits and explicit artifact disclosure.
- Stable camera control but no engine hooks → camera-aware stereo, tested per title.
- Supported engine interface → engine-aware stereo, gated by version and profile.
- Hand, weapon, interaction, or locomotion semantics unavailable → do not claim gameplay VR; explain exact missing integration.
- Any active anti-cheat or prohibited injection environment → do not attach; use authorized alternatives only.

## Profile guidance

Profiles should be declarative, versioned, isolated per game/build, and schema validated. Typical evidence-backed fields may include engine/version, graphics API, matrix layout, projection convention, reverse-Z, depth resource classification, color space, UI policy, feature switches, and known safe input bindings. Unknown values should remain unset and trigger safe fallback. Never treat guessed executable naming patterns as verified engine detection.
