"""Writes an AAF with every construct that Torch uses, with the pyaaf2 library (MIT licence).

    pip install pyaaf2
    python aaf-example.py example.aaf

aaf-template.py turns its dictionary into src/aaf/Template.cpp. Torch itself needs neither Python nor
this script; it is here so that the template can be made again.
"""
import sys
import aaf2
from aaf2.auid import AUID
from aaf2.rational import AAFRational

GAIN, DISSOLVE = AUID("9d2ea894-0968-11d3-8a38-0050040ef7d2"), AUID("0c3bea41-fc05-11d2-8a29-0050040ef7d2")
AMPLITUDE, LEVEL = AUID("e4962321-2267-11d3-8a4c-0050040ef7d2"), AUID("e4962320-2267-11d3-8a4c-0050040ef7d2")
# the older names of these kinds of track, which every program knows
SOUND, TIMECODE = AUID("78e1ebe1-6cef-11d2-807d-006008143e6f"), AUID("7f275e81-77e5-11d2-807f-006008143e6f")
LINEAR = AUID("5b6c85a4-0ede-11d3-80a9-006008143e6f")

with aaf2.open(sys.argv[1], "w") as f:
    d = f.dictionary
    rational = f.metadict.lookup_typedef("Rational")
    d.register_def(f.create.InterpolationDef(LINEAR, "Linear", ""))
    d.register_def(f.create.ParameterDef(AMPLITUDE, "Amplitude", "", rational))
    d.register_def(f.create.ParameterDef(LEVEL, "Level", "", rational))
    for auid, name, parameter, inputs in ((GAIN, "Mono Audio Gain", AMPLITUDE, 1), (DISSOLVE, "Mono Audio Dissolve", LEVEL, 2)):
        op = f.create.OperationDef(auid, name)
        op.media_kind = SOUND
        op["IsTimeWarp"].value = False
        op["Bypass"].value = 0
        op["NumberInputs"].value = inputs
        op["OperationCategory"].value = "OperationCategory_Effect"
        d.register_def(op)
        op.parameters.append(d.lookup_parameterdef(parameter))

    ident = f.header["IdentificationList"].value[0]
    ident["CompanyName"].value = "Torch"
    ident["ProductName"].value = "Torch"
    ident["ProductVersionString"].value = "0.3"

    source = f.create.SourceMob("sound.PHYS")
    f.content.mobs.append(source)
    essence, slot = source.create_essence(48000, SOUND)
    p = f.create.PCMDescriptor()
    source.descriptor = p
    for key, value in (("Channels", 1), ("BlockAlign", 3), ("SampleRate", 48000), ("AverageBPS", 144000), ("QuantizationBits", 24), ("AudioSamplingRate", 48000)):
        p[key].value = value
    p.length = 1000
    slot.segment.length = 1000
    essence.open("w").write(bytes(3000))

    master = f.create.MasterMob("sound")
    f.content.mobs.append(master)
    ms = master.create_timeline_slot(48000)
    ms.name = "sound"
    ms["PhysicalTrackNumber"].value = 1
    ms.segment = source.create_source_clip(1, start=0, length=1000, media_kind=SOUND)

    comp = f.create.CompositionMob("Song")
    comp.usage = "Usage_TopLevel"
    f.content.mobs.append(comp)
    tc = comp.create_timeline_slot(25)
    tc["PhysicalTrackNumber"].value = 1
    tc.name = "Timecode"
    tc.segment = f.create.Timecode(25, drop=False, length=1000)
    tc.segment.media_kind = TIMECODE
    track = comp.create_timeline_slot(48000)
    track.segment = f.create.Sequence(SOUND)
    track.name = "Vox"
    track["PhysicalTrackNumber"].value = 1
    parts = track.segment.components
    parts.append(f.create.Filler(SOUND, 200))

    fade = f.create.Transition(SOUND, 100)
    fade["CutPoint"].value = 50
    effect = f.create.OperationGroup(DISSOLVE, 100, SOUND)
    level = f.create.VaryingValue(LEVEL, LINEAR)
    level.add_keyframe(0, AAFRational(0, 1))
    level.add_keyframe(1, AAFRational(1, 1))
    effect.parameters.append(level)
    fade["OperationGroup"].value = effect
    parts.append(fade)

    gain = f.create.OperationGroup(GAIN, 500, SOUND)
    gain.parameters.append(f.create.ConstantValue(AMPLITUDE, AAFRational(1, 2)))
    gain.segments.append(master.create_source_clip(ms.slot_id, start=10, length=500, media_kind=SOUND))
    parts.append(gain)
    parts.append(master.create_source_clip(ms.slot_id, start=10, length=500, media_kind=SOUND))
    track.segment.length = 1100
