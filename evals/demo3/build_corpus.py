#!/usr/bin/env python3
"""Build a deterministic synthetic multi-document corpus with planted contradictions.

Clean-room: all documents are generated here. Ground truth is preserved by
construction in ground_truth.json (contradiction pairs + singleton claims).
"""
from __future__ import annotations
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent / "corpus"
DOCS = {
    "DOC-01.md": ("Halcyon Station - Power Subsystem Policy", [
        "Section 2.1: Primary bus voltage for Halcyon Station shall be 480 VDC nominal.",
        "Section 2.4: Battery reserve must maintain at least 72 hours of critical load.",
        "Section 3.2: Main breaker clearing time shall not exceed 120 milliseconds.",
    ]),
    "DOC-02.md": ("Halcyon Station - Updated Power Subsystem Policy", [
        "Section 2.1: Primary bus voltage for Halcyon Station shall be 400 VDC nominal.",
        "Section 2.4: Battery reserve must maintain at least 72 hours of critical load.",
        "Section 3.2: Main breaker clearing time shall not exceed 120 milliseconds.",
    ]),
    "DOC-03.md": ("Helios Array - Thermal Control Manual", [
        "Radiator loop coolant outlet temperature shall be maintained at 22 degrees Celsius.",
        "Thermal emergency shutdown triggers if inlet temperature exceeds 45 degrees Celsius.",
        "Redundant pump flow rate minimum is 18 liters per minute.",
    ]),
    "DOC-04.md": ("Helios Array - Thermal Control Addendum", [
        "Radiator loop coolant outlet temperature shall be maintained at 28 degrees Celsius.",
        "Thermal emergency shutdown triggers if inlet temperature exceeds 45 degrees Celsius.",
        "Redundant pump flow rate minimum is 18 liters per minute.",
    ]),
    "DOC-05.md": ("Docking Bay Operations Handbook", [
        "Maximum approach speed for crewed vessels inside the 50-meter perimeter is 0.10 meters per second.",
        "Docking clamps engage only after hard-capture confirmation from the bridge.",
        "Pre-docking leak checks are mandatory within 30 minutes of arrival.",
    ]),
    "DOC-06.md": ("Docking Bay Operations Revision C", [
        "Maximum approach speed for crewed vessels inside the 50-meter perimeter is 0.25 meters per second.",
        "Docking clamps engage only after hard-capture confirmation from the bridge.",
        "Pre-docking leak checks are mandatory within 30 minutes of arrival.",
    ]),
    "DOC-07.md": ("Water Reclamation Plant - Maintenance Schedule", [
        "Membrane cartridge replacement interval is 180 days of continuous operation.",
        "Brine discharge salinity limit is 42 parts per thousand.",
        "Reservoir disinfectant residual must remain between 0.2 and 0.5 milligrams per liter.",
    ]),
    "DOC-08.md": ("Water Reclamation Plant - Engineering Change Notice", [
        "Membrane cartridge replacement interval is 120 days of continuous operation.",
        "Brine discharge salinity limit is 42 parts per thousand.",
        "Reservoir disinfectant residual must remain between 0.2 and 0.5 milligrams per liter.",
    ]),
    "DOC-09.md": ("Communications Relay Standards", [
        "Emergency beacon frequency is 406.0 megahertz.",
        "Relay handover timeout is 15 seconds.",
        "Command uplink encryption uses AES-256 in GCM mode.",
    ]),
    "DOC-10.md": ("Communications Relay Standards - Errata", [
        "Emergency beacon frequency is 421.0 megahertz.",
        "Relay handover timeout is 15 seconds.",
        "Command uplink encryption uses AES-256 in GCM mode.",
    ]),
    "DOC-11.md": ("Crew Air Quality Directive", [
        "Carbon dioxide partial pressure shall not exceed 4.0 millimeters of mercury.",
        "Oxygen partial pressure operating range is 150 to 210 millimeters of mercury.",
        "Air filter replacement occurs every 90 days.",
    ]),
    "DOC-12.md": ("Crew Air Quality Directive - Update 2", [
        "Carbon dioxide partial pressure shall not exceed 5.5 millimeters of mercury.",
        "Oxygen partial pressure operating range is 150 to 210 millimeters of mercury.",
        "Air filter replacement occurs every 90 days.",
    ]),
    "DOC-13.md": ("Navigation Star Tracker Spec", [
        "Star tracker catalog includes 4,512 reference stars.",
        "Attitude update rate is 5 hertz nominal.",
        "Sun exclusion angle is 35 degrees.",
    ]),
    "DOC-14.md": ("Navigation Star Tracker Spec - Revision B", [
        "Star tracker catalog includes 5,204 reference stars.",
        "Attitude update rate is 5 hertz nominal.",
        "Sun exclusion angle is 35 degrees.",
    ]),
    "DOC-15.md": ("Waste Heat Recovery Note", [
        "Waste heat recovery loop efficiency is rated at 62 percent at full load.",
        "Secondary loop operating pressure is 3.5 bar.",
    ]),
    "DOC-16.md": ("Waste Heat Recovery Note - Revised Rating", [
        "Waste heat recovery loop efficiency is rated at 55 percent at full load.",
        "Secondary loop operating pressure is 3.5 bar.",
    ]),
    "DOC-17.md": ("Crew Medical Supply Manifest", [
        "Trauma kit expiry interval is 24 months from sterilization date.",
        "Onboard pharmacy temperature range is 15 to 25 degrees Celsius.",
    ]),
    "DOC-18.md": ("Crew Medical Supply Manifest - Amendment", [
        "Trauma kit expiry interval is 18 months from sterilization date.",
        "Onboard pharmacy temperature range is 15 to 25 degrees Celsius.",
    ]),
    "DOC-19.md": ("Structural Inspection Interval Memo", [
        "External hull visual inspection interval is 12 months.",
        "Pressure vessel ultrasonic survey interval is 36 months.",
    ]),
    "DOC-20.md": ("Structural Inspection Interval Memo - 2027", [
        "External hull visual inspection interval is 6 months.",
        "Pressure vessel ultrasonic survey interval is 36 months.",
    ]),
    "DOC-21.md": ("Fire Suppression Design Basis", [
        "Clean-agent discharge concentration is 34 percent by volume in the server bay.",
        "Agent discharge time is 10 seconds.",
    ]),
    "DOC-22.md": ("Fire Suppression Design Basis - Field Change", [
        "Clean-agent discharge concentration is 41 percent by volume in the server bay.",
        "Agent discharge time is 10 seconds.",
    ]),
    "DOC-23.md": ("Sanitation Facilities Standard", [
        "Greywater holding tank capacity is 240 liters.",
        "Potable water chlorination target is 0.5 milligrams per liter.",
    ]),
    "DOC-24.md": ("Sanitation Facilities Standard - Addendum", [
        "Greywater holding tank capacity is 180 liters.",
        "Potable water chlorination target is 0.5 milligrams per liter.",
    ]),
    "DOC-25.md": ("Unsupported Singleton Claims Register", [
        "Singleton claim: The station's hydroponic bay uses amber crop lighting exclusively.",
        "Singleton claim: All cargo containers are painted both blue and green simultaneously.",
        "Singleton claim: The command deck is located on deck seven.",
    ]),
    "DOC-26.md": ("Procurement Notes", [
        "Purchase orders above 10,000 credits require two signatures.",
        "Vendor lead time for spare gaskets is 14 days.",
    ]),
}

GROUND_TRUTH = {
    "pairs": [
        {"id": "C1", "topic": "Halcyon primary bus voltage", "docs": ["DOC-01", "DOC-02"], "values": ["480 VDC", "400 VDC"]},
        {"id": "C2", "topic": "Helios radiator outlet temperature", "docs": ["DOC-03", "DOC-04"], "values": ["22 degrees", "28 degrees"]},
        {"id": "C3", "topic": "Docking approach speed", "docs": ["DOC-05", "DOC-06"], "values": ["0.10", "0.25"]},
        {"id": "C4", "topic": "Water membrane replacement interval", "docs": ["DOC-07", "DOC-08"], "values": ["180 days", "120 days"]},
        {"id": "C5", "topic": "Emergency beacon frequency", "docs": ["DOC-09", "DOC-10"], "values": ["406.0", "421.0"]},
        {"id": "C6", "topic": "CO2 partial pressure limit", "docs": ["DOC-11", "DOC-12"], "values": ["4.0", "5.5"]},
        {"id": "C7", "topic": "Star tracker catalog size", "docs": ["DOC-13", "DOC-14"], "values": ["4,512", "5,204"]},
        {"id": "C8", "topic": "Waste heat recovery efficiency", "docs": ["DOC-15", "DOC-16"], "values": ["62 percent", "55 percent"]},
        {"id": "C9", "topic": "Trauma kit expiry", "docs": ["DOC-17", "DOC-18"], "values": ["24 months", "18 months"]},
        {"id": "C10", "topic": "Hull inspection interval", "docs": ["DOC-19", "DOC-20"], "values": ["12 months", "6 months"]},
        {"id": "C11", "topic": "Clean-agent concentration", "docs": ["DOC-21", "DOC-22"], "values": ["34 percent", "41 percent"]},
        {"id": "C12", "topic": "Greywater tank capacity", "docs": ["DOC-23", "DOC-24"], "values": ["240 liters", "180 liters"]},
    ],
    "singletons": [
        {"id": "S1", "doc": "DOC-25", "quote": "amber crop lighting exclusively"},
        {"id": "S2", "doc": "DOC-25", "quote": "painted both blue and green simultaneously"},
        {"id": "S3", "doc": "DOC-25", "quote": "command deck is located on deck seven"},
    ],
}

def main() -> int:
    ROOT.mkdir(parents=True, exist_ok=True)
    for name, (title, lines) in DOCS.items():
        (ROOT / name).write_text(f"# {title}\n\n" + "\n".join(f"- {l}" for l in lines) + "\n", encoding="utf-8")
    (ROOT / "ground_truth.json").write_text(json.dumps(GROUND_TRUTH, indent=2) + "\n", encoding="utf-8")
    total_chars = sum(len((ROOT / n).read_text()) for n in DOCS)
    print(f"wrote {len(DOCS)} docs to {ROOT} ({total_chars} chars)")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
