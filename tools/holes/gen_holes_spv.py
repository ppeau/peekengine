#!/usr/bin/env python3
"""Make the app's variant of one of vrcompositor's shaders: the PC-stream picture (distort_ps_achromatic_se2,
and its _ck variant used without the colour camera accessory) or the foveal inset (fsharp_vr_se2_ps, _ck_ps).

The stock shader writes the streamed picture with alpha = 1. With the SteamVR setting
camera/forceSceneAlphaBlending on, the compositor draws Valve's own camera passthrough
underneath wherever that alpha is below 1. This variant lowers the alpha inside two
ellipses per eye (the hands, from handpeek) and inside up to 4 zones (rectangles and circles drawn in the room, from
zonepeek), read from push constants that the engine's Vulkan layer pushes each time the pipeline is bound (one eye
per draw):

    layout(push_constant) uniform Holes {
        vec4 hand[4];   // [eye*2 + k] = (centre u, centre v, 1/radius u, 1/radius v), uv 0..1 of the eye picture
        vec4 params;    // x = where the hands' soft edge starts (0..1 of the radius), y = hands' opacity,
                        // z = zones' soft edge (metres, > 0), w = zones' opacity
        vec4 zone[8];   // [2i], [2i+1] = h00 h01 h02 h10, h11 h12 h20 h21: the homography from this eye's uv to
                        // zone i's plane, in metres from its centre (x, y) = (X/W, Y/W); W > 0 in front of the eye
        vec4 zsize[2];  // zone i: [i/2].xy or .zw = half width, half height (metres); a circle: radius, -1;
                        // an unused zone: 0, 0 (never open)
        vec4 zh22;      // zone i: h22
    };                  // 256 bytes: the most the Frame's GPU takes

usage: gen_holes_spv.py <orig.spvasm> <out.spvasm>
Assemble with: spirv-as --target-env vulkan1.1 out.spvasm -o out.spv && spirv-val --target-env vulkan1.1 out.spv
"""
import re
import sys

FUNC = "%4 = OpFunction %void None %3"
EXT = '%1 = OpExtInstImport "GLSL.std.450"'


def find_layout(asm):
    """Find what the patch needs in the stock shader, by structure rather than by id, so it keeps working across
    SteamVR updates that only renumber the shader, and on its _ck variants (no colour camera accessory)."""
    ep = re.search(r'OpEntryPoint Fragment %\w+ "(\w+)"', asm)
    if not ep:
        sys.exit("gen_holes_spv: no fragment entry point")
    kind = {"PS_DISTORT": "stream", "PS_main": "fovea"}.get(ep.group(1))
    if not kind:
        sys.exit("gen_holes_spv: unknown shader " + ep.group(1))

    def var(location, storage, typ):
        ids = [v for v in re.findall(r"OpDecorate (%\w+) Location {}\n".format(location), asm)
               if re.search(r"^\s*{} = OpVariable %_ptr_{}_{} {}$".format(re.escape(v), storage, typ, storage), asm, re.M)]
        if len(ids) != 1:
            sys.exit("gen_holes_spv: {} variable at location {} not found".format(storage, location))
        return ids[0]

    out = var(0, "Output", "v4float")
    stores = re.findall(r"^\s*OpStore {} (%\w+)$".format(re.escape(out)), asm, re.M)
    if len(stores) != 1:
        sys.exit("gen_holes_spv: expected one store to the output, found %d" % len(stores))
    lay = dict(kind=kind, out=out, value=stores[0], store="OpStore {} {}".format(out, stores[0]))
    if kind == "stream":
        pin = var(1, "Input", "v4float")  # per-eye position in -1..1 in .zw, from distort_vs_achromatic_se2*
        loads = re.findall(r"^\s*(%\w+) = OpLoad %v4float {}$".format(re.escape(pin)), asm, re.M)
        if len(loads) != 1:
            sys.exit("gen_holes_spv: expected one load of the position input, found %d" % len(loads))
        lay["pos"] = loads[0]
    return lay


def main():
    src, out = sys.argv[1], sys.argv[2]
    asm = open(src).read()
    lay = find_layout(asm)
    if asm.count(lay["store"]) != 1:
        sys.exit("gen_holes_spv: output store not unique")
    markers = [FUNC, EXT, "%int = OpTypeInt 32 1", "%uint = OpTypeInt 32 0", "%v2float = OpTypeVector %float 2",
               "%v3float = OpTypeVector %float 3"]
    if lay["kind"] == "stream":
        markers.append("%gl_Layer = OpVariable %_ptr_Input_uint Input")
    for marker in markers:
        if asm.count(marker) != 1:
            sys.exit("gen_holes_spv: marker not found: " + marker)

    deco = [
        "OpDecorate %hp_arr ArrayStride 16",
        "OpMemberDecorate %hp_pcs 0 Offset 0",
        "OpMemberDecorate %hp_pcs 1 Offset 64",
        "OpDecorate %hp_zarr ArrayStride 16",
        "OpDecorate %hp_sarr ArrayStride 16",
        "OpMemberDecorate %hp_pcs 2 Offset 80",
        "OpMemberDecorate %hp_pcs 3 Offset 208",
        "OpMemberDecorate %hp_pcs 4 Offset 240",
        "OpDecorate %hp_pcs Block",
    ]
    types = [
        "%hp_f1 = OpConstant %float 1",
        "%hp_half = OpConstant %float 0.5",
        "%hp_hv = OpConstantComposite %v2float %hp_half %hp_half",
        "%hp_u0 = OpConstant %uint 0",
        "%hp_u1 = OpConstant %uint 1",
        "%hp_u2 = OpConstant %uint 2",
        "%hp_u4 = OpConstant %uint 4",
        "%hp_i0 = OpConstant %int 0",
        "%hp_i1 = OpConstant %int 1",
        "%hp_i2 = OpConstant %int 2",
        "%hp_i3 = OpConstant %int 3",
        "%hp_i4 = OpConstant %int 4",
        "%hp_u8 = OpConstant %uint 8",
        "%hp_f0 = OpConstant %float 0",
        "%hp_fbig = OpConstant %float 1000",
        "%hp_feps = OpConstant %float 9.99999997e-07",
        "%hp_arr = OpTypeArray %v4float %hp_u4",
        "%hp_zarr = OpTypeArray %v4float %hp_u8",
        "%hp_sarr = OpTypeArray %v4float %hp_u2",
        "%hp_pcs = OpTypeStruct %hp_arr %v4float %hp_zarr %hp_sarr %v4float",
    ] + ["%hp_c{n} = OpConstant %uint {n}".format(n=n) for n in (3, 5, 6, 7)] + [
        "%hp_ppcs = OpTypePointer PushConstant %hp_pcs",
        "%hp_pv4 = OpTypePointer PushConstant %v4float",
        "%hp_pc = OpVariable %hp_ppcs PushConstant",
    ]
    if lay["kind"] == "fovea":
        # Premultiplied output (rgb * alpha, alpha); the engine's layer blends it with (DST_ALPHA, ONE_MINUS_SRC_ALPHA)
        # and keeps the destination alpha, so nothing is painted where the stream pass left the hole (alpha 0).
        code = [
            "%hp_src_a = OpCompositeExtract %float {v} 3".format(v=lay["value"]),
            "%hp_rgb = OpVectorShuffle %v3float {v} {v} 0 1 2".format(v=lay["value"]),
            "%hp_pm = OpVectorTimesScalar %v3float %hp_rgb %hp_src_a",
            "%hp_o0 = OpCompositeExtract %float %hp_pm 0",
            "%hp_o1 = OpCompositeExtract %float %hp_pm 1",
            "%hp_o2 = OpCompositeExtract %float %hp_pm 2",
            "%hp_out = OpCompositeConstruct %v4float %hp_o0 %hp_o1 %hp_o2 %hp_src_a",
            "OpStore {o} %hp_out".format(o=lay["out"]),
        ]
        return finish(asm, deco, types, code, lay, out)
    if "uv" in lay:
        code = ["%hp_uv = OpCopyObject %v2float {u}".format(u=lay["uv"])]
    else:
        code = [
            "%hp_zw = OpVectorShuffle %v2float {p} {p} 2 3".format(p=lay["pos"]),
            "%hp_uvh = OpVectorTimesScalar %v2float %hp_zw %hp_half",
            "%hp_uv = OpFAdd %v2float %hp_uvh %hp_hv",
        ]
    code += [
        ("%hp_eye = OpLoad %uint %gl_Layer" if lay["kind"] == "stream" else "%hp_eye = OpCopyObject %uint %hp_u0"),
        "%hp_e2 = OpIMul %uint %hp_eye %hp_u2",
        "%hp_e2b = OpIAdd %uint %hp_e2 %hp_u1",
        "%hp_pp = OpAccessChain %hp_pv4 %hp_pc %hp_i1",
        "%hp_par = OpLoad %v4float %hp_pp",
        "%hp_in = OpCompositeExtract %float %hp_par 0",
        "%hp_op = OpCompositeExtract %float %hp_par 1",
    ]
    for x, idx in (("a", "%hp_e2"), ("b", "%hp_e2b")):
        code += [
            "%hp_p{x} = OpAccessChain %hp_pv4 %hp_pc %hp_i0 {i}".format(x=x, i=idx),
            "%hp_h{x} = OpLoad %v4float %hp_p{x}".format(x=x),
            "%hp_c{x} = OpVectorShuffle %v2float %hp_h{x} %hp_h{x} 0 1".format(x=x),
            "%hp_k{x} = OpVectorShuffle %v2float %hp_h{x} %hp_h{x} 2 3".format(x=x),
            "%hp_d{x} = OpFSub %v2float %hp_uv %hp_c{x}".format(x=x),
            "%hp_s{x} = OpFMul %v2float %hp_d{x} %hp_k{x}".format(x=x),
            "%hp_l{x} = OpExtInst %float %1 Length %hp_s{x}".format(x=x),
            "%hp_a{x} = OpExtInst %float %1 SmoothStep %hp_in %hp_f1 %hp_l{x}".format(x=x),
        ]
    code += [
        "%hp_amin = OpExtInst %float %1 FMin %hp_aa %hp_ab",
        "%hp_ah = OpExtInst %float %1 FMix %hp_f1 %hp_amin %hp_op",
    ]
    code += zone_code()
    # Stream picture: Valve's (rgb, alpha) times the hole alpha. Alpha is 1 with the colour camera; the _ck variant
    # (no accessory) computes its own, which is kept outside the holes.
    code += [
        "%hp_vm = OpVectorTimesScalar %v4float {v} %hp_a".format(v=lay["value"]),
        "%hp_rgb = OpVectorShuffle %v3float %hp_vm %hp_vm 0 1 2",
        "%hp_o0 = OpCompositeExtract %float %hp_rgb 0",
        "%hp_o1 = OpCompositeExtract %float %hp_rgb 1",
        "%hp_o2 = OpCompositeExtract %float %hp_rgb 2",
        "%hp_o3 = OpCompositeExtract %float %hp_vm 3",
        "%hp_out = OpCompositeConstruct %v4float %hp_o0 %hp_o1 %hp_o2 %hp_o3",
        "OpStore {o} %hp_out".format(o=lay["out"]),
    ]
    finish(asm, deco, types, code, lay, out)


def zone_code():
    """The 4 zones: this eye's uv taken to each zone's plane by its homography, the signed distance to the zone's
    edge there (negative inside), and a soft edge of params.z metres outside it. A point behind the eye never opens."""
    u = {0: "%hp_u0", 1: "%hp_u1", 2: "%hp_u2", 3: "%hp_c3", 4: "%hp_u4", 5: "%hp_c5", 6: "%hp_c6", 7: "%hp_c7"}
    c = [
        "%hp_zf = OpCompositeExtract %float %hp_par 2",
        "%hp_znf = OpFNegate %float %hp_zf",
        "%hp_zop = OpCompositeExtract %float %hp_par 3",
        "%hp_uu = OpCompositeExtract %float %hp_uv 0",
        "%hp_vv = OpCompositeExtract %float %hp_uv 1",
        "%hp_pz22 = OpAccessChain %hp_pv4 %hp_pc %hp_i4",
        "%hp_z22 = OpLoad %v4float %hp_pz22",
    ]
    prev = "%hp_f1"
    for i in range(4):
        z = lambda n: "%hp_z{}_{}".format(i, n)
        c += [
            "{} = OpAccessChain %hp_pv4 %hp_pc %hp_i2 {}".format(z("pa"), u[2 * i]),
            "{} = OpLoad %v4float {}".format(z("a"), z("pa")),
            "{} = OpAccessChain %hp_pv4 %hp_pc %hp_i2 {}".format(z("pb"), u[2 * i + 1]),
            "{} = OpLoad %v4float {}".format(z("b"), z("pb")),
            "{} = OpAccessChain %hp_pv4 %hp_pc %hp_i3 {}".format(z("ps"), u[i // 2]),
            "{} = OpLoad %v4float {}".format(z("s"), z("ps")),
        ]
        h = {8: z("h8")}
        c.append("{} = OpCompositeExtract %float %hp_z22 {}".format(h[8], i))
        for k, (src, comp) in enumerate([("a", 0), ("a", 1), ("a", 2), ("a", 3), ("b", 0), ("b", 1), ("b", 2), ("b", 3)]):
            h[k] = z("h{}".format(k))
            c.append("{} = OpCompositeExtract %float {} {}".format(h[k], z(src), comp))
        # X = h00 u + h01 v + h02, Y = h10 u + h11 v + h12, W = h20 u + h21 v + 1
        for name, (a, b, k) in (("X", (0, 1, 2)), ("Y", (3, 4, 5)), ("W", (6, 7, 8))):
            c += [
                "{} = OpFMul %float {} %hp_uu".format(z(name + "1"), h[a]),
                "{} = OpFMul %float {} %hp_vv".format(z(name + "2"), h[b]),
                "{} = OpFAdd %float {} {}".format(z(name + "3"), z(name + "1"), z(name + "2")),
                "{} = OpFAdd %float {} {}".format(z(name), z(name + "3"), h[k]),
            ]
        c += [
            # divided by at least 1e-6: no NaN on the horizon line (W = 0); behind the eye is closed below
            "{} = OpExtInst %float %1 FMax {} %hp_feps".format(z("Wd"), z("W")),
            "{} = OpFDiv %float {} {}".format(z("x"), z("X"), z("Wd")),
            "{} = OpFDiv %float {} {}".format(z("y"), z("Y"), z("Wd")),
            "{} = OpCompositeExtract %float {} {}".format(z("hw"), z("s"), 2 * (i % 2)),
            "{} = OpCompositeExtract %float {} {}".format(z("hh"), z("s"), 2 * (i % 2) + 1),
            "{} = OpExtInst %float %1 FAbs {}".format(z("ax"), z("x")),
            "{} = OpExtInst %float %1 FAbs {}".format(z("ay"), z("y")),
            "{} = OpExtInst %float %1 FAbs {}".format(z("ahh"), z("hh")),
            "{} = OpFSub %float {} {}".format(z("dx"), z("ax"), z("hw")),
            "{} = OpFSub %float {} {}".format(z("dy"), z("ay"), z("ahh")),
            "{} = OpExtInst %float %1 FMax {} {}".format(z("dr"), z("dx"), z("dy")),
            "{} = OpCompositeConstruct %v2float {} {}".format(z("xy"), z("x"), z("y")),
            "{} = OpExtInst %float %1 Length {}".format(z("l"), z("xy")),
            "{} = OpFSub %float {} {}".format(z("dc"), z("l"), z("hw")),
            # circle: half height < 0
            "{} = OpExtInst %float %1 Step %hp_f0 {}".format(z("rs"), z("hh")),
            "{} = OpFSub %float %hp_f1 {}".format(z("ci"), z("rs")),
            "{} = OpExtInst %float %1 FMix {} {} {}".format(z("d0"), z("dr"), z("dc"), z("ci")),
            # behind the eye (W <= 0): far outside
            "{} = OpExtInst %float %1 Step %hp_f0 {}".format(z("fw"), z("W")),
            "{} = OpFSub %float %hp_f1 {}".format(z("bk"), z("fw")),
            "{} = OpFMul %float {} %hp_fbig".format(z("bd"), z("bk")),
            "{} = OpFAdd %float {} {}".format(z("d"), z("d0"), z("bd")),
            "{} = OpExtInst %float %1 SmoothStep %hp_znf %hp_f0 {}".format(z("al"), z("d")),
            "{} = OpExtInst %float %1 FMin {} {}".format(z("m"), prev, z("al")),
        ]
        prev = z("m")
    c += [
        "%hp_az = OpExtInst %float %1 FMix %hp_f1 {} %hp_zop".format(prev),
        "%hp_a = OpExtInst %float %1 FMin %hp_ah %hp_az",
    ]
    return c


def finish(asm, deco, types, code, lay, out):
    # Decorations go with the others (before the first type), types and constants before the function.
    first_type = asm.index("%void = OpTypeVoid") if "%void = OpTypeVoid" in asm else None
    if first_type is None:
        sys.exit("gen_holes_spv: no OpTypeVoid")
    line_start = asm.rfind("\n", 0, first_type) + 1
    asm = asm[:line_start] + "\n".join(deco) + "\n" + asm[line_start:]
    asm = asm.replace(FUNC, "\n".join(types) + "\n" + FUNC)
    asm = asm.replace(lay["store"], "\n".join(code))
    open(out, "w").write(asm)


if __name__ == "__main__":
    main()
