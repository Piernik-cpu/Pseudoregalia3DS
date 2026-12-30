#!/usr/bin/env python3
"""Generate Reference/data ground-truth JSONs and visual preview PNGs from extracted UE5 assets."""

from __future__ import annotations

import json
import math
import sys
from collections import Counter
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).parent))
from convert_textures import decode_texture2d
from ue5_parser import BinaryReader, UEPackage

CONTENT_ROOT = Path("extracted/pseudoregalia/Content")
REF_DATA = Path("Reference/data")
MAP_PREVIEWS = REF_DATA / "map_alignment_previews"

ZONE_META = [
    ("ZONE_Dungeon", "Dilapidated Dungeon", "dungeon", "UI_Map_Dungeon"),
    ("ZONE_LowerCastle", "Castle Sansa", "lowerCastle", "UI_Map_LowerCastle"),
    ("ZONE_Exterior", "Empty Bailey", "bailey", "UI_Map_Bailey"),
    ("Zone_Library", "Listless Library", "library", "UI_Map_Library"),
    ("Zone_Caves", "The Underbelly", "caves", "UI_Map_Caves"),
    ("Zone_Theatre", "Twilight Theatre", "theatre", "UI_Map_Theatre"),
    ("Zone_Tower", "Tower Remains", "tower", "UI_Map_Tower"),
    ("Zone_Upper", "Sansa Keep", "keep", "UI_Map_Keep"),
    ("Zone_PrincessChambers", "Distorted Memory", None, None),
]

AMB_DEFAULTS = {
    "Intensity": 0.25,
    "Color": [1.0, 0.9487509727478027, 0.8697919845581055, 1.0],
    "VertexNormalInfluence": 0.5,
    "FogColor": [0.0, 0.0, 0.0, 1.0],
    "FogDensity": 1.0,
    "FogStartDistance": 500.0,
    "FogFadeLength": 3000.0,
    "FogHeightFadeLength": 1000.0,
    "ShadeColor": [0.0, 0.0, 0.0, 0.0],
    "Falloff": 0.5,
}

SVL_DEFAULTS = {
    "Intensity": 3.0,
    "LightColor": [1.0, 1.0, 1.0, 1.0],
    "Radius": 600.0,
}

BGM_CATALOG = [
    ("bgm_title", "Remnants of the Dream (Main Theme)", "potatoTeto", "TitleScreen", "Audio/Music/BGM_Title.uasset", "3.0s delayed autoplay on Title Screen"),
    ("bgm_dungeon", "Revival (Dilapidated Dungeon)", "potatoTeto", "ZONE_Dungeon", "Audio/Music/BGM_Dungeon.uasset", "Dilapidated Dungeon ambient exploration"),
    ("bgm_lowercastle", "Their Subdued History (Castle Sansa)", "potatoTeto", "ZONE_LowerCastle", "Audio/Music/BGM_LowerCastle.uasset", "Castle Sansa central hub"),
    ("bgm_upper", "A Forgotten Fortress (Sansa Keep)", "potatoTeto", "Zone_Upper", "Audio/Music/BGM_UpperCastle.uasset", "Sansa Keep upper fortress"),
    ("bgm_exterior", "Outside the Castle Walls (Empty Bailey)", "potatoTeto", "ZONE_Exterior", "Audio/Music/BGM_Exterior.uasset", "Empty Bailey open dusk courtyard"),
    ("bgm_boss_keeper", "The Fiercely Loyal (Boss Theme A)", "still crisp", "ZONE_Dungeon (Strong Eyes)", "Audio/Music/BGM_Boss1.uasset", "Strong Eyes / Keeper boss fight"),
    ("bgm_tower", "Lonely Spire (Tower Remains)", "pluswplus", "Zone_Tower", "Audio/Music/BGM_Tower.uasset", "Tower Remains vertical ascent"),
    ("bgm_caves", "Obscure Voices (The Underbelly)", "pluswplus", "Zone_Caves", "Audio/Music/BGM_Caves.uasset", "The Underbelly subterranean cavern"),
    ("bgm_library", "Pages of Solemnity (Listless Library)", "potatoTeto", "Zone_Library", "Audio/Music/BGM_Library.uasset", "Listless Library calm guitar theme"),
    ("bgm_theatre", "Delirious Acting (Twilight Theatre)", "potatoTeto", "Zone_Theatre", "Audio/Music/BGM_Theatre.uasset", "Twilight Theatre amber stage halls"),
    ("bgm_boss_princess", "Paramnesiac (Boss Theme B)", "still crisp", "Zone_PrincessChambers", "Audio/Music/BGM_BossPrincess.uasset", "The Princess final boss encounter"),
]

SFX_CATALOG = [
    # Movement
    ("movement", "sfx_jump", "Audio/Sounds/cue_Jump.uasset", 22050, "Standard jump"),
    ("movement", "sfx_land", "Audio/Sounds/cue_Land.uasset", 22050, "Normal landing"),
    ("movement", "sfx_slide", "Audio/Sounds/Actions/woosh/Cue_Slide.uasset", 22050, "Slide launch/loop whoosh"),
    ("movement", "sfx_longjump", "Audio/Sounds/Actions/woosh/Cue_longJump.uasset", 22050, "Solar Wind slide-jump"),
    ("movement", "sfx_highjump", "Audio/Sounds/Actions/Cue_HighJump.uasset", 22050, "Sunsetter high jump"),
    ("movement", "sfx_backflip", "Audio/Sounds/cue_plungeBackflip.uasset", 22050, "Backflip / plunge launch"),
    ("movement", "sfx_plunge_whoosh", "Audio/Sounds/Actions/woosh/cue_plungeWoosh.uasset", 22050, "Sunsetter plunge descent"),
    ("movement", "sfx_plunge_land", "Audio/Sounds/Actions/Cue_PlungeLand.uasset", 22050, "Sunsetter plunge impact"),
    ("movement", "sfx_wallkick", "Audio/Sounds/Actions/woosh/Cue_KickWoosh.uasset", 22050, "Sun Greaves air-kick swing"),
    ("movement", "sfx_walljump", "Audio/Sounds/Cue_wallJump.uasset", 22050, "Sun Greaves wall-kick bounce"),
    ("movement", "sfx_wallride", "Audio/Sounds/cue_wallride.uasset", 22050, "Cling Gem wall-run loop/contact"),
    ("movement", "sfx_wall_bad", "Audio/Sounds/Cue_WallBadHit.uasset", 16000, "Failed/head-on wall bump"),
    ("movement", "sfx_ledgegrab", "Audio/Sounds/Actions/Cue_LedgeGrab.uasset", 22050, "Ledge grab & mantle"),
    ("movement", "sfx_bunnyhop", "Audio/Sounds/Actions/woosh/cue_Bunnyhop.uasset", 22050, "Ultra / bunnyhop speed boost"),
    ("movement", "sfx_skid", "Audio/Sounds/Footsteps/Cue_Skid.uasset", 16000, "Sideflip / abrupt turn skid"),
    # Footsteps
    ("footsteps", "sfx_step_stone1", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v1.uasset", 16000, "Stone footstep variant 1"),
    ("footsteps", "sfx_step_stone2", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v2.uasset", 16000, "Stone footstep variant 2"),
    ("footsteps", "sfx_step_stone3", "Audio/Sounds/Footsteps/Cement/foot_cement_walk_v3.uasset", 16000, "Stone footstep variant 3"),
    ("footsteps", "sfx_step_water", "Audio/Sounds/Footsteps/Water/Cue_FootstepWet.uasset", 16000, "Wet/water footstep"),
    ("footsteps", "sfx_climb1", "Audio/Sounds/Footsteps/Climb/Cue_Climb1.uasset", 16000, "Pole climb grab 1"),
    ("footsteps", "sfx_climb2", "Audio/Sounds/Footsteps/Climb/Cue_Climb2.uasset", 16000, "Pole climb grab 2"),
    # Combat
    ("combat", "sfx_atk_swish1", "Audio/Sounds/Actions/Cue_AttackSwish1.uasset", 22050, "Dream Breaker combo hit 1"),
    ("combat", "sfx_atk_swish2", "Audio/Sounds/Actions/Cue_AttackSwish1_2.uasset", 22050, "Dream Breaker combo hit 2"),
    ("combat", "sfx_atk_swish3", "Audio/Sounds/Actions/Cue_AttackSwish1_3.uasset", 22050, "Dream Breaker combo hit 3"),
    ("combat", "sfx_hit_enemy", "Audio/Sounds/Actions/hits/Cue_HitEnemy.uasset", 22050, "Melee hit enemy impact"),
    ("combat", "sfx_charge_ready", "Audio/Sounds/cue_ChargeComplete.uasset", 22050, "Strikebreak / Soul Cutter charged"),
    ("combat", "sfx_proj_fire", "Audio/Sounds/cue_firePlayerProjectile.uasset", 22050, "Soul Cutter projectile fire"),
    ("combat", "sfx_reflect", "Audio/Sounds/Cue_reflectProjectile.uasset", 22050, "Deflect Silver Shot / projectile"),
    ("combat", "sfx_guard", "Audio/Sounds/Cue_Guard.uasset", 22050, "Guard / parry cue"),
    ("combat", "sfx_no_weapon", "Audio/Sounds/cue_noweapon.uasset", 16000, "Attack pressed without Dream Breaker"),
    # Player status
    ("player_status", "sfx_heal_step", "Audio/Sounds/Actions/cue_healStep.uasset", 22050, "Heal focus charging pulse"),
    ("player_status", "sfx_heal_done", "Audio/Sounds/Actions/cue_Healharp.uasset", 22050, "Heal complete harp chime"),
    ("player_status", "sfx_hit_player", "Audio/Sounds/Actions/hits/cue_hitplayer.uasset", 22050, "Sybil hurt"),
    ("player_status", "sfx_player_die", "Audio/Sounds/cue_playerDeathPop.uasset", 22050, "Sybil defeat pop"),
    ("player_status", "sfx_player_rez", "Audio/Sounds/cue_playerRezz.uasset", 22050, "Respawn at chair"),
    # Enemies
    ("enemies", "sfx_enemy_die", "Audio/Sounds/Cue-EnemyDie.uasset", 22050, "Regular enemy defeat"),
    ("enemies", "sfx_horn_blow", "Audio/Sounds/Enemy-ish/Cue_hornBlow.uasset", 16000, "Horn enemy attack"),
    ("enemies", "sfx_maid_cast", "Audio/Sounds/Cue_MaidProjectielSummon.uasset", 16000, "Dullahan Maid projectile summon"),
    ("enemies", "sfx_statue_step", "Audio/Sounds/Environment/statueStep_Cue.uasset", 16000, "Statue / Keeper heavy footstep"),
    ("enemies", "sfx_statue_swing", "Audio/Sounds/Actions/woosh/Cue_Statue_Swing.uasset", 16000, "Statue / Keeper sword swing"),
    ("enemies", "sfx_ward_charge", "Audio/Sounds/Enemy-ish/Ward/cue_WardCharge.uasset", 16000, "Ward Hand charge telegraph"),
    ("enemies", "sfx_ward_fire", "Audio/Sounds/Enemy-ish/Ward/Cue_WardFire.uasset", 16000, "Ward Hand zap fire"),
    # Boss 1: Strong Eyes
    ("boss_keeper", "sfx_keeper_howl", "Audio/Sounds/Enemy-ish/howl_Cue.uasset", 16000, "Strong Eyes Howl knockback"),
    ("boss_keeper", "sfx_keeper_slam", "Audio/Sounds/Enemy-ish/sword_land_Cue.uasset", 16000, "Strong Eyes Jump/Slam impact"),
    ("boss_keeper", "sfx_keeper_embed", "Audio/Sounds/Enemy-ish/weapon_embed_cue.uasset", 16000, "Strong Eyes Phase 2 sword plunge"),
    ("boss_keeper", "sfx_keeper_fall", "Audio/Sounds/Actions/woosh/keeperFall_cue.uasset", 16000, "Strong Eyes defeat stagger"),
    # Boss 2: The Princess
    ("boss_princess", "sfx_princess_shot", "Audio/Sounds/Actions/Cue_PrincesBasicShot.uasset", 22050, "Princess Silver Shot fire"),
    ("boss_princess", "sfx_princess_rapid", "Audio/Sounds/Enemy-ish/princess/cue_RapidShot.uasset", 22050, "Princess Phase 2 multi-shot"),
    ("boss_princess", "sfx_princess_hurt", "Audio/Sounds/Enemy-ish/princess/Cue_PrincessHurt.uasset", 22050, "Princess damage reaction"),
    ("boss_princess", "sfx_princess_charge", "Audio/Sounds/Enemy-ish/princess/Cue_PrincessCharge.uasset", 22050, "Princess huge charge attack"),
    ("boss_princess", "sfx_princess_spin", "Audio/Sounds/Enemy-ish/princess/Cue_princessBigSpinWoosh.uasset", 22050, "Princess melee spin whoosh"),
    ("boss_princess", "sfx_princess_clap", "Audio/Sounds/Cue_Clap.uasset", 22050, "Princess clap telegraph"),
    ("boss_princess", "sfx_vortex_open", "Audio/Sounds/Enemy-ish/vortexopen_cue.uasset", 16000, "Princess teleport / vortex open"),
    # World actors & environment
    ("world_actors", "sfx_save", "Audio/Sounds/cue_Save.uasset", 22050, "Save Crystal / Chair rest"),
    ("world_actors", "sfx_upgrade_get", "Audio/Sounds/cue_UpgradeGet.uasset", 22050, "Upgrade fanfare"),
    ("world_actors", "sfx_key_get", "Audio/Sounds/cue_keyGet.uasset", 22050, "Small / Major Key pickup"),
    ("world_actors", "sfx_switch_hit", "Audio/Sounds/Actions/Cue_SwitchHit.uasset", 22050, "HitSwitch lever clang"),
    ("world_actors", "sfx_door_slide", "Audio/Sounds/Environment/heavyObjectSlide_Cue.uasset", 16000, "Locked door / moving block slide"),
    ("world_actors", "sfx_door_stop", "Audio/Sounds/Environment/moverStop_Cue1.uasset", 16000, "Door / mover stop thud"),
    ("world_actors", "sfx_bubble_pop", "Audio/Sounds/cue_BubblePop.uasset", 22050, "JumpBubble bounce pop"),
    ("world_actors", "sfx_bubble_break", "Audio/Sounds/cue_bubbleBreak.uasset", 22050, "JumpBubble shatter"),
    ("world_actors", "sfx_rock_break", "Audio/Sounds/Environment/rockBreak_Cue.uasset", 16000, "Breakable wall / floor shatter"),
    ("world_actors", "sfx_glass_break", "Audio/Sounds/glass_break_Cue.uasset", 16000, "HpHitable crystal / mirror shatter"),
    ("world_actors", "sfx_axe_whoosh", "Audio/Sounds/Enemy-ish/Cue_HazardAxeWoosh.uasset", 16000, "Pendulum Hazard Axe swing"),
    ("world_actors", "sfx_stalactite", "Audio/Sounds/Environment/Cue_StalactiteReady.uasset", 16000, "Stalactite crumble trigger"),
    ("world_actors", "sfx_trial_gate", "Audio/Sounds/cue_GatePass.uasset", 22050, "Time Trial gate chime"),
    ("environment", "sfx_mirror_first", "Audio/Cue_mirrorFirst.uasset", 22050, "Intro mirror vision cue 1"),
    # UI & system
    ("ui_system", "sfx_ui_nav", "Audio/Sounds/cue_MenuNavigate.uasset", 22050, "Menu cursor move"),
    ("ui_system", "sfx_ui_select", "Audio/Sounds/Actions/woosh/select_Cue.uasset", 22050, "Menu confirm"),
    ("ui_system", "sfx_ui_cancel", "Audio/Sounds/sfxMenuCancel1.uasset", 22050, "Menu cancel / back"),
    ("ui_system", "sfx_lock_on", "Audio/Sounds/system/Cue_lockON.uasset", 22050, "Lock-on engage"),
    ("ui_system", "sfx_lock_off", "Audio/Sounds/system/Cue_Lockoff.uasset", 22050, "Lock-on disengage"),
    ("ui_system", "sfx_delete_save", "Audio/Sounds/system/Cue_DeleteSave.uasset", 16000, "Erase save slot"),
    ("ui_system", "sfx_dialogue_end", "Audio/Sounds/Cue_DialolgueEnd.uasset", 22050, "NPC dialogue / note close"),
    ("ui_system", "sfx_start_game", "Audio/PseudostartNewGame_Cue.uasset", 22050, "New Game start chime"),
]


def lin_to_srgb_byte(c: float) -> int:
    c = max(0.0, min(1.0, float(c)))
    return int(round((c ** (1.0 / 2.2)) * 255.0))


def color_record(rgba_lin) -> dict:
    r, g, b = float(rgba_lin[0]), float(rgba_lin[1]), float(rgba_lin[2])
    a = float(rgba_lin[3]) if len(rgba_lin) > 3 else 1.0
    sr, sg, sb = lin_to_srgb_byte(r), lin_to_srgb_byte(g), lin_to_srgb_byte(b)
    return {
        "linear": [round(r, 4), round(g, 4), round(b, 4), round(a, 4)],
        "srgb_255": [sr, sg, sb],
        "hex": f"#{sr:02X}{sg:02X}{sb:02X}",
    }


def ue_to_eng_pos(loc) -> list[float]:
    return [round(float(loc[1]) * 0.01, 3), round(float(loc[2]) * 0.01, 3), round(-float(loc[0]) * 0.01, 3)]


def ue_rotator_matrix(pitch_deg: float, yaw_deg: float, roll_deg: float) -> np.ndarray:
    p, y, r = math.radians(pitch_deg), math.radians(yaw_deg), math.radians(roll_deg)
    cp, sp = math.cos(p), math.sin(p)
    cy, sy = math.cos(y), math.sin(y)
    cr, sr = math.cos(r), math.sin(r)
    return np.array([
        [cp * cy, sr * sp * cy - cr * sy, -(cr * sp * cy + sr * sy)],
        [cp * sy, sr * sp * sy + cr * cy, cy * sr - cr * sp * sy],
        [sp, -sr * cp, cr * cp],
    ], dtype=np.float64)


def make_transform(loc, rot, scale) -> np.ndarray:
    m = np.eye(4, dtype=np.float64)
    m[:3, :3] = ue_rotator_matrix(rot[0], rot[1], rot[2]) @ np.diag([scale[0], scale[1], scale[2]])
    m[:3, 3] = [loc[0], loc[1], loc[2]]
    return m


def safe_props(pkg: UEPackage, ex: dict) -> dict:
    r = BinaryReader(pkg.full_bytes, ex["serial_offset"])
    try:
        return pkg.read_property_list(r, ex["serial_offset"] + ex["serial_size"])
    except Exception:
        return {}


def resolve_sound_wave(uasset_path: Path) -> str | None:
    if not uasset_path.exists():
        return None
    pkg = UEPackage(uasset_path)
    if any(pkg.export_class_name(e) == "SoundWave" for e in pkg.exports):
        return str(uasset_path.relative_to(CONTENT_ROOT)).replace("\\", "/")
    for imp in pkg.imports:
        if imp["class_name"] == "SoundWave":
            gp = pkg.resolve_index(imp["outer_index"])
            if gp.startswith("/Game/"):
                return gp[6:] + ".uasset"
    return None


def generate_ambience_and_swatches() -> dict:
    result = {}
    for zone_name, display_name, _, _ in ZONE_META + [("TitleScreen", "Title Screen", None, None), ("EndScreen", "Ending Screen", None, None)]:
        umap_p = CONTENT_ROOT / "Maps" / f"{zone_name}.umap"
        pkg = UEPackage(umap_p)
        amb_raw = None
        mus_raw = None
        svls = []
        sconce_count = 0
        light_shafts = 0
        light_transitions = []

        for ex in pkg.exports:
            cn = pkg.export_class_name(ex)
            if cn == "BP_Ambience_C":
                amb_raw = safe_props(pkg, ex)
            elif cn == "BP_MusicManager_C":
                mus_raw = safe_props(pkg, ex)
            elif cn == "BP_StaticVertexLight_C":
                p = safe_props(pkg, ex)
                lc = p.get("LightColor") or SVL_DEFAULTS["LightColor"]
                svls.append({
                    "color": lc,
                    "intensity": float(p.get("Intensity", SVL_DEFAULTS["Intensity"])),
                    "radius_m": float(p.get("Radius", SVL_DEFAULTS["Radius"])) * 0.01,
                })
            elif cn == "BP_WallSconceBase_C":
                sconce_count += 1
            elif cn == "BP_LightShaft_C":
                light_shafts += 1
            elif cn == "BP_LightTransition_C":
                p = safe_props(pkg, ex)
                light_transitions.append({
                    "name": ex["object_name"],
                    "target_intensity": float(p.get("2Target", p.get("target", 0.05))),
                })

        sky_meshes = sorted(set(
            pkg.resolve_index(i["outer_index"])
            for i in pkg.imports
            if i["class_name"] == "StaticMesh" and any(w in i["object_name"].lower() for w in ("sky", "fog"))
        ))

        amb = None
        if amb_raw is not None:
            key_c = amb_raw.get("Color", AMB_DEFAULTS["Color"])
            shade_c = amb_raw.get("ShadeColor", AMB_DEFAULTS["ShadeColor"])
            fog_c = amb_raw.get("FogColor", AMB_DEFAULTS["FogColor"])
            amb = {
                "intensity": float(amb_raw.get("Intensity", AMB_DEFAULTS["Intensity"])),
                "vertex_normal_influence": float(amb_raw.get("VertexNormalInfluence", AMB_DEFAULTS["VertexNormalInfluence"])),
                "falloff": float(amb_raw.get("Falloff", AMB_DEFAULTS["Falloff"])),
                "key_color": color_record(key_c),
                "shade_color": color_record(shade_c),
                "fog_color": color_record(fog_c),
                "fog_density": float(amb_raw.get("FogDensity", AMB_DEFAULTS["FogDensity"])),
                "fog_start_m": round(float(amb_raw.get("FogStartDistance", AMB_DEFAULTS["FogStartDistance"])) * 0.01, 2),
                "fog_fade_m": round(float(amb_raw.get("FogFadeLength", AMB_DEFAULTS["FogFadeLength"])) * 0.01, 2),
                "fog_height_fade_m": round(float(amb_raw.get("FogHeightFadeLength", AMB_DEFAULTS["FogHeightFadeLength"])) * 0.01, 2),
            }

        svl_summary = {"count": len(svls), "wall_sconces": sconce_count}
        if svls:
            avg_lin = np.mean([s["color"][:3] for s in svls], axis=0).tolist()
            # Mode/most common color for swatch clarity
            rounded = [tuple(round(float(x), 2) for x in s["color"][:3]) for s in svls]
            top_rgb, top_cnt = Counter(rounded).most_common(1)[0]
            svl_summary.update({
                "avg_color": color_record([*avg_lin, 1.0]),
                "primary_color": color_record([*top_rgb, 1.0]),
                "primary_color_count": top_cnt,
                "avg_intensity": round(float(np.mean([s["intensity"] for s in svls])), 3),
                "avg_radius_m": round(float(np.mean([s["radius_m"] for s in svls])), 2),
            })

        music = None
        if mus_raw is not None:
            song_ref = mus_raw.get("currentAreaSong", {})
            song_name = song_ref.get("name", "") if isinstance(song_ref, dict) else ""
            cue_rel = f"Audio/Music/{song_name}.uasset" if song_name else None
            sw_rel = resolve_sound_wave(CONTENT_ROOT / cue_rel) if cue_rel else None
            music = {
                "cue_name": song_name,
                "cue_path": cue_rel,
                "sound_wave": sw_rel,
                "should_autoplay": bool(mus_raw.get("shouldAutoplay?", True)),
                "autoplay_delay_s": float(mus_raw.get("autoplayDelay", 1.0)),
            }

        result[zone_name] = {
            "display_name": display_name,
            "ambience": amb,
            "music": music,
            "static_vertex_lights": svl_summary,
            "light_shafts": light_shafts,
            "light_transitions": light_transitions,
            "sky_fog_meshes": sky_meshes,
        }

    (REF_DATA / "zone_ambience_palettes.json").write_text(json.dumps(result, indent=2))

    # Draw palette_swatches.png (900x720)
    W, H = 900, 720
    img = Image.new("RGBA", (W, H), (22, 18, 30, 255))
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, W, 56], fill=(32, 24, 48, 255))
    d.text((20, 12), "PSEUDOREGALIA — PER-ZONE sRGB COLOR PALETTES (GAMMA-ENCODED FROM UE5 FLinearColor)", fill=(245, 224, 150, 255))
    d.text((20, 32), "Columns: Ambient Key Light | Shade Color | Distance Fog / Sky | Primary Static Vertex Light (Torch/Crystal) | Fog Range", fill=(195, 185, 220, 255))

    col_xs = [210, 345, 480, 615]
    headers = ["Key Light", "Shade", "Fog / Sky", "Vertex Light"]
    for cx, hdr in zip(col_xs, headers):
        d.text((cx, 66), hdr, fill=(220, 210, 240, 255))
    d.text((755, 66), "Fog Start / Fade", fill=(220, 210, 240, 255))

    y = 92
    row_h = 66
    for zone_name, display_name, _, _ in ZONE_META:
        zinfo = result[zone_name]
        amb = zinfo["ambience"]
        svl = zinfo["static_vertex_lights"]
        d.rectangle([12, y - 4, W - 12, y + row_h - 10], fill=(30, 25, 40, 255), outline=(65, 55, 85, 255))
        d.text((22, y + 6), display_name, fill=(245, 238, 255, 255))
        d.text((22, y + 24), zone_name, fill=(165, 155, 190, 255))
        if zinfo["sky_fog_meshes"] and any("SkySphere" in s for s in zinfo["sky_fog_meshes"]):
            d.text((22, y + 40), "[SkySphere]", fill=(135, 200, 240, 255))

        swatches = [
            amb["key_color"] if amb else None,
            amb["shade_color"] if amb else None,
            amb["fog_color"] if amb else None,
            svl.get("primary_color") if svl.get("count", 0) > 0 else None,
        ]
        for cx, sw in zip(col_xs, swatches):
            if sw is None:
                d.rectangle([cx, y + 4, cx + 118, y + 36], fill=(40, 36, 48, 255), outline=(90, 80, 105, 255))
                d.text((cx + 30, y + 14), "None", fill=(140, 130, 155, 255))
            else:
                rgb = tuple(sw["srgb_255"])
                d.rectangle([cx, y + 4, cx + 118, y + 36], fill=(*rgb, 255), outline=(220, 215, 230, 255))
                d.text((cx + 28, y + 40), sw["hex"], fill=(225, 218, 240, 255))

        if amb:
            d.text((755, y + 10), f"{amb['fog_start_m']:.0f}m -> {amb['fog_start_m'] + amb['fog_fade_m']:.0f}m", fill=(235, 228, 245, 255))
            d.text((755, y + 28), f"Int:{amb['intensity']:.2f} Den:{amb['fog_density']:.2f}", fill=(185, 175, 210, 255))
        y += row_h

    img.save(REF_DATA / "palette_swatches.png")
    print("Wrote zone_ambience_palettes.json and palette_swatches.png")
    return result


def generate_minimap_projection() -> dict:
    MAP_PREVIEWS.mkdir(parents=True, exist_ok=True)
    result = {}

    for zone_name, display_name, folder, ui_name in ZONE_META:
        if folder is None or ui_name is None:
            result[zone_name] = {
                "display_name": display_name,
                "has_tiles": False,
                "note": "No UI_Map tiles in source game; render schematic circular boss arena on Bottom Screen.",
            }
            continue

        ui_pkg = UEPackage(CONTENT_ROOT / "UI/Map" / f"{ui_name}.uasset")
        slots = {}
        room_chunks = []
        exit_chunks = []

        for ex in ui_pkg.exports:
            cn = ui_pkg.export_class_name(ex)
            props = safe_props(ui_pkg, ex)
            if cn == "CanvasPanelSlot":
                slots[ex["index"]] = props.get("LayoutData", {})
            elif cn == "UI_MapRoomChunk_C":
                sref = props.get("Slot", {}).get("ref", 0)
                tref = props.get("mapTileImage", {})
                room_chunks.append({
                    "room_id": int(props.get("roomID", 0)),
                    "exit_id": int(props.get("exitID", -1)),
                    "exit2": int(props.get("exit2", -1)),
                    "tile_name": tref.get("name", "") if isinstance(tref, dict) else "",
                    "slot_ref": sref,
                })
            elif cn == "UI_MapExitChunk_C":
                sref = props.get("Slot", {}).get("ref", 0)
                exit_chunks.append({
                    "target_zone": str(props.get("targetZoneName", "")),
                    "exit_id": int(props.get("exitID", -1)),
                    "slot_ref": sref,
                })

        # Compute exact UMG canvas rects for every room tile
        placed_rooms = []
        min_cx, min_cy = 1e9, 1e9
        max_cx, max_cy = -1e9, -1e9
        for rc in room_chunks:
            ld = slots.get(rc["slot_ref"], {})
            offs = ld.get("Offsets", {})
            align = ld.get("Alignment", [0.5, 0.5])
            left = float(offs.get("Left", 0.0))
            top = float(offs.get("Top", 0.0))
            w = float(offs.get("Right", 1098.0))
            h = float(offs.get("Bottom", 916.2))
            ax = float(align[0]) if isinstance(align, list) and len(align) >= 1 else 0.5
            ay = float(align[1]) if isinstance(align, list) and len(align) >= 2 else 0.5
            x0 = left - w * ax
            y0 = top - h * ay
            x1 = x0 + w
            y1 = y0 + h
            min_cx, min_cy = min(min_cx, x0), min(min_cy, y0)
            max_cx, max_cy = max(max_cx, x1), max(max_cy, y1)
            rc["rect"] = [x0, y0, x1, y1]
            placed_rooms.append(rc)

        # Decode tiles and tighten canvas bounds around visible alpha OR keep slot canvas bounds
        canvas_w = max(1.0, max_cx - min_cx)
        canvas_h = max(1.0, max_cy - min_cy)
        max_dim = 640
        if canvas_w >= canvas_h:
            img_w = max_dim
            img_h = max(64, int(round(max_dim * (canvas_h / canvas_w))))
        else:
            img_h = max_dim
            img_w = max(64, int(round(max_dim * (canvas_w / canvas_h))))

        def cx_to_px(x): return (x - min_cx) / canvas_w * img_w
        def cy_to_px(y): return (y - min_cy) / canvas_h * img_h

        comp = Image.new("RGBA", (img_w, img_h), (18, 14, 28, 255))
        tile_uvs = {}
        tile_sizes = set()
        for rc in placed_rooms:
            tp = CONTENT_ROOT / "UI/Map/mapTiles" / folder / f"{rc['tile_name']}.uasset"
            if not tp.exists():
                continue
            dec = decode_texture2d(tp)
            if dec is None:
                continue
            timg, _ = dec
            tile_sizes.add(f"{timg.width}x{timg.height}")
            x0, y0, x1, y1 = rc["rect"]
            px0 = int(round(cx_to_px(x0)))
            py0 = int(round(cy_to_px(y0)))
            pw = max(1, int(round(cx_to_px(x1) - px0)))
            ph = max(1, int(round(cy_to_px(y1) - py0)))
            resized = timg.resize((pw, ph), Image.Resampling.BILINEAR)
            layer = Image.new("RGBA", (img_w, img_h), (0, 0, 0, 0))
            layer.alpha_composite(resized, (px0, py0))
            comp = Image.alpha_composite(comp, layer)

            alpha = np.array(layer.getchannel("A"))
            ys, xs = np.nonzero(alpha > 20)
            if len(xs) > 0:
                tile_uvs[rc["room_id"]] = {
                    "tile_name": rc["tile_name"],
                    "canvas_rect": [round(x0, 2), round(y0, 2), round(x1, 2), round(y1, 2)],
                    "uv_bbox": [
                        round(float(xs.min()) / img_w, 4),
                        round(float(ys.min()) / img_h, 4),
                        round(float(xs.max()) / img_w, 4),
                        round(float(ys.max()) / img_h, 4),
                    ],
                    "uv_centroid": [
                        round(float(xs.mean()) / img_w, 4),
                        round(float(ys.mean()) / img_h, 4),
                    ],
                }

        # Read BP_MapVolume_C world AABBs from .umap
        umap = UEPackage(CONTENT_ROOT / "Maps" / f"{zone_name}.umap")
        exp_props = {}
        for ex in umap.exports:
            cn = umap.export_class_name(ex)
            if cn in ("BP_MapVolume_C", "SceneComponent", "BoxComponent"):
                exp_props[ex["index"]] = safe_props(umap, ex)

        def get_wm(idx: int, depth: int = 0) -> np.ndarray:
            if idx <= 0 or depth > 12:
                return np.eye(4, dtype=np.float64)
            pr = exp_props.get(idx, {})
            loc = pr.get("RelativeLocation") or [0.0, 0.0, 0.0]
            rot = pr.get("RelativeRotation") or [0.0, 0.0, 0.0]
            scl = pr.get("RelativeScale3D") or [1.0, 1.0, 1.0]
            lm = make_transform(loc, rot, scl)
            ap = pr.get("AttachParent", {})
            if isinstance(ap, dict) and ap.get("ref", 0) > 0:
                return get_wm(ap["ref"], depth + 1) @ lm
            return lm

        room_vols = {}
        for ex in umap.exports:
            if umap.export_class_name(ex) != "BP_MapVolume_C":
                continue
            pr = exp_props.get(ex["index"], {})
            rid = int(pr.get("roomID", 0))
            rc_idx = pr.get("RootComponent", {}).get("ref", 0) if isinstance(pr.get("RootComponent"), dict) else 0
            box_idx = pr.get("Box", {}).get("ref", 0) if isinstance(pr.get("Box"), dict) else 0
            wm = get_wm(box_idx if box_idx > 0 else rc_idx)
            bpr = exp_props.get(box_idx, {})
            bext = bpr.get("BoxExtent") or [32.0, 32.0, 32.0]
            # Transform 8 corners of local BoxExtent to engine coords
            corners = []
            for sx in (-1, 1):
                for sy in (-1, 1):
                    for sz in (-1, 1):
                        pt_ue = wm[:3, :3] @ np.array([sx * bext[0], sy * bext[1], sz * bext[2]]) + wm[:3, 3]
                        corners.append([pt_ue[1] * 0.01, pt_ue[2] * 0.01, -pt_ue[0] * 0.01])
            c_arr = np.array(corners)
            room_vols.setdefault(rid, []).append((c_arr.min(axis=0), c_arr.max(axis=0)))

        # Build room records & fit XZ->UV and XYZ->UV
        rooms_out = []
        W_list, UV_list, matched_rids = [], [], []
        for rid, tinfo in sorted(tile_uvs.items()):
            entry = {
                "room_id": rid,
                "tile_name": tinfo["tile_name"],
                "canvas_rect": tinfo["canvas_rect"],
                "uv_bbox": tinfo["uv_bbox"],
                "uv_centroid": tinfo["uv_centroid"],
                "world_aabb": None,
                "world_centroid": None,
                "volume_count": 0,
            }
            if rid in room_vols:
                bmins = np.array([v[0] for v in room_vols[rid]])
                bmaxs = np.array([v[1] for v in room_vols[rid]])
                wmin = bmins.min(axis=0)
                wmax = bmaxs.max(axis=0)
                # Use center of union AABB for cleaner volume centroid
                wcen = (wmin + wmax) * 0.5
                entry["world_aabb"] = [round(float(x), 3) for x in (*wmin, *wmax)]
                entry["world_centroid"] = [round(float(x), 3) for x in wcen]
                entry["volume_count"] = len(room_vols[rid])
                W_list.append([wcen[0], wcen[1], wcen[2], 1.0])
                UV_list.append(tinfo["uv_centroid"])
                matched_rids.append(rid)
            rooms_out.append(entry)

        W_mat = np.array(W_list, dtype=np.float64)
        UV_mat = np.array(UV_list, dtype=np.float64)

        coef_xz, _, _, _ = np.linalg.lstsq(W_mat[:, [0, 2, 3]], UV_mat, rcond=None)
        res_xz = np.sqrt(((W_mat[:, [0, 2, 3]] @ coef_xz - UV_mat) ** 2).sum(axis=1))
        coef_3d, _, _, _ = np.linalg.lstsq(W_mat, UV_mat, rcond=None)
        res_3d = np.sqrt(((W_mat @ coef_3d - UV_mat) ** 2).sum(axis=1))

        # Check dominant axis mapping from XZ affine (or 3D if Tower/Theatre)
        def dom_str(row_u, row_v):
            ax = ["x", "y", "z"]
            iu = int(np.argmax(np.abs(row_u)))
            iv = int(np.argmax(np.abs(row_v)))
            su = "+" if row_u[iu] >= 0 else "-"
            sv = "+" if row_v[iv] >= 0 else "-"
            return f"u~{su}{ax[iu]}, v~{sv}{ax[iv]}"

        dom_xz = dom_str([coef_xz[0, 0], 0.0, coef_xz[1, 0]], [coef_xz[0, 1], 0.0, coef_xz[1, 1]])
        dom_3d = dom_str(coef_3d[:3, 0], coef_3d[:3, 1])

        # Compute exit chunk UV centers
        exits_out = []
        for ec in exit_chunks:
            ld = slots.get(ec["slot_ref"], {})
            offs = ld.get("Offsets", {})
            align = ld.get("Alignment", [0.5, 0.5])
            left = float(offs.get("Left", 0.0))
            top = float(offs.get("Top", 0.0))
            w = float(offs.get("Right", 200.0))
            h = float(offs.get("Bottom", 60.0))
            ax = float(align[0]) if isinstance(align, list) and len(align) >= 1 else 0.5
            ay = float(align[1]) if isinstance(align, list) and len(align) >= 2 else 0.5
            cx = left - w * ax + w * 0.5
            cy = top - h * ay + h * 0.5
            u = (cx - min_cx) / canvas_w
            v = (cy - min_cy) / canvas_h
            exits_out.append({
                "target_zone": ec["target_zone"],
                "exit_id": ec["exit_id"],
                "uv": [round(u, 4), round(v, 4)],
            })

        # Draw alignment preview with legend bar
        bar_h = 44
        prev = Image.new("RGBA", (img_w, img_h + bar_h), (18, 14, 28, 255))
        prev.paste(comp, (0, bar_h))
        pd = ImageDraw.Draw(prev)
        pd.rectangle([0, 0, img_w, bar_h], fill=(28, 22, 44, 255))
        pd.text((8, 6), f"{zone_name} ({display_name}) | canvas {canvas_w:.0f}x{canvas_h:.0f} (AR {canvas_w/canvas_h:.2f}) | {len(matched_rids)}/{len(tile_uvs)} rooms", fill=(245, 224, 150, 255))
        pd.text((8, 24), f"XZ err={res_xz.mean():.4f} ({dom_xz}) | XYZ err={res_3d.mean():.4f} ({dom_3d}) | Yellow=Tile, Magenta=Proj", fill=(195, 190, 225, 255))

        for entry in rooms_out:
            u0, v0, u1, v1 = entry["uv_bbox"]
            cu, cv = entry["uv_centroid"]
            px0, py0 = u0 * img_w, v0 * img_h + bar_h
            px1, py1 = u1 * img_w, v1 * img_h + bar_h
            pd.rectangle([px0, py0, px1, py1], outline=(70, 220, 210, 170), width=1)
            tx, ty = cu * img_w, cv * img_h + bar_h
            pd.text((tx + 4, ty - 10), str(entry["room_id"]), fill=(140, 255, 240, 255))
            pd.ellipse([tx - 3, ty - 3, tx + 3, ty + 3], fill=(255, 230, 60, 255))
            if entry["world_centroid"] is not None:
                wx, wy, wz = entry["world_centroid"]
                pu = coef_3d[0, 0] * wx + coef_3d[1, 0] * wy + coef_3d[2, 0] * wz + coef_3d[3, 0]
                pv = coef_3d[0, 1] * wx + coef_3d[1, 1] * wy + coef_3d[2, 1] * wz + coef_3d[3, 1]
                mx, my = pu * img_w, pv * img_h + bar_h
                pd.line([(tx, ty), (mx, my)], fill=(255, 80, 190, 200), width=1)
                pd.line([(mx - 4, my), (mx + 4, my)], fill=(255, 80, 190, 255), width=2)
                pd.line([(mx, my - 4), (mx, my + 4)], fill=(255, 80, 190, 255), width=2)

        for ex_o in exits_out:
            ex_x = max(4, min(img_w - 80, ex_o["uv"][0] * img_w))
            ex_y = max(bar_h + 2, min(img_h + bar_h - 14, ex_o["uv"][1] * img_h + bar_h))
            pd.text((ex_x, ex_y), ex_o["target_zone"], fill=(255, 175, 70, 255))

        prev.save(MAP_PREVIEWS / f"{zone_name}_alignment.png")

        result[zone_name] = {
            "display_name": display_name,
            "has_tiles": True,
            "tile_folder": folder,
            "ui_widget": ui_name,
            "tile_native_sizes": sorted(tile_sizes),
            "canvas_bounds": [round(min_cx, 2), round(min_cy, 2), round(max_cx, 2), round(max_cy, 2)],
            "canvas_size": [round(canvas_w, 2), round(canvas_h, 2)],
            "aspect_ratio": round(canvas_w / canvas_h, 4),
            "matched_rooms": len(matched_rids),
            "total_rooms": len(tile_uvs),
            "dominant_axes_xz": dom_xz,
            "dominant_axes_3d": dom_3d,
            "xz_mean_uv_err": round(float(res_xz.mean()), 5),
            "xz_max_uv_err": round(float(res_xz.max()), 5),
            "xyz_mean_uv_err": round(float(res_3d.mean()), 5),
            "xyz_max_uv_err": round(float(res_3d.max()), 5),
            "affine_xz_to_uv": {
                "u": [round(float(x), 7) for x in [coef_xz[0, 0], coef_xz[1, 0], coef_xz[2, 0]]],
                "v": [round(float(x), 7) for x in [coef_xz[0, 1], coef_xz[1, 1], coef_xz[2, 1]]],
            },
            "affine_xyz_to_uv": {
                "u": [round(float(x), 7) for x in coef_3d[:, 0]],
                "v": [round(float(x), 7) for x in coef_3d[:, 1]],
            },
            "exits": exits_out,
            "rooms": rooms_out,
        }
        print(f"Map {zone_name}: AR={canvas_w/canvas_h:.2f} matched={len(matched_rids)}/{len(tile_uvs)} XZ_err={res_xz.mean():.4f} ({dom_xz}) XYZ_err={res_3d.mean():.4f} ({dom_3d})")

    (REF_DATA / "minimap_projection.json").write_text(json.dumps(result, indent=2))
    return result


def generate_upgrades_keys_actors() -> dict:
    result = {}
    for zone_name, display_name, _, _ in ZONE_META:
        umap = UEPackage(CONTENT_ROOT / "Maps" / f"{zone_name}.umap")
        exp_map = {ex["index"]: ex for ex in umap.exports}
        exp_props = {}
        for ex in umap.exports:
            cn = umap.export_class_name(ex)
            if cn.startswith("BP_") or cn in ("SceneComponent", "BoxComponent", "CapsuleComponent", "StaticMeshComponent"):
                exp_props[ex["index"]] = safe_props(umap, ex)

        def actor_pos(pr: dict) -> list[float]:
            rc_idx = pr.get("RootComponent", {}).get("ref", 0) if isinstance(pr.get("RootComponent"), dict) else 0
            cur = rc_idx
            pos_ue = np.zeros(3, dtype=np.float64)
            # Walk up attach chain simply (handle relative location without parent rot for rough display, full matrix for root)
            depth = 0
            chain = []
            while cur > 0 and depth < 10:
                cp = exp_props.get(cur, {})
                chain.append(cp)
                ap = cp.get("AttachParent", {})
                cur = ap.get("ref", 0) if isinstance(ap, dict) else 0
                depth += 1
            wm = np.eye(4, dtype=np.float64)
            for cp in reversed(chain):
                loc = cp.get("RelativeLocation") or [0.0, 0.0, 0.0]
                rot = cp.get("RelativeRotation") or [0.0, 0.0, 0.0]
                scl = cp.get("RelativeScale3D") or [1.0, 1.0, 1.0]
                wm = wm @ make_transform(loc, rot, scl)
            pos_ue = wm[:3, 3]
            return ue_to_eng_pos(pos_ue)

        upgrades = []
        keys = []
        switches = []
        encounters = []
        time_trials = []
        class_counts = Counter()

        for ex in umap.exports:
            cn = umap.export_class_name(ex)
            if cn.startswith("BP_"):
                class_counts[cn] += 1
            pr = exp_props.get(ex["index"], {})
            if cn == "BP_UpgradeBase_C":
                ud = pr.get("upgradeData", {})
                dname = next((v for k, v in ud.items() if k.startswith("DisplayName")), "") if isinstance(ud, dict) else ""
                upgrades.append({
                    "object_name": ex["object_name"],
                    "id": int(pr.get("ID", 0)),
                    "display_name": dname,
                    "pos": actor_pos(pr),
                })
            elif cn == "BP_GenericKey_C":
                kid = int(pr.get("keyID", 0))
                keys.append({
                    "object_name": ex["object_name"],
                    "key_id": kid,
                    "kind": "Major Key" if kid > 0 else "Small Key",
                    "pos": actor_pos(pr),
                })
            elif cn == "BP_HitSwitch_C":
                targets = []
                for ref in (pr.get("associatedActors") or []):
                    if isinstance(ref, dict) and ref.get("ref", 0) > 0:
                        tex = exp_map.get(ref["ref"])
                        if tex:
                            targets.append({"name": tex["object_name"], "class": umap.export_class_name(tex)})
                switches.append({
                    "object_name": ex["object_name"],
                    "one_time": bool(pr.get("oneTimeUse?", False)),
                    "targets": targets,
                    "pos": actor_pos(pr),
                })
            elif cn == "BP_EncounterManager_C":
                enemies = []
                for ref in (pr.get("enemyList") or []):
                    if isinstance(ref, dict) and ref.get("ref", 0) > 0:
                        tex = exp_map.get(ref["ref"])
                        if tex:
                            enemies.append({"name": tex["object_name"], "class": umap.export_class_name(tex)})
                encounters.append({
                    "object_name": ex["object_name"],
                    "wall_count": len(pr.get("walls") or []),
                    "enemies": enemies,
                    "pos": actor_pos(pr),
                })
            elif cn == "BP_TimeTrial_C":
                rw = pr.get("rewardRef", {})
                rw_name = rw.get("name", "") if isinstance(rw, dict) else ""
                time_trials.append({
                    "object_name": ex["object_name"],
                    "goal_times_s": pr.get("goalTimes", [60.0, 40.0, 30.0]),
                    "open_order": bool(pr.get("openOrder?", False)),
                    "gate_count": len(pr.get("trialGates") or []),
                    "object_count": len(pr.get("trialObjects") or []),
                    "reward_ref": rw_name,
                    "pos": actor_pos(pr),
                })

        result[zone_name] = {
            "display_name": display_name,
            "upgrades": sorted(upgrades, key=lambda x: x["id"]),
            "keys": sorted(keys, key=lambda x: x["key_id"]),
            "switches": switches,
            "encounters": encounters,
            "time_trials": time_trials,
            "class_counts": dict(sorted(class_counts.items())),
        }

    (REF_DATA / "upgrades_keys_actors.json").write_text(json.dumps(result, indent=2))
    print("Wrote upgrades_keys_actors.json")
    return result


def generate_audio_catalog() -> dict:
    bgm_entries = []
    missing = []
    for key, title, composer, usage, rel_path, note in BGM_CATALOG:
        full_p = CONTENT_ROOT / rel_path
        exists = full_p.exists()
        sw_rel = resolve_sound_wave(full_p) if exists else None
        if not exists or not sw_rel:
            missing.append(rel_path)
        bgm_entries.append({
            "id": key,
            "ost_title": title,
            "composer": composer,
            "usage": usage,
            "cue_path": rel_path,
            "sound_wave_path": sw_rel,
            "target_file": f"romfs:/audio/{key}.p3adpcm",
            "exists": exists and (sw_rel is not None),
            "note": note,
        })

    sfx_entries = []
    for cat, key, rel_path, sr, trigger in SFX_CATALOG:
        full_p = CONTENT_ROOT / rel_path
        exists = full_p.exists()
        sw_rel = resolve_sound_wave(full_p) if exists else None
        if not exists:
            missing.append(rel_path)
        sfx_entries.append({
            "category": cat,
            "id": key,
            "source_path": rel_path,
            "resolved_sound_wave": sw_rel,
            "target_file": f"romfs:/audio/{key}.p3adpcm",
            "recommended_sr_hz": sr,
            "trigger": trigger,
            "exists": exists,
        })

    out = {
        "bgm_count": len(bgm_entries),
        "sfx_count": len(sfx_entries),
        "missing_sources": missing,
        "bgm": bgm_entries,
        "sfx": sfx_entries,
    }
    (REF_DATA / "audio_cue_catalog.json").write_text(json.dumps(out, indent=2))
    print(f"Wrote audio_cue_catalog.json (BGM={len(bgm_entries)}, SFX={len(sfx_entries)}, missing={len(missing)})")
    if missing:
        print("MISSING AUDIO SOURCES:", missing)
    return out


def main():
    REF_DATA.mkdir(parents=True, exist_ok=True)
    generate_ambience_and_swatches()
    generate_minimap_projection()
    generate_upgrades_keys_actors()
    generate_audio_catalog()


if __name__ == "__main__":
    main()
