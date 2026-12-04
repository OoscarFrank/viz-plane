#!/usr/bin/env python3
"""Packs the 3 parts into a Bambu Studio 3MF project.

Plate 1 "Black":  stand, filament 1
Plate 2 "Orange": frame, filament 2
Plate 3 "Black":  shell, filament 1
Global settings come from bambu_a1_petg.json: the stock Bambu Lab A1 0.4 / 0.20mm Standard /
Bambu PETG Basic project config, as Bambu Studio 02.09 saves it. Without it Bambu Studio treats
the file as coming from an old version and loads the geometry only.
The stand and the shell carry fast print settings (0.28 mm layers, 2 walls, 10% infill). The stand
gets 3 walls (its 6 mm leg nearly solid), 15% infill and 7 top layers (its back is a visible top surface).
Usage: python3 build_3mf.py <folder containing frame.3mf shell.3mf stand.3mf> [part ...]
With part names, only those parts are packed, into <first part>_bambu.3mf.
"""
import json, re, sys, zipfile
from pathlib import Path

SRC = Path(sys.argv[1] if len(sys.argv) > 1 else ".")
BED = 256.0                     # X1 / P1 / A1
STRIDE = BED * 1.2              # spacing between plates in Bambu Studio

# name, filament, plate, centre (x, y) on the plate, in mm
PARTS = [("stand", 1, 1, (128, 128)), ("frame", 2, 2, (128, 128)), ("shell", 1, 3, (128, 128))]
COLOURS = {1: "#000000", 2: "#EF6A1F"}   # filament 1 black, filament 2 orange
# filament 1 is the black Bambu PETG Matte: its profile differs from the PETG Basic template by
# these values (10 degrees cooler, twice the retraction); with the Basic ones it strings
MATTE = {"filament_settings_id": "Bambu PETG Matte @BBL A1", "filament_ids": "GFG03", "filament_density": "1.37",
         "filament_retraction_length": "0.8", "nozzle_temperature": "235", "nozzle_temperature_initial_layer": "235"}
FAST = {"layer_height": "0.28", "wall_loops": "2", "sparse_infill_density": "10%",
        "sparse_infill_pattern": "gyroid", "top_shell_layers": "3", "bottom_shell_layers": "3"}
# the stand's back is a visible top surface: 7 top layers over 15% infill, or the top skin sags between infill lines
SETTINGS = {"stand": {**FAST, "wall_loops": "3", "sparse_infill_density": "15%", "top_shell_layers": "7"}, "shell": FAST}
ONLY = sys.argv[2:]
if ONLY:
    PARTS = [(n, 1, 1, c) for n, _, _, c in PARTS if n in ONLY]   # one part, one filament
OUT = Path(__file__).with_name(f"{ONLY[0]}_bambu.3mf" if ONLY else "radar_enclosure_bambu.3mf")


def mesh(name):
    xml = zipfile.ZipFile(SRC / f"{name}.3mf").read("3D/3dmodel.model").decode()
    v = [tuple(map(float, m)) for m in re.findall(r'<vertex x="([^"]+)" y="([^"]+)" z="([^"]+)"', xml)]
    t = re.findall(r'<triangle v1="(\d+)" v2="(\d+)" v3="(\d+)"', xml)
    lo = [min(p[i] for p in v) for i in range(3)]
    hi = [max(p[i] for p in v) for i in range(3)]
    c = [(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, lo[2]]          # centred in X/Y, resting on Z=0
    return [(x - c[0], y - c[1], z - c[2]) for x, y, z in v], t, [hi[i] - lo[i] for i in range(3)]


objs, items, cfg_objs, plates = [], [], [], {}
for i, (name, fil, plate, (cx, cy)) in enumerate(PARTS, start=1):
    v, t, size = mesh(name)
    assert size[0] < BED - 4 and size[1] < BED - 4, name
    vs = "".join(f'<vertex x="{x:.4f}" y="{y:.4f}" z="{z:.4f}"/>' for x, y, z in v)
    ts = "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in t)
    objs.append(f'<object id="{i}" name="{name}" type="model"><mesh><vertices>{vs}</vertices><triangles>{ts}</triangles></mesh></object>')
    ox = (plate - 1) * STRIDE
    items.append(f'<item objectid="{i}" transform="1 0 0 0 1 0 0 0 1 {cx + ox:.3f} {cy:.3f} 0" printable="1"/>')
    cfg_objs.append(
        f'<object id="{i}"><metadata key="name" value="{name}"/><metadata key="extruder" value="{fil}"/>'
        + "".join(f'<metadata key="{k}" value="{v}"/>' for k, v in SETTINGS.get(name, {}).items()) +
        f'<part id="1" subtype="normal_part"><metadata key="name" value="{name}"/>'
        f'<metadata key="matrix" value="1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1"/><metadata key="extruder" value="{fil}"/></part></object>')
    plates.setdefault(plate, []).append(i)
    print(f"{name}: {size[0]:.1f} x {size[1]:.1f} x {size[2]:.1f} mm, plate {plate}, filament {fil}")

model = ('<?xml version="1.0" encoding="UTF-8"?>\n'
         '<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02" '
         'xmlns:BambuStudio="http://schemas.bambulab.com/package/2021">'
         '<metadata name="Application">BambuStudio-02.09.01.70</metadata>'
         '<metadata name="BambuStudio:3mfVersion">1</metadata>'
         '<metadata name="Title">Mulhouse-Basel radar: 7-inch enclosure</metadata>'
         f'<resources>{"".join(objs)}</resources><build>{"".join(items)}</build></model>')

names = {1: "Black: stand", 2: "Orange: frame", 3: "Black: shell"}
plate_xml = "".join(
    f'<plate><metadata key="plater_id" value="{p}"/><metadata key="plater_name" value="{names[p]}"/>'
    f'<metadata key="locked" value="false"/>'
    + "".join(f'<model_instance><metadata key="object_id" value="{o}"/><metadata key="instance_id" value="0"/>'
              f'<metadata key="identify_id" value="{100 + o}"/></model_instance>' for o in ids)
    + "</plate>" for p, ids in plates.items())
config = f'<?xml version="1.0" encoding="UTF-8"?>\n<config>{"".join(cfg_objs)}{plate_xml}</config>\n'

ctypes = ('<?xml version="1.0" encoding="UTF-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
          '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
          '<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>'
          '<Default Extension="config" ContentType="text/xml"/></Types>')
rels = ('<?xml version="1.0" encoding="UTF-8"?>\n<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Target="/3D/3dmodel.model" Id="rel-1" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>'
        '</Relationships>')

# project config: one entry per filament in every filament list
# keys of the Bambu filament profile: one value per filament
FILAMENT_KEYS = set("""
    activate_air_filtration additional_cooling_fan_speed additional_fan_full_speed_layer
    chamber_temperatures circle_compensation_speed close_additional_fan_first_x_layers
    close_fan_the_first_x_layers complete_print_exhaust_fan_speed cool_plate_temp
    cool_plate_temp_initial_layer cooling_perimeter_transition_distance cooling_slowdown_logic
    counter_coef_1 counter_coef_2 counter_coef_3 counter_limit_max counter_limit_min diameter_limit
    during_print_exhaust_fan_speed eng_plate_temp eng_plate_temp_initial_layer
    fan_cooling_layer_time fan_max_speed fan_min_speed filament_adaptive_volumetric_speed
    filament_adhesiveness_category filament_bridge_speed filament_change_length
    filament_change_length_nc filament_colour filament_colour_type filament_cooling_before_tower
    filament_cost filament_density filament_deretraction_speed
    filament_dev_chamber_drying_bed_temperature filament_dev_chamber_drying_time
    filament_dev_drying_cooling_temperature filament_diameter filament_diameter_map
    filament_enable_overhang_speed filament_end_gcode filament_extruder_compatibility
    filament_extruder_variant filament_flow_ratio filament_flush_temp filament_flush_temp_fast
    filament_flush_volumetric_speed filament_idle_travel_cooling_enabled filament_ids
    filament_is_mixed filament_is_support filament_long_retractions_when_cut filament_map
    filament_max_volumetric_speed filament_metal_stickiness filament_minimal_purge_on_wipe_tower
    filament_mixed_components filament_mixed_gradient filament_mixed_gradient_curve
    filament_mixed_gradient_per_part filament_mixed_gradient_range filament_mixed_sublayer_ratios
    filament_multi_colour filament_nozzle_map filament_overhang_1_4_speed
    filament_overhang_2_4_speed filament_overhang_3_4_speed filament_overhang_4_4_speed
    filament_overhang_totally_speed filament_pre_cooling_temperature
    filament_pre_cooling_temperature_nc filament_pre_heating_enabled
    filament_preheat_temperature_delta filament_prime_tower_speed_factor_curve filament_prime_volume
    filament_prime_volume_nc filament_printable filament_ramming_travel_time
    filament_ramming_travel_time_nc filament_ramming_volumetric_speed
    filament_ramming_volumetric_speed_nc filament_retract_before_wipe filament_retract_length_nc
    filament_retract_length_toolchange filament_retract_restart_extra
    filament_retract_restart_extra_toolchange filament_retract_when_changing_layer
    filament_retraction_distances_when_cut filament_retraction_length
    filament_retraction_minimum_travel filament_retraction_speed filament_scarf_gap
    filament_scarf_height filament_scarf_length filament_scarf_seam_type filament_self_index
    filament_settings_id filament_shrink filament_soluble filament_start_gcode
    filament_tower_interface_pre_extrusion_dist filament_tower_interface_pre_extrusion_length
    filament_tower_interface_print_temp filament_tower_interface_purge_volume
    filament_tower_ironing_area filament_type filament_velocity_adaptation_factor filament_vendor
    filament_volume_map filament_wipe filament_wipe_distance filament_z_hop filament_z_hop_types
    fins_extrude_safe_temp first_x_layer_fan_speed full_fan_speed_layer hole_coef_1 hole_coef_2
    hole_coef_3 hole_limit_max hole_limit_min hot_plate_temp hot_plate_temp_initial_layer
    impact_strength_z long_retractions_when_ec no_slow_down_for_cooling_on_outwalls
    nozzle_temperature nozzle_temperature_initial_layer nozzle_temperature_range_high
    nozzle_temperature_range_low overhang_fan_speed overhang_fan_threshold
    override_process_overhang_speed pre_start_fan_time reduce_fan_stop_start_freq
    required_nozzle_HRC retraction_distances_when_ec slow_down_for_layer_cooling
    slow_down_layer_time slow_down_min_speed supertack_plate_temp supertack_plate_temp_initial_layer
    temperature_vitrification textured_plate_temp textured_plate_temp_initial_layer
    volumetric_speed_coefficients
""".split())
TEMPLATE = json.loads(Path(__file__).with_name("bambu_a1_petg.json").read_text())
n_fil = max(f for _, f, _, _ in PARTS)
project = {}
for k, v in TEMPLATE.items():
    if k in FILAMENT_KEYS:
        v = v * n_fil
    project[k] = v
project["filament_colour"] = [COLOURS[i] for i in range(1, n_fil + 1)]
for k, v in MATTE.items():
    project[k][0] = v
project["filament_map"] = ["1"] * n_fil
project["flush_volumes_matrix"] = ["0" if i == j else "300" for i in range(n_fil) for j in range(n_fil)]
project["flush_volumes_vector"] = ["140", "140"] * n_fil

with zipfile.ZipFile(OUT, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("[Content_Types].xml", ctypes)
    z.writestr("_rels/.rels", rels)
    z.writestr("3D/3dmodel.model", model)
    z.writestr("Metadata/model_settings.config", config)
    z.writestr("Metadata/project_settings.config", json.dumps(project, indent=4))
print("written:", OUT)
