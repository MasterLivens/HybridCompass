# HybridCompass Exterior Design Evolution & Community Vote

<p align="center">
  <a href="ENCLOSURE_DESIGN.md">🇨🇳 简体中文</a> ｜ <b>🇬🇧 English</b> ｜ <a href="README_EN.md">⬅️ Back to Main README</a>
</p>

> Below is the complete exterior design evolution of HybridCompass — from **3 initial form factors (A / B / C)** → **early modular Scheme B docking** → **engineering & tooling trade-offs leading to Route 3 Shared-Mold (Scheme Y)** → **12 industrial style explorations (preliminary pick: `Y3`)**. Welcome to share your thoughts and discuss — **both the structural route AND the final styling are open for your vote!**

---

## 1. Starting Point: Three Initial Structural Concepts (A / B / C)

All concepts share a unified **"Professional Marine × Modern Minimalist Yacht"** CMF language (UV-resistant ceramic marine-white ASA + slate-gray EPDM/ASA bumper skirt + glacier-silver accent + international marine-orange `BOW ↑` reference + 100% non-magnetic fasteners), engineered around our `100.0 × 86.0 mm` PCB:

| Scheme A · Split Marine Black-Box | Scheme B · Integrated Dual-Antenna Bar | Scheme C · Matching 3-Piece Kit |
| :---: | :---: | :---: |
| ![Scheme A](images/design/scheme_a_blackbox.jpg) | ![Scheme B](images/design/scheme_b_integrated_bar.jpg) | ![Scheme C](images/design/scheme_c_kit.jpg) |
| **Pitch**: Sleek below-deck black box; mount two external GNSS antennas `0.5–2.0 m` apart for maximum heading accuracy | **Pitch**: Furuno SCX-20 style all-in-one deck bar; PCB + dual antennas sealed inside one aerodynamic waterproof body, single cable drop | **Pitch**: Scheme A's engineering edge + Scheme B's premium look — matching streamlined white domes for the two external antennas |
| **Strength**: Zero PCB changes, lowest 3D-print/tooling cost, highest baseline accuracy | **Strength**: Flagship aesthetics, cleanest 1-cable deck installation | **Strength**: Best balance of long-baseline accuracy, cost, and cohesive branding |

---

## 2. Preliminary Route Choice (Scheme B) & Early Modular Concept

Between A, B, and C, we initially leaned toward **Scheme B (all-in-one outdoor bar)** for its clean single-cable installation.

Our first deep dive explored a **modular "Standalone Core + Drop-On Sleeve" concept (`Scheme B-v2`)**:
- The core unit is a **360° circular yacht disc** (usable standalone as a single-GNSS + 9-axis compass);
- The 2nd GNSS chip (`U3`) and antenna live inside a **360° Drop-On Sleeve extension wing**, mating via an **8-pin IP67 waterproof Pogo-Pin interface** (zero fragile RF blind-mate connectors!) to form a full dual-antenna satellite compass.

| 360° Disc Core + Drop-On Sleeve (3 States) | 360° Sleeve & 8-Pin IP67 Pogo-Pin Detail |
| :---: | :---: |
| ![B-v2 Three States](images/design/scheme_b_v2_drop_on_sleeve.jpg) | ![B-v2 Docking Detail](images/design/scheme_b_v2_docking_exploded.jpg) |

---

## 3. Engineering & Cost Reality Check: Pivoting to Route 3 Shared-Mold (Scheme Y)

While the drop-on modular sleeve looked awesome, real-world marine manufacturing exposed three harsh trade-offs: **① complex 3D shell-over-shell tooling costs & tight mating tolerances; ② saltwater entrapment in the seam gap; ③ cantilevered bending moment in heavy chop.**

We compared three final evolutions of Route B side-by-side:

| Route 1 · Scheme B-v4 (Deep-Wrap Overshell) | Route 2 · Scheme X (Bottom M8 + Hidden Keel) | Route 3 · Scheme Y (Dual Independent Pods + Center Bridge Rail · Shared Mold) |
| :---: | :---: | :---: |
| ![Route 1 B-v4](images/design/route1_b_v4_deep_wrap.jpg) | ![Route 2 Scheme X](images/design/route2_scheme_x_m8_keel.jpg) | ![Route 3 Scheme Y](images/design/route3_scheme_y_bridge_rail.jpg) |
| Most seamless sculpted silhouette, but expensive dual-curve tooling & salt-trap risk | 100% hole-free top, marine IP68 M8 bottom ports; detach keel to run a 2m split cable | **Zero shell-over-shell! Front & rear pods share 100% identical molds on a centered hollow bridge rail** |

### Why We Preliminarily Selected Route 3 (Scheme Y · Shared Mold)

**Engineering & Cost Advantages:**
1. **Cuts Tooling Cost in Half**: Both front and rear pods **share the exact same mold**, eliminating complex mating tolerances and saltwater seam traps.
2. **Dead-Center Balance**: The `1"-14` pole mount sits right in the middle of the hollow bridge rail — zero off-center leverage in heavy waves, with all cables hidden inside the rail.
3. **Flexible Baselines**: Swap only the rail length (`300 mm / 500 mm / 800 mm`), or remove the rail entirely and connect a 2 m M8 marine extension cable for survey-grade long-baseline accuracy.

**Market & Buyer Advantages:**
1. **Buy Standalone as a Much Cheaper Magnetic Compass**: The core pod works completely on its own as an IP68 9-axis tilt-compensated electronic compass with isolated NMEA 2000/0183 — drastically lowering the entry price for budget-conscious boaters.
2. **Upgrade Anytime into a Full Satellite Compass**: Your initial investment is never wasted. Whenever you need true-north heading, radar overlay, or immunity from magnetic interference, simply add the 2nd shared-mold pod + bridge rail (or extension cable) to upgrade seamlessly into a full dual-antenna satellite compass.

---

## 4. Two Complete Style Galleries Under Route 3 (Shared Mold)

Locked onto the Route 3 shared-mold architecture, we explored **12 distinct industrial styles** across two galleries:

### Gallery A: Y1 – Y6 Non-Circular Shared-Mold Showcase (`Scheme Y1–Y6`)

| **Y1 · Yacht Bow Aero-Wedge** | **Y2 · Chamfered Octagon** | **⭐ Y3 · Stealth Hydrofoil Blade-Wing (Current Pick)** |
| :---: | :---: | :---: |
| ![Y1](images/design/style_y1_aero_wedge.jpg) | ![Y2](images/design/style_y2_octagon.jpg) | ![Y3](images/design/style_y3_stealth_hydrofoil.jpg) |
| Sleek wave-piercing wedge, shared-mold ready | Rugged architectural facets, tightest PCB fit & easiest tooling | **Superyacht hydrofoil blade aesthetics, iconic silhouette, shared-mold ready** |

| **Y4 · Manta Fluid Wing** | **Y5 · Starship Faceted Shuttle** | **Y6 · Floating Canopy Yacht** |
| :---: | :---: | :---: |
| ![Y4](images/design/style_y4_manta_wing.jpg) | ![Y5](images/design/style_y5_starship.jpg) | ![Y6](images/design/style_y6_floating_canopy.jpg) |
| Biomimetic fluid curves, higher surfacing complexity | Bold faceted shuttle, roomy PCB bay & mold-friendly | Two-tier floating canopy, clean lower waterproof bay |

---

### Gallery B: P-H3 Six Industrial Style Explorations (`Y5-A` & `S1–S5`)

| **Y5-A · Starship Tandem** | **S1 · Floating Canopy** | **S2 · Nordic Minimal** |
| :---: | :---: | :---: |
| ![Y5-A](images/design/ph3_y5a_starship.png) | ![S1](images/design/ph3_s1_floating_canopy.png) | ![S2](images/design/ph3_s2_nordic_minimal.png) |

| **S3 · Racing Carbon Foil** | **S4 · Tactical Exo-Frame** | **S5 · Biomimetic Hydro-Fin** |
| :---: | :---: | :---: |
| ![S3](images/design/ph3_s3_racing_carbon.png) | ![S4](images/design/ph3_s4_tactical_exo.png) | ![S5](images/design/ph3_s5_biomimetic_fin.png) |

---

## 5. 🗳️ Community Vote: Pick Both the Route AND the Style!

Our current preliminary choice is **`Route 3 (Scheme Y · Shared Mold)` + `Style Y3 (Stealth Hydrofoil Blade-Wing)`** — **but nothing is locked until the community weighs in:**

1. **Vote 1 — Structural Route**: Which architecture fits your real-world boat or USV best?
   - `Scheme A` (Split Black-Box, lowest cost)
   - `Scheme C` (Split Box + Matching Dual-Dome Kit)
   - `Route 1 / B-v2/v4` (Modular Drop-On / Deep-Wrap Overshell)
   - `Route 2 / Scheme X` (Bottom M8 + Hidden Keel)
   - `Route 3 / Scheme Y` (Dual Shared-Mold Pods + Center Bridge Rail — **Current Pick**)
2. **Vote 2 — Final Styling (under Route 3)**: Which look do you want on your mast, hardtop, or USV?
   - **`Y3`** (Current Pick) / `Y1` / `Y2` / `Y4` / `Y5` / `Y6` / `Y5-A` / `S1` / `S2` / `S3` / `S4` / `S5`

👉 **Cast your vote in [GitHub Discussions](https://github.com/MasterLivens/HybridCompass/discussions)** (e.g., *"Route 3 + Y3, 350mm baseline"* or *"Scheme A, I just want the cheapest cabin box"*). Your votes directly determine what we model in FreeCAD 1:1 for `Enclosure v1.0`!
