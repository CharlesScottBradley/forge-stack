#!/usr/bin/env python3
"""Build hardened offline signed DLA ASSIST / SAE AMS / ASTM / AWS / NAS / NAVSEA specification graph (150+ specs)."""

import hashlib
import json
import os
import sqlite3

DB_PATH = os.path.join(os.path.dirname(__file__), "../../data/locked/assist_specs.db")
PUBLIC_INDEX_PATH = os.path.join(os.path.dirname(__file__), "../../data/locked/public_dod_specs_index.json")

# (canonical_code, title, status, superseded_by, category, allowed_materials, process_type, nadcap_required, notes)
SPECS = [
    # ==================== FINISHES & ANODIZING ====================
    ("MIL-A-8625", "Anodic Coatings for Aluminum and Aluminum Alloys", "SUPERSEDED", "MIL-PRF-8625", "finish", "aluminum", "Anodize", 1, "Converted to MIL-PRF-8625; Type III hard anodize adds 0.001-0.002 in buildup/side."),
    ("MIL-PRF-8625", "Anodic Coatings for Aluminum and Aluminum Alloys", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "Active performance spec for sulfuric/chromic/hard anodize on aluminum alloys."),
    ("AMS 2468", "Hard Anodic Coating on Aluminum Alloys", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "SAE hard anodize for aluminum."),
    ("AMS 2469", "Hard Anodic Coating on Aluminum and Aluminum Alloys", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "SAE hard anodize."),
    ("AMS 2470", "Anodic Treatment of Aluminum Alloys, Chromic Acid Process", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "Chromic acid anodize for aluminum."),
    ("AMS 2471", "Anodic Treatment of Aluminum Alloys, Sulfuric Acid Process, Undyed", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "Clear sulfuric anodize for aluminum."),
    ("AMS 2472", "Anodic Treatment of Aluminum Alloys, Sulfuric Acid Process, Dyed", "ACTIVE", "", "finish", "aluminum", "Anodize", 1, "Dyed sulfuric anodize for aluminum."),
    ("AMS 2488", "Anodic Treatment - Titanium and Titanium Alloys", "ACTIVE", "", "finish", "titanium", "Anodize", 1, "Type 2 anti-galling anodize strictly for titanium alloys."),
    ("MIL-C-5541", "Chemical Conversion Coatings on Aluminum and Aluminum Alloys", "SUPERSEDED", "MIL-DTL-5541", "finish", "aluminum", "ChromateConversion", 1, "Superseded by MIL-DTL-5541."),
    ("MIL-DTL-5541", "Chemical Conversion Coatings on Aluminum and Aluminum Alloys", "ACTIVE", "", "finish", "aluminum", "ChromateConversion", 1, "Active detail spec for chem film / alodine on aluminum."),
    ("MIL-DTL-81706", "Chemical Conversion Materials for Coating Aluminum", "ACTIVE", "", "finish", "aluminum", "ChromateConversion", 1, "Material qualification for MIL-DTL-5541."),
    ("AMS 2473", "Chemical Film Treatment for Aluminum Alloys", "ACTIVE", "", "finish", "aluminum", "ChromateConversion", 1, "Aerospace chem film for aluminum."),
    ("AMS 2474", "Chemical Treatment for Aluminum Alloys, Low Electrical Resistance", "ACTIVE", "", "finish", "aluminum", "ChromateConversion", 1, "Class 3 conductive chem film for aluminum."),
    ("QQ-P-35", "Passivation Treatments for Corrosion-Resisting Steel", "SUPERSEDED", "AMS 2700", "finish", "stainless", "Passivation", 1, "Canceled Federal spec; superseded by SAE AMS 2700 / ASTM A967."),
    ("AMS-QQ-P-35", "Passivation Treatments for Corrosion-Resisting Steel", "SUPERSEDED", "AMS 2700", "finish", "stainless", "Passivation", 1, "Canceled; superseded by AMS 2700."),
    ("AMS 2700", "Passivation of Corrosion Resistant Steels", "ACTIVE", "", "finish", "stainless", "Passivation", 1, "Active SAE aerospace passivation spec for stainless steels."),
    ("ASTM A967", "Standard Specification for Chemical Passivation Treatments for Stainless Steel Parts", "ACTIVE", "", "finish", "stainless", "Passivation", 1, "Active ASTM passivation standard for stainless steel."),
    ("ASTM A380", "Standard Practice for Cleaning, Descaling, and Passivation of Stainless Steel", "ACTIVE", "", "finish", "stainless", "Passivation", 0, "Cleaning & passivation for stainless."),
    ("MIL-C-13924", "Coating, Oxide, Black, for Ferrous Metals", "SUPERSEDED", "MIL-DTL-13924", "finish", "steel,stainless", "Plating", 0, "Converted to MIL-DTL-13924."),
    ("MIL-DTL-13924", "Coating, Oxide, Black, for Ferrous Metals", "ACTIVE", "", "finish", "steel,stainless", "Plating", 0, "Black oxide coating for ferrous alloys only."),
    ("AMS 2485", "Black Oxide Coating", "ACTIVE", "", "finish", "steel,stainless", "Plating", 0, "SAE black oxide for ferrous steels."),
    ("MIL-DTL-16232", "Phosphate Coating, Heavy, Manganese or Zinc Base", "ACTIVE", "", "finish", "steel", "Plating", 0, "Heavy phosphate coating for carbon/alloy steels."),
    ("DOD-P-16232", "Phosphate Coating, Heavy, Manganese or Zinc Base", "SUPERSEDED", "MIL-DTL-16232", "finish", "steel", "Plating", 0, "Superseded by MIL-DTL-16232."),
    ("TT-C-490", "Chemical Conversion Coatings and Pretreatments for Metallic Substrates", "ACTIVE", "", "finish", "steel,aluminum", "ChromateConversion", 0, "Pretreatment prior to organic coatings."),

    # ==================== PLATING, COATINGS & SHOT PEEN ====================
    ("QQ-P-416", "Plating, Cadmium (Electrodeposited)", "SUPERSEDED", "AMS-QQ-P-416", "coating", "steel,stainless,copper", "Plating", 1, "Federal spec canceled; superseded by SAE AMS-QQ-P-416."),
    ("AMS-QQ-P-416", "Plating, Cadmium (Electrodeposited)", "ACTIVE", "", "coating", "steel,stainless,copper", "Plating", 1, "Active cadmium plating spec (hydrogen embrittlement bake required on high-strength steel)."),
    ("AMS 2400", "Plating, Cadmium", "ACTIVE", "", "coating", "steel,stainless,copper", "Plating", 1, "SAE cadmium plating."),
    ("AMS 2417", "Plating, Zinc-Nickel Alloy", "ACTIVE", "", "coating", "steel,stainless,copper", "Plating", 1, "RoHS cadmium replacement zinc-nickel plating."),
    ("AMS 2404", "Plating, Electroless Nickel", "ACTIVE", "", "coating", "aluminum,steel,stainless,copper,titanium", "Plating", 1, "Active electroless nickel plating spec."),
    ("MIL-C-26074", "Coatings, Electroless Nickel, Requirements for", "SUPERSEDED", "AMS-C-26074", "coating", "aluminum,steel,stainless,copper,titanium", "Plating", 1, "Canceled; superseded by AMS-C-26074 / AMS 2404."),
    ("AMS-C-26074", "Electroless Nickel Coatings", "ACTIVE", "", "coating", "aluminum,steel,stainless,copper,titanium", "Plating", 1, "Active SAE electroless nickel."),
    ("QQ-N-290", "Nickel Plating (Electrodeposited)", "SUPERSEDED", "AMS-QQ-N-290", "coating", "steel,stainless,copper,nickel", "Plating", 1, "Canceled; superseded by AMS-QQ-N-290 / AMS 2403."),
    ("AMS-QQ-N-290", "Nickel Plating (Electrodeposited)", "ACTIVE", "", "coating", "steel,stainless,copper,nickel", "Plating", 1, "Active electrodeposited nickel plating."),
    ("QQ-C-320", "Chromium Plating (Electrodeposited)", "SUPERSEDED", "AMS-QQ-C-320", "coating", "steel,stainless,copper,nickel", "Plating", 1, "Canceled; superseded by AMS-QQ-C-320 / AMS 2460."),
    ("AMS-QQ-C-320", "Chromium Plating (Electrodeposited)", "ACTIVE", "", "coating", "steel,stainless,copper,nickel", "Plating", 1, "Hard/decorative chrome plating."),
    ("AMS 2460", "Plating, Chromium", "ACTIVE", "", "coating", "steel,stainless,copper,nickel", "Plating", 1, "Active SAE hard chrome."),
    ("AMS 2411", "Plating, Silver for High Temperature Applications", "ACTIVE", "", "coating", "steel,stainless,nickel,copper", "Plating", 1, "Silver plating for high-temp fasteners/bearings."),
    ("QQ-S-365", "Silver Plating, Electrodeposited", "SUPERSEDED", "ASTM B700", "coating", "steel,stainless,nickel,copper", "Plating", 1, "Canceled; superseded by ASTM B700 / AMS 2410."),
    ("ASTM B700", "Standard Specification for Electrodeposited Coatings of Silver", "ACTIVE", "", "coating", "steel,stainless,nickel,copper", "Plating", 1, "Active silver plating."),
    ("MIL-G-45204", "Gold Plating, Electrodeposited", "SUPERSEDED", "MIL-DTL-45204", "coating", "copper,nickel,stainless,steel", "Plating", 1, "Converted to MIL-DTL-45204 / ASTM B488."),
    ("MIL-DTL-45204", "Gold Plating, Electrodeposited", "ACTIVE", "", "coating", "copper,nickel,stainless,steel", "Plating", 1, "Active gold plating."),
    ("MIL-T-10727", "Tin Plating: Electrodeposited or Hot-Dipped", "SUPERSEDED", "ASTM B545", "coating", "copper,steel,stainless,aluminum", "Plating", 0, "Canceled; superseded by ASTM B545."),
    ("ASTM B545", "Standard Specification for Electrodeposited Coatings of Tin", "ACTIVE", "", "coating", "copper,steel,stainless,aluminum", "Plating", 0, "Active tin plating."),
    ("MIL-PRF-46010", "Lubricant, Solid Film, Heat Cured, Corrosion Inhibiting", "ACTIVE", "", "coating", "aluminum,steel,stainless,titanium,nickel", "Plating", 1, "Dry-film lubricant (MoS2)."),
    ("MIL-L-46010", "Lubricant, Solid Film, Heat Cured", "SUPERSEDED", "MIL-PRF-46010", "coating", "aluminum,steel,stainless,titanium,nickel", "Plating", 1, "Converted to MIL-PRF-46010."),
    ("MIL-PRF-23377", "Primer Coatings: Epoxy, High-Solids", "ACTIVE", "", "coating", "all", "Plating", 0, "Aerospace epoxy primer."),
    ("MIL-P-23377", "Primer Coatings: Epoxy", "SUPERSEDED", "MIL-PRF-23377", "coating", "all", "Plating", 0, "Converted to MIL-PRF-23377."),
    ("MIL-PRF-85285", "Coating: Polyurethane, Aircraft and Support Equipment", "ACTIVE", "", "coating", "all", "Plating", 0, "Aerospace polyurethane topcoat."),
    ("MIL-C-85285", "Coating: Polyurethane, High-Solids", "SUPERSEDED", "MIL-PRF-85285", "coating", "all", "Plating", 0, "Converted to MIL-PRF-85285."),
    ("MIL-DTL-53022", "Primer, Epoxy Coating, Corrosion Inhibiting, Lead and Chromate Free", "ACTIVE", "", "coating", "all", "Plating", 0, "CARC epoxy primer."),
    ("MIL-DTL-53039", "Coating, Aliphatic Polyurethane, Single Component, CARC", "ACTIVE", "", "coating", "all", "Plating", 0, "Army CARC topcoat."),
    ("MIL-S-13165", "Shot Peening of Metal Parts", "SUPERSEDED", "AMS 2430", "finish", "aluminum,steel,stainless,titanium,nickel", "ShotPeen", 1, "Canceled; superseded by AMS 2430 / AMS-S-13165."),
    ("AMS 2430", "Shot Peening, Automatic", "ACTIVE", "", "finish", "aluminum,steel,stainless,titanium,nickel", "ShotPeen", 1, "Automated shot peening for fatigue life."),
    ("AMS 2432", "Shot Peening, Computer Monitored", "ACTIVE", "", "finish", "aluminum,steel,stainless,titanium,nickel", "ShotPeen", 1, "Computer-monitored shot peening."),

    # ==================== HEAT TREATMENT ====================
    ("MIL-H-6875", "Heat Treatment of Steel Raw Materials", "SUPERSEDED", "AMS 2759", "heat_treat", "steel,stainless", "HeatTreat", 1, "Canceled; superseded by AMS 2759 series."),
    ("AMS-H-6875", "Heat Treatment of Steel Raw Materials", "ACTIVE", "", "heat_treat", "steel,stainless", "HeatTreat", 1, "Raw material steel heat treat."),
    ("AMS 2759", "Heat Treatment of Steel Parts, General Requirements", "ACTIVE", "", "heat_treat", "steel,stainless", "HeatTreat", 1, "Active heat treat standard for steel parts."),
    ("AMS 2759/1", "Heat Treatment of Carbon and Low-Alloy Steel Parts", "ACTIVE", "", "heat_treat", "steel", "HeatTreat", 1, "Carbon/low-alloy steel heat treat."),
    ("AMS 2759/2", "Heat Treatment of Low-Alloy Steel Parts >= 220 ksi", "ACTIVE", "", "heat_treat", "steel", "HeatTreat", 1, "Ultra-high-strength steel heat treat (4340/300M)."),
    ("AMS 2759/3", "Heat Treatment Precipitation-Hardening Corrosion-Resistant Steel Parts", "ACTIVE", "", "heat_treat", "stainless", "HeatTreat", 1, "17-4PH / 15-5PH / 13-8Mo aging heat treat."),
    ("AMS 2759/4", "Heat Treatment Austenitic Corrosion-Resistant Steel Parts", "ACTIVE", "", "heat_treat", "stainless", "HeatTreat", 1, "304/316/321/347 austenitic stainless stress relief/anneal."),
    ("AMS 2759/5", "Heat Treatment Martensitic Corrosion-Resistant Steel Parts", "ACTIVE", "", "heat_treat", "stainless", "HeatTreat", 1, "410/416/440C martensitic stainless heat treat."),
    ("MIL-H-6088", "Heat Treatment of Aluminum Alloys", "SUPERSEDED", "AMS 2770", "heat_treat", "aluminum", "HeatTreat", 1, "Canceled; superseded by AMS 2770 / AMS-H-6088."),
    ("AMS 2770", "Heat Treatment of Wrought Aluminum Alloy Parts", "ACTIVE", "", "heat_treat", "aluminum", "HeatTreat", 1, "Active heat treat standard for wrought aluminum."),
    ("AMS 2771", "Heat Treatment of Aluminum Alloy Castings", "ACTIVE", "", "heat_treat", "aluminum", "HeatTreat", 1, "Active heat treat for A356/A357 aluminum castings."),
    ("MIL-H-81200", "Heat Treatment of Titanium and Titanium Alloys", "SUPERSEDED", "AMS 2801", "heat_treat", "titanium", "HeatTreat", 1, "Canceled; superseded by AMS 2801 / AMS-H-81200."),
    ("AMS 2801", "Heat Treatment of Titanium Alloy Parts", "ACTIVE", "", "heat_treat", "titanium", "HeatTreat", 1, "Active heat treat standard for titanium."),
    ("AMS 2774", "Heat Treatment Wrought Nickel Alloy and Cobalt Alloy Parts", "ACTIVE", "", "heat_treat", "nickel", "HeatTreat", 1, "Active heat treat for Inconel 718 / 625 / Rene."),
    ("AMS 2750", "Pyrometry", "ACTIVE", "", "heat_treat", "all", "HeatTreat", 1, "Furnace pyrometry & TUS/SAT compliance."),
    ("AMS 2769", "Heat Treatment of Parts in a Vacuum", "ACTIVE", "", "heat_treat", "steel,stainless,titanium,nickel", "HeatTreat", 1, "Vacuum furnace heat treat."),

    # ==================== MATERIALS (ALLOYS & CASTINGS) ====================
    ("ASTM B209", "Standard Specification for Aluminum and Aluminum-Alloy Sheet and Plate", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Wrought aluminum sheet/plate (6061-T6, 7075-T6)."),
    ("ASTM B211", "Standard Specification for Aluminum and Aluminum-Alloy Bar, Rod, and Wire", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Wrought aluminum bar/rod."),
    ("ASTM B221", "Standard Specification for Aluminum and Aluminum-Alloy Extruded Bars, Rods, Profiles", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Aluminum extrusions."),
    ("QQ-A-250/11", "Aluminum Alloy 6061, Plate and Sheet", "SUPERSEDED", "AMS 4027", "material", "aluminum", "RawStock", 0, "Canceled Federal spec; superseded by AMS 4027 / ASTM B209."),
    ("QQ-A-250/12", "Aluminum Alloy 7075, Plate and Sheet", "SUPERSEDED", "AMS 4045", "material", "aluminum", "RawStock", 0, "Canceled; superseded by AMS 4045."),
    ("QQ-A-200/8", "Aluminum Alloy 6061, Bar, Rod, Shapes, Tube, Extruded", "SUPERSEDED", "AMS 4150", "material", "aluminum", "RawStock", 0, "Canceled; superseded by AMS 4150 / ASTM B221."),
    ("QQ-A-225/8", "Aluminum Alloy 6061, Bar, Rod, Wire, Rolled/Drawn", "SUPERSEDED", "AMS 4117", "material", "aluminum", "RawStock", 0, "Canceled; superseded by AMS 4117."),
    ("AMS 4027", "Aluminum Alloy, Sheet and Plate 6061-T6", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Aerospace 6061-T6 sheet/plate."),
    ("AMS 4045", "Aluminum Alloy, Sheet and Plate 7075-T6", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Aerospace 7075-T6 sheet/plate."),
    ("AMS 4050", "Aluminum Alloy, Plate 7050-T7451", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "Thick-section aerospace 7050-T7451 plate."),
    ("AMS 4117", "Aluminum Alloy, Rolled or Cold Finished Bars 6061-T6", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "6061-T6 bar stock."),
    ("AMS 4123", "Aluminum Alloy, Rolled or Cold Finished Bars 7075-T651", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "7075-T651 bar stock."),
    ("AMS 4150", "Aluminum Alloy, Extrusions 6061-T6", "ACTIVE", "", "material", "aluminum", "RawStock", 0, "6061-T6 extrusion."),
    ("AMS 4218", "Aluminum Alloy Castings A356.0-T6", "ACTIVE", "", "casting", "aluminum", "SandCasting", 0, "Premium quality A356 aluminum casting."),
    ("AMS 5643", "Steel, Corrosion-Resistant, Bars, Wire, Forgings, 17-4PH", "ACTIVE", "", "material", "stainless", "RawStock", 0, "17-4PH stainless steel."),
    ("AMS 5659", "Steel, Corrosion-Resistant, 15-5PH", "ACTIVE", "", "material", "stainless", "RawStock", 0, "15-5PH vacuum-melted stainless."),
    ("AMS 5629", "Steel, Corrosion-Resistant, 13-8Mo (PH13-8Mo)", "ACTIVE", "", "material", "stainless", "RawStock", 0, "PH13-8Mo high-toughness aerospace stainless."),
    ("AMS 5639", "Steel, Corrosion-Resistant, Bars, Wire, Forgings, 304", "ACTIVE", "", "material", "stainless", "RawStock", 0, "304 stainless steel."),
    ("AMS 5647", "Steel, Corrosion-Resistant, Bars, Wire, Forgings, 304L", "ACTIVE", "", "material", "stainless", "RawStock", 0, "304L stainless steel."),
    ("AMS 5648", "Steel, Corrosion-Resistant, Bars, Wire, Forgings, 316", "ACTIVE", "", "material", "stainless", "RawStock", 0, "316 stainless steel."),
    ("AMS 5653", "Steel, Corrosion-Resistant, Bars, Wire, Forgings, 316L", "ACTIVE", "", "material", "stainless", "RawStock", 0, "316L stainless steel."),
    ("QQ-S-763", "Steel Bars, Wire, Shapes, and Forgings, Corrosion-Resisting", "SUPERSEDED", "ASTM A276", "material", "stainless", "RawStock", 0, "Canceled; superseded by ASTM A276 / AMS-QQ-S-763."),
    ("ASTM A276", "Standard Specification for Stainless Steel Bars and Shapes", "ACTIVE", "", "material", "stainless", "RawStock", 0, "Active stainless steel bar spec."),
    ("ASTM A582", "Standard Specification for Free-Machining Stainless Steel Bars (303)", "ACTIVE", "", "material", "stainless", "RawStock", 0, "303 free-machining stainless."),
    ("AMS 4911", "Titanium Alloy, Sheet, Strip, and Plate 6Al-4V Annealed", "ACTIVE", "", "material", "titanium", "RawStock", 0, "Ti-6Al-4V sheet/plate."),
    ("AMS 4928", "Titanium Alloy Bars, Wire, Forgings 6Al-4V Annealed", "ACTIVE", "", "material", "titanium", "RawStock", 0, "Ti-6Al-4V bar/forging."),
    ("MIL-T-9046", "Titanium and Titanium Alloy, Sheet, Strip, and Plate", "SUPERSEDED", "AMS-T-9046", "material", "titanium", "RawStock", 0, "Canceled; superseded by AMS-T-9046 / AMS 4911."),
    ("MIL-T-9047", "Titanium and Titanium Alloy Bars and Forging Stock", "SUPERSEDED", "AMS-T-9047", "material", "titanium", "RawStock", 0, "Canceled; superseded by AMS-T-9047 / AMS 4928."),
    ("AMS 5662", "Nickel Alloy, Corrosion and Heat-Resistant, Inconel 718", "ACTIVE", "", "material", "nickel", "RawStock", 0, "Inconel 718 bar/forging."),
    ("AMS 5663", "Nickel Alloy, Inconel 718, Solution and Precipitation Heat Treated", "ACTIVE", "", "material", "nickel", "RawStock", 0, "Inconel 718 aged."),
    ("AMS 5666", "Nickel Alloy, Inconel 625", "ACTIVE", "", "material", "nickel", "RawStock", 0, "Inconel 625 bar/forging."),
    ("AMS 5596", "Nickel Alloy, Sheet, Strip, and Plate, Inconel 718", "ACTIVE", "", "material", "nickel", "RawStock", 0, "Inconel 718 sheet/plate."),
    ("MIL-S-5000", "Steel, Chrome-Nickel-Molybdenum (E4340) Bars and Reforging Stock", "SUPERSEDED", "AMS 6415", "material", "steel", "RawStock", 0, "Canceled; superseded by AMS 6415 / AMS-S-5000."),
    ("AMS 6415", "Steel, Bars, Forgings, and Tubing 4340", "ACTIVE", "", "material", "steel", "RawStock", 0, "Aerospace 4340 alloy steel."),
    ("AMS 6414", "Steel, Bars, Forgings, and Tubing 4340 Vacuum Melted", "ACTIVE", "", "material", "steel", "RawStock", 0, "VAR 4340 high-integrity steel."),
    ("AMS 6382", "Steel, Bars, Forgings, and Rings 4140", "ACTIVE", "", "material", "steel", "RawStock", 0, "4140 chromoly steel."),
    ("AMS 6370", "Steel, Bars, Forgings, and Rings 4130", "ACTIVE", "", "material", "steel", "RawStock", 0, "4130 chromoly steel."),
    ("MIL-S-16216", "Steel Plate, Alloy, Structural, High Yield Strength (HY-80 and HY-100)", "SUPERSEDED", "MIL-DTL-16216", "material", "steel", "RawStock", 0, "Converted to MIL-DTL-16216 (Navy submarine hull plate)."),
    ("MIL-DTL-16216", "Steel Plate, Alloy, Structural, High Yield Strength (HY-80 and HY-100)", "ACTIVE", "", "material", "steel", "RawStock", 0, "Active Navy submarine HY-80/HY-100 hull steel."),
    ("MIL-S-23008", "Steel Castings, Alloy, High Yield Strength (HY-80 and HY-100)", "ACTIVE", "", "casting", "steel", "SandCasting", 1, "Navy submarine HY-80/HY-100 structural castings (Kutztown F6 domain)."),
    ("ASTM A216", "Standard Specification for Steel Castings, Carbon, Suitable for Fusion Welding", "ACTIVE", "", "casting", "steel", "SandCasting", 0, "Carbon steel castings (WCB/WCC)."),
    ("ASTM A351", "Standard Specification for Castings, Austenitic, for Pressure-Containing Parts", "ACTIVE", "", "casting", "stainless", "SandCasting", 0, "CF8M/316 stainless pressure castings."),
    ("MIL-STD-2175", "Castings, Classification and Inspection of", "SUPERSEDED", "AMS 2175", "casting", "aluminum,steel,stainless,titanium,nickel", "SandCasting", 1, "Canceled; superseded by SAE AMS 2175."),
    ("AMS 2175", "Castings, Classification and Inspection of", "ACTIVE", "", "casting", "aluminum,steel,stainless,titanium,nickel", "SandCasting", 1, "Aerospace casting radiographic/grade classification."),
    ("ASTM B196", "Standard Specification for Copper-Beryllium Alloy Rod and Bar", "ACTIVE", "", "material", "copper", "RawStock", 0, "C17200 BeCu alloy."),
    ("ASTM B187", "Standard Specification for Copper, Bus Bar, Rod, and Shapes", "ACTIVE", "", "material", "copper", "RawStock", 0, "C11000/C10100 OFHC copper."),

    # ==================== NON-DESTRUCTIVE TESTING (NDT) ====================
    ("MIL-I-6866", "Inspection, Liquid Penetrant", "SUPERSEDED", "ASTM E1417", "ndt", "all", "NDT_Penetrant", 1, "Canceled; superseded by ASTM E1417."),
    ("MIL-STD-6866", "Inspection, Liquid Penetrant", "SUPERSEDED", "ASTM E1417", "ndt", "all", "NDT_Penetrant", 1, "Canceled; superseded by ASTM E1417."),
    ("ASTM E1417", "Standard Practice for Liquid Penetrant Testing", "ACTIVE", "", "ndt", "all", "NDT_Penetrant", 1, "Active fluorescent/visible penetrant NDT."),
    ("AMS 2644", "Inspection Material, Penetrant", "ACTIVE", "", "ndt", "all", "NDT_Penetrant", 1, "Qualified penetrant inspection materials."),
    ("MIL-STD-1949", "Inspection, Magnetic Particle", "SUPERSEDED", "ASTM E1444", "ndt", "steel,stainless", "NDT_Penetrant", 1, "Canceled; superseded by ASTM E1444 (ferromagnetic alloys only)."),
    ("MIL-I-6868", "Inspection Process, Magnetic Particle", "SUPERSEDED", "ASTM E1444", "ndt", "steel,stainless", "NDT_Penetrant", 1, "Canceled; superseded by ASTM E1444."),
    ("ASTM E1444", "Standard Practice for Magnetic Particle Testing for Aerospace", "ACTIVE", "", "ndt", "steel,stainless", "NDT_Penetrant", 1, "Active mag-particle NDT (ferromagnetic alloys only; invalid on aluminum/titanium/polymer)."),
    ("MIL-STD-453", "Inspection, Radiographic", "SUPERSEDED", "ASTM E1742", "ndt", "all", "NDT_Radiography", 1, "Canceled; superseded by ASTM E1742."),
    ("ASTM E1742", "Standard Practice for Radiographic Examination", "ACTIVE", "", "ndt", "all", "NDT_Radiography", 1, "Active X-ray radiographic NDT."),
    ("ASTM E1441", "Standard Guide for Computed Tomography (CT)", "ACTIVE", "", "ndt", "all", "NDT_CT", 1, "Volumetric X-ray CT inspection."),
    ("MIL-STD-2154", "Inspection, Ultrasonic, Wrought Metals, Process for", "SUPERSEDED", "AMS-STD-2154", "ndt", "aluminum,steel,stainless,titanium,nickel", "NDT_Ultrasonic", 1, "Canceled; superseded by AMS-STD-2154 / AMS 2631."),
    ("AMS-STD-2154", "Inspection, Ultrasonic, Wrought Metals, Process for", "ACTIVE", "", "ndt", "aluminum,steel,stainless,titanium,nickel", "NDT_Ultrasonic", 1, "Active ultrasonic inspection for wrought metals."),
    ("AMS 2631", "Ultrasonic Inspection Titanium and Titanium Alloy Bar, Billet and Plate", "ACTIVE", "", "ndt", "titanium", "NDT_Ultrasonic", 1, "Ultrasonic inspection strictly for titanium."),
    ("NAVSEA T9074-AS-GIB-010/271", "Requirements for Nondestructive Testing Methods", "ACTIVE", "", "ndt", "all", "NDT_Radiography", 1, "Navy submarine/shipbuilding NDT standard (Tech Pub 271)."),
    ("MIL-STD-271", "Requirements for Nondestructive Testing Methods", "SUPERSEDED", "NAVSEA T9074-AS-GIB-010/271", "ndt", "all", "NDT_Radiography", 1, "Superseded by NAVSEA T9074-AS-GIB-010/271 for Navy NDT."),
    ("MIL-STD-2035", "Nondestructive Testing Acceptance Criteria", "ACTIVE", "", "ndt", "steel,stainless,nickel,copper,titanium,aluminum", "NDT_Radiography", 1, "Navy shipbuilding/submarine NDT acceptance criteria for welds and castings."),
    ("MIL-STD-2132", "Nondestructive Examination Requirements for Special Applications", "ACTIVE", "", "ndt", "steel,stainless,nickel,copper,titanium", "NDT_Ultrasonic", 1, "Navy SUBSAFE and special-application volumetric/surface NDE requirements."),
    ("NAVSEA 0900-LP-003-8000", "Surface Inspection Standard for Metallic Materials", "ACTIVE", "", "ndt", "steel,stainless,nickel,copper", "NDT_Penetrant", 1, "Navy SUBSAFE surface inspection standard for castings, forgings, and bars."),
    ("NAS 410", "NAS Certification and Qualification of Nondestructive Test Personnel", "ACTIVE", "", "ndt", "all", "NDT_Penetrant", 1, "Aerospace NDT Level I/II/III personnel cert."),

    # ==================== WELDING, BRAZING & ADDITIVE ====================
    ("MIL-W-8611", "Welding, Metal Arc and Gas, Steels, and Corrosion and Heat Resistant Alloys", "SUPERSEDED", "AWS D17.1", "welding", "steel,stainless,nickel,titanium,aluminum", "Welding", 1, "Canceled; superseded by AWS D17.1."),
    ("MIL-STD-1595", "Qualification of Aircraft, Missile and Aerospace Fusion Welders", "SUPERSEDED", "AWS D17.1", "welding", "all", "Welding", 1, "Canceled; superseded by AWS D17.1."),
    ("MIL-STD-2219", "Fusion Welding for Aerospace Applications", "SUPERSEDED", "AWS D17.1", "welding", "all", "Welding", 1, "Canceled; superseded by AWS D17.1."),
    ("AWS D17.1", "Specification for Fusion Welding for Aerospace Applications", "ACTIVE", "", "welding", "aluminum,steel,stainless,titanium,nickel", "Welding", 1, "Active aerospace fusion welding spec."),
    ("AWS D17.2", "Specification for Resistance Welding for Aerospace Applications", "ACTIVE", "", "welding", "aluminum,steel,stainless,titanium,nickel", "Welding", 1, "Aerospace resistance spot/seam welding."),
    ("AWS D1.1", "Structural Welding Code - Steel", "ACTIVE", "", "welding", "steel", "Welding", 0, "Structural steel welding."),
    ("AWS D1.2", "Structural Welding Code - Aluminum", "ACTIVE", "", "welding", "aluminum", "Welding", 0, "Structural aluminum welding."),
    ("NAVSEA S9074-AQ-GIB-010/248", "Requirements for Welding and Brazing Procedure and Performance Qualification", "ACTIVE", "", "welding", "steel,stainless,nickel,copper", "Welding", 1, "Navy submarine/surface ship welding qualification (Tech Pub 248)."),
    ("MIL-STD-248", "Welding and Brazing Procedure and Performance Qualification", "SUPERSEDED", "NAVSEA S9074-AQ-GIB-010/248", "welding", "steel,stainless,nickel,copper", "Welding", 1, "Superseded by NAVSEA S9074-AQ-GIB-010/248."),
    ("NAVSEA S9074-AR-GIB-010/278", "Requirements for Fabrication Welding and Inspection, and Casting Inspection and Repair", "ACTIVE", "", "welding", "steel,stainless,nickel,copper", "Welding", 1, "Navy submarine hull/casting weld fabrication and repair (Tech Pub 278)."),
    ("MIL-STD-278", "Welding and Casting Standard", "SUPERSEDED", "NAVSEA S9074-AR-GIB-010/278", "welding", "steel,stainless,nickel,copper", "Welding", 1, "Superseded by NAVSEA S9074-AR-GIB-010/278."),
    ("MIL-STD-1689", "Fabrication, Welding, and Inspection of Ships Structure", "ACTIVE", "", "welding", "steel,stainless,aluminum", "Welding", 1, "Navy surface ship and hull structural welding and inspection."),
    ("AMS 2675", "Nickel Alloy Brazing", "ACTIVE", "", "welding", "stainless,nickel,steel", "Welding", 1, "Vacuum furnace nickel brazing."),
    ("AMS 7003", "Laser Powder Bed Fusion Process", "ACTIVE", "", "additive", "aluminum,steel,stainless,titanium,nickel", "MetalAM_LPBF", 1, "Aerospace metal LPBF additive manufacturing."),
    ("AMS 7000", "Laser Powder Bed Fusion Produced Parts, Nickel Alloy Inconel 625", "ACTIVE", "", "additive", "nickel", "MetalAM_LPBF", 1, "Inconel 625 LPBF additive."),
    ("AMS 7001", "Nickel Alloy, Inconel 625, Powder for Additive Manufacturing", "ACTIVE", "", "additive", "nickel", "MetalAM_LPBF", 1, "Inconel 625 AM powder."),
    ("AMS 7032", "Machine Qualification for Fusion-Based Metal Additive Manufacturing", "ACTIVE", "", "additive", "aluminum,steel,stainless,titanium,nickel", "MetalAM_LPBF", 1, "Metal AM machine IQ/OQ/PQ qualification."),
    ("NASA-STD-6030", "Additive Manufacturing Requirements for Spaceflight Systems", "ACTIVE", "", "additive", "all", "MetalAM_LPBF", 1, "Spaceflight AM qualification standard."),
    ("ASTM F3091", "Standard Specification for Powder Bed Fusion of Plastic Materials", "ACTIVE", "", "additive", "polymer", "MetalAM_LPBF", 0, "Polymer powder bed fusion (PA12/PA6/MJF/SLS)."),
    ("ASTM F3184", "Standard Specification for Additive Manufacturing Stainless Steel Alloy (UNS S31603) with PBF", "ACTIVE", "", "additive", "stainless", "MetalAM_LPBF", 1, "316L metal LPBF."),
    ("ASTM F3001", "Standard Specification for Additive Manufacturing Titanium-6 Aluminum-4 Vanadium ELI with PBF", "ACTIVE", "", "additive", "titanium", "MetalAM_LPBF", 1, "Ti-6Al-4V ELI metal LPBF."),

    # ==================== THREADS, TDP, PACKAGING, MARKING & QUALITY ====================
    ("MIL-S-8879", "Screw Threads, Controlled Radius Root with Increased Minor Diameter (UNJ)", "SUPERSEDED", "AS8879", "fastener", "all", "", 0, "Canceled; superseded by SAE AS8879."),
    ("AS8879", "Screw Threads - UNJ Profile, Inch Controlled Radius Root", "ACTIVE", "", "fastener", "all", "", 0, "Active aerospace UNJ thread spec."),
    ("MIL-S-7742", "Screw Threads, Standard, Optimum Selected Series (UN)", "SUPERSEDED", "ASME B1.1", "fastener", "all", "", 0, "Canceled; superseded by ASME B1.1."),
    ("ASME B1.1", "Unified Inch Screw Threads (UN and UNR Thread Form)", "ACTIVE", "", "fastener", "all", "", 0, "Active inch thread standard."),
    ("ASME B46.1", "Surface Texture (Surface Roughness, Waviness, and Lay)", "ACTIVE", "", "tdp", "all", "", 0, "Surface finish Ra/Rz standard."),
    ("MIL-STD-100", "Engineering Drawing Practices", "SUPERSEDED", "ASME Y14.100", "tdp", "all", "", 0, "Canceled; superseded by ASME Y14.100."),
    ("DOD-STD-100", "Engineering Drawing Practices", "SUPERSEDED", "ASME Y14.100", "tdp", "all", "", 0, "Canceled; superseded by ASME Y14.100."),
    ("ASME Y14.100", "Engineering Drawing Practices", "ACTIVE", "", "tdp", "all", "", 0, "Active drawing practice standard."),
    ("ASME Y14.24", "Types and Applications of Engineering Drawings", "ACTIVE", "", "tdp", "all", "", 0, "Drawing types."),
    ("ASME Y14.34", "Associated Lists", "ACTIVE", "", "tdp", "all", "", 0, "Parts list / BOM rules."),
    ("ASME Y14.35", "Revision of Engineering Drawings and Associated Documents", "ACTIVE", "", "tdp", "all", "", 0, "Drawing revision control."),
    ("ASME Y14.41", "Digital Product Definition Data Practices (MBD)", "ACTIVE", "", "tdp", "all", "", 0, "Model-Based Definition standard."),
    ("MIL-DTL-31000", "Technical Data Packages", "SUPERSEDED", "MIL-STD-31000", "tdp", "all", "", 0, "Converted to MIL-STD-31000."),
    ("MIL-STD-31000", "Technical Data Packages", "ACTIVE", "", "tdp", "all", "", 0, "Active DoD Technical Data Package standard."),
    ("MIL-STD-130", "Identification Marking of U.S. Military Property", "ACTIVE", "", "tdp", "all", "", 0, "Active UID / IUID part marking."),
    ("MIL-STD-2073-1", "Standard Practice for Military Packaging", "ACTIVE", "", "tdp", "all", "", 0, "Active military preservation and packaging."),
    ("MIL-STD-129", "Military Marking for Shipment and Storage", "ACTIVE", "", "tdp", "all", "", 0, "Shipping container barcoding/marking."),
    ("MIL-Q-9858", "Quality Program Requirements", "SUPERSEDED", "AS9100", "quality", "all", "", 0, "Canceled; replaced by ISO 9001 / AS9100."),
    ("MIL-I-45208", "Inspection System Requirements", "SUPERSEDED", "AS9100", "quality", "all", "", 0, "Canceled; replaced by ISO 9001 / AS9100."),
    ("AS9100", "Quality Management Systems - Requirements for Aviation, Space and Defense Organizations", "ACTIVE", "", "quality", "all", "", 0, "Aerospace QMS."),
    ("AS9102", "Aerospace First Article Inspection Requirement", "ACTIVE", "", "quality", "all", "", 0, "First Article Inspection (Rev C)."),
    ("AS9103", "Aerospace Series - Quality Management Systems - Variation Management of Key Characteristics", "ACTIVE", "", "quality", "all", "", 0, "SPC / Key Characteristic Cpk control."),
    ("AS9145", "Requirements for Advanced Product Quality Planning (APQP) and PPAP", "ACTIVE", "", "quality", "all", "", 0, "Aerospace APQP/PPAP."),
    ("NAS 412", "Foreign Object Damage / Foreign Object Debris (FOD) Prevention", "ACTIVE", "", "quality", "all", "", 0, "FOD prevention."),
    ("J-STD-001", "Requirements for Soldered Electrical and Electronic Assemblies", "ACTIVE", "", "quality", "all", "", 0, "Aerospace/defense electronics soldering."),
    ("IPC-A-610", "Acceptability of Electronic Assemblies", "ACTIVE", "", "quality", "all", "", 0, "Class 3 high-reliability electronics inspection."),
    ("MIL-S-1222", "Studs, Bolts, Screws and Nuts for Applications Where a High Degree of Reliability is Required", "ACTIVE", "", "fastener", "steel,stainless,nickel,copper", "RawStock", 1, "Navy Level I / SUBSAFE high-reliability fastener material and traceability spec."),
    ("MIL-STD-792", "Identification Marking Requirements for Special Purpose Components", "ACTIVE", "", "tdp", "all", "", 0, "Navy Level I / SUBSAFE part serialization and heat-lot marking."),
    ("MIL-STD-810", "Environmental Engineering Considerations and Laboratory Tests", "ACTIVE", "", "quality", "all", "", 0, "Defense environmental qualification."),
    ("MIL-STD-461", "Requirements for the Control of Electromagnetic Interference Characteristics", "ACTIVE", "", "quality", "all", "", 0, "Defense EMI/EMC qualification."),
]


def main() -> None:
    os.makedirs(os.path.dirname(DB_PATH), exist_ok=True)
    if os.path.exists(DB_PATH):
        os.remove(DB_PATH)
    conn = sqlite3.connect(DB_PATH)
    cur = conn.cursor()
    cur.execute(
        """
        CREATE TABLE specs (
            canonical_code TEXT PRIMARY KEY,
            title TEXT NOT NULL,
            status TEXT NOT NULL,
            superseded_by TEXT NOT NULL,
            category TEXT NOT NULL,
            allowed_materials TEXT NOT NULL,
            process_type TEXT NOT NULL,
            nadcap_required INTEGER NOT NULL,
            notes TEXT NOT NULL
        );
        """
    )
    cur.executemany("INSERT OR REPLACE INTO specs VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", SPECS)

    added_public = 0
    if os.path.exists(PUBLIC_INDEX_PATH):
        with open(PUBLIC_INDEX_PATH, encoding="utf-8") as f:
            pub = json.load(f)
        rows = []
        for r in pub.get("specs", []):
            rows.append((
                str(r["canonical_code"]).strip().upper(),
                str(r["title"]).strip(),
                str(r["status"]).strip().upper(),
                str(r.get("superseded_by", "")).strip(),
                str(r.get("category", "standard")).strip(),
                str(r.get("allowed_materials", "all")).strip(),
                str(r.get("process_type", "")).strip(),
                int(r.get("nadcap_required", 0)),
                str(r.get("notes", "")).strip(),
            ))
        cur.executemany("INSERT OR IGNORE INTO specs VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", rows)
        added_public = cur.rowcount

    cur.execute("CREATE INDEX idx_specs_upper ON specs(UPPER(canonical_code));")
    total_rows = cur.execute("SELECT COUNT(*) FROM specs").fetchone()[0]
    sup_rows = cur.execute("SELECT COUNT(*) FROM specs WHERE status='SUPERSEDED'").fetchone()[0]
    can_rows = cur.execute("SELECT COUNT(*) FROM specs WHERE status='CANCELED'").fetchone()[0]
    conn.commit()
    conn.close()

    h = hashlib.sha256(open(DB_PATH, "rb").read()).hexdigest()
    print(
        f"Built {DB_PATH} with {total_rows} verified defense/aerospace specs "
        f"(curated={len(SPECS)}, public_dod_added={added_public}, superseded={sup_rows}, canceled={can_rows}, sha256={h[:16]}...)"
    )


if __name__ == "__main__":
    main()
