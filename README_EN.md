# HybridCompass

<p align="center">
  <a href="README.md">🇨🇳 简体中文</a> ｜ <b>🇬🇧 English</b>
</p>

> **How fast can physical hardware manufacturing ship with AI — and how should humans and AI actually collaborate?**
>
> A marine-grade **dual-antenna L1+L5 carrier-phase satellite compass + 9-axis tilt-compensated magnetic compass** hybrid heading system (target single-board BOM **`< $50 USD`**, core mainboard only — excluding the production-side non-magnetic motorized test rig), and an open-source field experiment on **AI-accelerated hardware delivery & human–AI collaboration**.

[![Hardware](https://img.shields.io/badge/PCB-v1.0.1%20(ERC%3D0%20%7C%20DRC%3D0)-brightgreen)](#4-core-technical-specifications)
[![Mechanical](https://img.shields.io/badge/Test%20Jig-v4.0%20(Non--Magnetic)-blue)](#2-non-magnetic-motorized-benchmark-test-jig-mechanical--v40)
[![Firmware](https://img.shields.io/badge/Firmware-ESP32--S3%20(In%20Progress)-orange)](#6-open-experiment-roadmap)
[![Open Experiment](https://img.shields.io/badge/Open%20Experiment-Build%20in%20Public-purple)](#7-join-the-experiment)

---

## 1. Why This Project Exists: Exploring AI-Accelerated Hardware Delivery

AI has already transformed software speed — but in **physical manufacturing**, where every mistake costs real silicon, real tooling, and real sea trials, how fast can a single engineer + AI squad actually deliver a working hardware product? Which tasks can be delegated to AI, and where must humans stay firmly in the loop?

Drawing on years of hands-on marine electronics engineering, I teamed up with AI across PCB design, mechanical CAD, industrial design, firmware, and market research to run **two open-source real-world delivery experiments**:

1. **Experiment #1 (This Repo · Deep Physical-World Interaction) — `HybridCompass` Marine Hybrid Heading Sensor**
   - Commercial NMEA 2000 satellite compasses (Furuno SCX-20, Garmin MSC 10, Simrad HS65/HS75) cost **`$1,100 – $2,800`**, while budget solid-state magnetic compasses suffer endlessly from steel hulls, inverters, brushless thrusters, and endless circle-calibration loops.
   - We are compressing **dual-frequency dual-antenna true-north heading + 9-axis bridge-occlusion holdover + isolated marine buses** into a **`< $50 USD`** single-board BOM (excluding the production/R&D-only calibration test rig), testing how humans and AI collaborate when facing RF interference, 3 kV isolation, non-magnetic tolerances, and violent yaw dynamics.
2. **Experiment #2 (Upcoming · Pure Data Pipeline) — `NMEA 2000 ⇄ NMEA 0183` Protocol Converter**
   - A lightweight, pure-logic project to benchmark how fast one engineer + AI can ship in a clean embedded data workflow.

---

## 2. Human vs. AI Ledger (Live Engineering Reality)

We neither worship AI nor romanticize humans. At every milestone, we transparently log **what AI nailed** and **where human judgment saved the hardware from becoming a brick**:

| Phase | 🤖 What AI Delivered | 🧑 Where Human Judgment Saved the Day (AI's Physical Blind Spots) |
| :--- | :--- | :--- |
| **Hardware & PCB (`v1.0.1`)** | Schematics, parameterized 2-layer `100×86 mm` layout, 3 kV isolation zones, automated JLCPCB BOM/CPL scripts — passing `ERC=0 / DRC=0`. | **Caught two board-killers before fab** (see [`HC-001`](HARDWARE_CHANGES.md)): in-stock `TJA1051T/3` requires `Pin 5 (VIO)` tied to `5V` (left floating by AI → dead CAN bus), and substituting `ISO7721FDR` (default-low fail-safe) would lock the marine bus on power loss. |
| **Non-Magnetic Test Rig (`v4.0`)** | FreeCAD parametric modeling of 14 single-solid hollowed parts, zero-interference rotation verification, and an interactive 1:1 WebGL 3D exploded guide. | **Enforced physical magnetic redlines** (see [`MC-001`](MECHANICAL_CHANGES.md)): rejected steel-core PU belts in favor of fiberglass-core `2GT` belts, dual `6808` POM/glass-ball bearings, and an `830 mm` remote shielded stepper drive keeping stray field **`< 0.15 mG`** at the magnetometer. |
| **GNSS Bench Verification (`TAU1201 → LC29H(AA)`)** | Selected low-cost dual-band `TAU1201` on paper specs; probed live over UART packet-by-packet and reverse-engineered undocumented baseband frames `0x02 0x57` & `0x01 0x30`. | **Caught real-hardware firmware lock-down & pivoted fast**: live testing on `COM5` (`HD8040D` / firmware `3.1509.dcaae6`) proved factory firmware **blocks all standard RTCM 3.3 MSM output** (`ACK-NAK`), while the unlocked private frame `02/57` **only provides `[0, 1)` fractional carrier phase without continuous full-cycle ADR counts**. Cut losses immediately—no waiting for NDA custom firmware or hacking proprietary frames—and leveraged our pin-compatible PCB footprint to switch to **`LC29H(AA)`**, which natively outputs full-cycle RTCM MSM7 + broadcast ephemerides. |
| **Market & ICP (`MKT-01`)** | Global competitor pricing scan, marine/USV forum pain-point synthesis, and initial overseas + domestic lead list. | **Defined the `$200–$450` whitespace & safety redline**: locked strict firmware rules forbidding magnetic heading from ever masquerading as true heading (`HDT`) without a valid RTK Fix. |

> **Takeaway so far**: AI excels at looking "perfect inside the rules." **Only humans feel the hidden cost of physical reality, decide what is worth building, and own the consequences.**

---

## 3. Exterior Design Evolution — Vote on BOTH the Route & Final Style!

With `PCB v1.0.1` (`100 × 86 mm`) and `Test Jig v4.0` locked, our industrial design has gone through three clear stages:

### 1. Three Initial Form Factors: Scheme A / Scheme B / Scheme C
We started with three marine mounting architectures (**Scheme A Split Black-Box** / **Scheme B Integrated Dual-Antenna Bar** / **Scheme C Matching 3-Piece Kit**):

| Scheme A · Split Black-Box | Scheme B · Integrated Dual-Antenna Bar | Scheme C · Matching 3-Piece Kit |
| :---: | :---: | :---: |
| ![Scheme A](images/design/scheme_a_blackbox.jpg) | ![Scheme B](images/design/scheme_b_integrated_bar.jpg) | ![Scheme C](images/design/scheme_c_kit.jpg) |

### 2. Preliminary Route B → Engineering & Cost Pivot to Route 3 Shared-Mold (`Scheme Y`)
After initially choosing Route B, we first explored a modular **"360° Disc Core + Drop-On Sleeve" (`Scheme B-v2`)**; weighing tooling cost, IP68 saltwater sealing, and wave balance, we pivoted to **Route 3 (`Scheme Y` · Dual 100% Shared-Mold Pods + Centered Hollow Bridge Rail)**:

| Early Modular Concept (`Scheme B-v2`) | Pivot to Route 3 Shared-Mold (`Scheme Y`) |
| :---: | :---: |
| ![Scheme B-v2 Modular](images/design/scheme_b_v2_drop_on_sleeve.jpg) | ![Route 3 Scheme Y](images/design/route3_scheme_y_bridge_rail.jpg) |

**💡 Why Route 3 (`Scheme Y`) Wins from a Market & Buyer Perspective:**
- **1. Buy It Standalone as an Affordable Electronic Magnetic Compass**: The core pod is a complete, IP68-sealed standalone unit (9-axis tilt-compensated compass + isolated NMEA 2000/0183 + Wi-Fi console). Boaters on a budget don't have to pay upfront for a full dual-antenna satellite rig — buy one pod at a fraction of the price and get on the water immediately.
- **2. Upgrade Anytime to a Full Satellite Compass — Zero Wasted Hardware**: With legacy marine brands, if you buy a `$500` magnetic compass first and later upgrade to a `$1,100+` satellite compass for radar/autopilot, your old sensor goes straight into the junk bin. With Route 3, **nothing is thrown away** — add the matching 2nd pod + bridge rail (or M8 extension cable) anytime and plug-and-play upgrade into a full dual-frequency L1+L5 satellite + 9-axis hybrid compass!

### 3. 12 Shared-Mold Styles Explored → Current Preliminary Pick: `⭐ Y3`
Under the Route 3 shared-mold architecture, we explored **12 distinct styles** (**Y1–Y6** & **P-H3 Y5-A / S1–S5**) and currently lean toward **`Y3` (Stealth Hydrofoil Blade-Wing)**:

<p align="center">
  <img src="images/design/style_y3_stealth_hydrofoil.jpg" alt="Style Y3 Stealth Hydrofoil Blade-Wing" width="760"/>
</p>

> 📖 **Explore all 20 high-res renders & full trade-off comparisons (Routes 1/2/3 & all 12 styles)**:
> 👉 **[Read the Full Exterior Design & Community Vote Gallery (`ENCLOSURE_DESIGN_EN.md`)](ENCLOSURE_DESIGN_EN.md)**
>
> 🗳️ **Both the structural route AND the final styling are open for voting!** Drop your pick in [**GitHub Discussions**](https://github.com/MasterLivens/HybridCompass/discussions) (e.g., *"Route 3 + Y3"*, *"Route 3 + S3"*, or *"Scheme A split box"*) — the top-voted combination goes into FreeCAD 1:1 modeling first!

---

## 4. Core Technical Specifications

| Hybrid Compass Mainboard (`PCB v1.0.1`) | Non-Magnetic Motorized Test Rig (`Test Jig v4.0`) |
| :---: | :---: |
| ![PCB 3D Iso](hardware/LowPriceCompass_3D_Iso.png) | ![Test Jig v4.0 Iso](mechanical/Jig_Render_1_Full_Assembly_Iso.png) |

> For downstream engineering or manufacturing, treat [`HARDWARE_CHANGES.md`](HARDWARE_CHANGES.md) (`PCB v1.0.1`) and [`MECHANICAL_CHANGES.md`](MECHANICAL_CHANGES.md) (`Test Jig v4.0`) as the single source of truth.

### 1. Hybrid Compass Mainboard (`hardware/` · `PCB v1.0.1`)
- **MCU & Zero-Lock-In Web UI**: `ESP32-S3-WROOM-1-N16R8` (Dual-core 240 MHz, 8 MB Octal PSRAM, 16 MB Flash). Built-in Wi-Fi Web Console lets you configure baseline length, bow offset, monitor RTK/magnetic status, trigger degaussing, and run OTA updates from any phone browser — **no proprietary brand MFD required** — plus wireless NMEA 0183 broadcast.
- **Dual-Frequency Dual-Antenna GNSS**: Industry-standard `12.2 × 16.0 mm` 24-pin LCC footprint supporting two build modes — **Primary Budget Mode**: `2× Quectel LC29H(AA)` (no on-board RTK engine, lowest cost, yet natively supports `$PAIR432,1*22` / `$PAIR436,1*26` for full-cycle RTCM 3.3 MSM7 carrier-phase observations + broadcast ephemerides, solved on `ESP32-S3`); **No-Solver Upgrade Mode**: `2× Quectel LC29H(EA)` (on-board moving-baseline RTCM outputting native `$PQTMTAR`). Independent active antenna bias tees with polyfuse protection, plus internal `U.FL` pads for waterproof bulkhead routing.

> **🩸 Real-World Hardware Pitfall: Why We Switched from `TAU1201` to `LC29H(AA)`**
> To push BOM cost as low as possible, we originally bought two dual-band **`TAU1201`** modules (Allystar `HD8040D`) for breadboard verification—and ran head-first into four classic "invisible-on-the-datasheet" firmware traps over live UART:
> 1. **Standard RTCM 3.3 output is locked out in factory firmware**: Sending enable commands for `RTCM 1074/1077/1124/1127/1005/4065` to our live `TAU1201` (`HD8040D.00523ee4`, standard firmware `3.1509.dcaae6`) returned **`ACK-NAK`** across the board. Getting standard raw observations requires NDA/custom factory firmware—a non-starter for an open-source hardware project anyone can replicate.
> 2. **Undocumented baseband frame lacks continuous full-cycle carrier phase (ADR)**: Although `F1 D9 02 01 01 00 01 05 12` unlocked the undocumented tracking frame `0x02 0x57`, binary unpacking showed it **only gives `[0, 1)` fractional cycles (`carr_frac`) and NCO frequency—no continuous integer cycle counter (ADR)** like RTCM MSM7.
> 3. **Missing ADR cripples marine occlusion & filtering robustness**: Without continuous full-cycle phase, you cannot run **multi-epoch Hold-Ambiguity** or wide-lane smoothing—every epoch must re-search from scratch. Under mast shading or low-SNR conditions with fewer common satellites, single-epoch search easily jumps to false peaks, on top of inter-board clock-offset and L1 half-cycle ambiguity headaches.
> 4. **Zero `RTKLIB` cross-check compatibility**: Proprietary non-standard frames cannot be piped straight into `RTKLIB` to validate algorithm baselines, severely slowing down debugging and verification.
>
> **Why `LC29H(AA)` is the clean drop-in fix:**
> - **Native full-cycle RTCM MSM7 + broadcast ephemerides**: Even though `LC29H(AA)` is the cheapest non-RTK variant, Quectel's standard factory firmware exposes `$PAIR432,1*22` (**RTCM 3.3 MSM7**: GPS `1077` / GLO `1087` / GAL `1097` / BDS `1127` with full-cycle carrier phase) and `$PAIR436,1*26` (broadcast ephemerides `1019/1020/1042/1044/1046`) out of the box—ready for both `RTKLIB` cross-validation and our on-chip multi-epoch EKF heading solver.
> - **Zero PCB respin**: Our `PCB v1.0.1` footprints and `1PPS` jumpers (`R12 / R14`) were designed for `LC29H` pin compatibility from day one—swap the module directly with no board changes. *(Sourcing tip: when buying `LC29H(AA)` from third-party sellers, confirm it ships with standard Quectel factory firmware and not a custom OEM build with `$PAIR432` stripped out.)*
- **9-Axis IMU + Ultra-Low-Noise Magnetometer**: `LSM6DS3TR-C` 6-axis IMU + `MMC5983MA` 3-axis AMR magnetometer (with periodic `SET/RESET` degaussing & offset cancellation) for seamless heading holdover under bridges or canopy occlusion; also exposes `J9` header for optional `BNO085` prototyping.
- **Galvanically Isolated Marine Industrial Buses**:
  - **Isolated NMEA 2000 (CAN)**: `ISO7721DR` + `B0505S-1WR3` + `TJA1051T/3` + `PESD2CAN` ESD/surge protection (`PGN 127250` Vessel Heading, targeting `10–20 Hz` for autopilot & MARPA).
  - **Isolated NMEA 0183 (RS-422)**: Full-duplex isolated differential output (`HDT` / `HDM` / `ROT`, configurable `4800 / 38400 bps`, up to `10 Hz`).
- **Wide Marine Power Input**: `9V – 36V DC` with reverse-polarity protection, TVS surge clamping, polyfuse, high-efficiency buck converter, and onboard supply voltage telemetry.

### 2. Non-Magnetic Motorized Benchmark Test Jig (`mechanical/` · `Test Jig v4.0`)
- **4-Step Rigid Baselines**: Pin-locked `0.30 m / 0.50 m / 0.80 m / 1.00 m` dual-antenna baseline with `Ø121 mm` open-bottom antenna pods and flush `Ø120×2 mm` aluminum choke discs.
- **Dual-Mode (Manual 5° Indexing + Remote Motorized Dynamics)**:
  - **Manual Mode**: `8 mm` cast acrylic 72-hole (`5°` step) dial + quick-swap `0° / 15° / 30°` tilt saddles.
  - **Motorized Slow/Fast Mode**: Dual `6808` POM/glass-ball non-magnetic bearings + `Ø26 mm` hollow slip-free cable shaft + `829.4 mm` remote magnetically shielded stepper station (`6:1` fiberglass-core `2GT` belt, `< 0.15 mG` residual field) + optical `0.00°` homing switch — testing both **`1°–10°/s` slow magnetic calibration sweeps** and **`30°–180°/s` violent yaw dynamics**.
- **Co-Axial Reference Benchmarking**: Side-by-side rigid rotation against a golden reference (`UM982` or commercial compass), or center-axis `Y=0` quick-swap (`< 0.02°` mechanical repeatability).
- **Interactive 3D Web Guide**: Open [`mechanical/compass_test_3d_guide.html`](mechanical/compass_test_3d_guide.html) directly in your browser for an 8-layer exploded view and test workflow simulation.

---

## 5. Repository Structure

```text
HybridCompass/
├── README.md                     # Chinese README
├── README_EN.md                  # English README (this file)
├── HARDWARE_CHANGES.md           # Authoritative Hardware Contract (PCB v1.0.1)
├── MECHANICAL_CHANGES.md         # Authoritative Mechanical Contract (Test Jig v4.0 & Enclosure MCRs)
├── hardware/                     # KiCad 10.0 schematics, 100×86mm PCB, JLCPCB Gerber/BOM/CPL
├── mechanical/                   # FreeCAD 1.1 Test Jig v4.0, DXF, STL, STEP & 3D HTML guide
├── firmware/                     # ESP32-S3 dual-antenna carrier-phase + 9-axis EKF firmware (WIP)
├── marketing/                    # Competitor/pain-point research, lead list & Build-in-Public plans
├── images/                       # Enclosure concept renders & visual assets
└── datasheet/                    # Key component datasheets
```

---

## 6. Open Experiment Roadmap

- [x] **Phase 1: Hardware Baseline Locked** — `PCB v1.0.1` schematics, 2-layer layout, 3 kV isolation & verified JLCPCB BOM (`ERC=0, DRC=0`)
- [x] **Phase 2: Non-Magnetic Test Rig Locked** — `Test Jig v4.0` motorized slow/fast rig with zero-interference CAD verification
- [x] **Phase 3: Market & Pain-Point Research** — Global competitor pricing map, top 5 marine/USV pain points & early adopter shortlist
- [ ] **Phase 4: First Fab & Smoke Test** — JLCPCB PCBA bring-up, `9–36V` cranking brownout test, dual GNSS & isolated bus validation
- [ ] **Phase 5: Fusion Firmware & Web UI** — `LC29H(AA)` RTCM MSM7 carrier-phase solver / `LC29H(EA)` direct dual-mode heading, 9-axis EKF bridge holdover, `10–20 Hz` N2K/0183 & Wi-Fi console
- [ ] **Phase 6: 180°/s Rig Benchmark, Enclosure & Sea Trials** — Dynamic lag vs. `UM982`, strong-magnet torture test, top-voted `Enclosure v1.0` & on-water testing

---

## 7. Join the Experiment

This is more than an open-source circuit board — it is a public test of how **an individual engineer + AI squad** can build real-world hardware together with a global community:

- 🔧 **Hardware, Embedded & Mechanical Engineers**: Audit [`hardware/`](hardware/) and [`mechanical/`](mechanical/) and **open an Issue/PR to roast our design** — catching a real board-killer bug saves everyone a full fab spin.
- ⛵ **Sailors, Boaters & USV Developers**: Vote for the **enclosure route & 12 styles** in [**GitHub Discussions**](https://github.com/MasterLivens/HybridCompass/discussions), share the wildest magnetic interference or bridge-dropout nightmare you've hit on the water, or sign up as an early beta sea-tester.
- 🌍 **Builders Rethinking the Human Role in the AI Era**: **Star & Watch** this repo to follow every win, every hardware failure, and every Human-vs-AI lesson learned in the open.

---

## 8. Safety & Engineering Redlines

- **Zero Ferrous Fasteners**: Never use steel, carbon steel, or work-hardened magnetic stainless screws in the test rig or enclosure. Strictly use **PA66 nylon** or **H62 non-magnetic brass / POM**, strip any factory magnets from active GNSS antenna bases, and never use steel-core timing belts.
- **Never Fake True Heading (`HDT`)**: When magnetic variation is unconfigured or dual-antenna carrier-phase ambiguity is not fixed (`Float`/`Single`), firmware must **never** masquerade magnetic heading as true heading (`HDT`).
- **Disclaimer**: This is an open-source experimental hardware/firmware prototype, **not an IMO SOLAS / CCS type-approved commercial marine instrument**. Never rely on an uncalibrated prototype as your sole means of navigation.

---

## 9. Follow the Journey

Follow me on X (Twitter) at **[`@masterlivens`](https://x.com/masterlivens)** — I share real-time build updates, hardware wins & failures, and ongoing thoughts on AI-accelerated physical manufacturing and human–AI collaboration. Come say hi and share your ideas!
