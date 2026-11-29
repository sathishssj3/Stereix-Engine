# STEREIX Flat-to-VR Antigravity Skill

Reusable Antigravity skill for auditing and improving STEREIX ENGINE or another compatible game conversion project. It guides the agent toward the fullest evidence-supported VR capability while preserving project code, safe fallbacks, and clear limits.

## Install for one project

Copy the entire `stereix-flat-to-vr` folder into the target repository at:

```text
<repository>/.agents/skills/stereix-flat-to-vr/
```

The final layout should be:

```text
.agents/skills/stereix-flat-to-vr/
├── SKILL.md
├── README.md
└── references/
    ├── capability-matrix.md
    └── technical-sources.md
```

Antigravity App and IDE can discover workspace skills under `.agents/skills/`. For a personal/global installation across projects, place the folder under `~/.gemini/config/skills/stereix-flat-to-vr/` instead. Discovery locations can differ by Antigravity surface/version; see Google's current [Agent Skills documentation](https://antigravity.google/docs/skills).

## Use

- Restart the agent session or reload skills if the new skill does not appear.
- Invoke `/stereix-flat-to-vr` in Antigravity, or ask it to audit/improve STEREIX's flat-to-VR support.
- For a target game, provide its version, graphics API/runtime, headset, authorized/offline status, reproduction steps, and relevant logs or captures. The skill directs the agent to inspect the repository and establish safety/capabilities before editing.

The skill does not promise that every title can become native VR automatically. Generic rendering support, engine-specific camera access, and gameplay-level hands/physics are distinct capability levels.
