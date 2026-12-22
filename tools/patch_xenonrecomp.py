#!/usr/bin/env python3
"""
patch_xenonrecomp.py - XenonRecomp taught the instructions it left as traps in this title.

PLAN 2.4. Where XenonRecomp meets a form of an instruction it cannot translate, it writes
`__builtin_debugtrap()` in its place: running it kills the game. Six such places are in
Dragon Age: Origins' Title Update 7 code (recomp/generated/ppc_tu6):
  82AADBE0  blrl                     - a call through the link register (`mtlr r3; blrl`)
  82D9F030  vpkd3d128 type 3, pack 1 - two floats packed as two Xenos halves (D3D's)
  82DB4D58, 82DB4E60  vupkd3d128 type 3 - two Xenos halves unpacked (x, y; z 0, w 1)
  82EC2F60, 82EC3080  vupkd3d128 type 5 - four Xenos halves unpacked
The tour of every area never ran one, but a rare path would end the game without a word.
These edits translate them as Xenia's CPU does (xenia-canary, ppc_emit_altivec.cc and the
x64 backend's pack/unpack sequences, math.h's float_to_xenos_half/xenos_half_to_float):
  - Xenos halves have no infinity or NaN: exponent 31 is a number (up to 131008); a
    float that large or a NaN packs to 0x7FFF with its sign; packing truncates (no
    rounding) and flushes what would be a denormal half to zero; unpacking flushes
    denormal halves to zero.
  - vpkd3d128's pack and shift fields choose which words of the destination take the
    packed word, by Xenia's permute table; the others keep their value.
XenonRecomp keeps each vector byte-reversed (the PowerPC's element i is the host's
u32/f32[3 - i], halfword k the host's u16[7 - k]), as its own D3DCOLOR and NORMSHORT2
cases do.

PLAN 12.4 adds the build's symbol prefix to XenonRecomp itself (recompiler.h, main.cpp,
recompiler.cpp): DAORecomp's scripts/prefix_symbols.py, which renames the generated
code's symbols for the TU build (tu6_sub_...), done as each file is written, so the
device that makes the game's code (PLAN 12) needs no Python.

Applied in place to third_party/XenonRecomp after DAORecomp's patch_recompiler.py
(tools/bootstrap.py, step 4), as that script patches it; each edit a find/replace that
must match once, in groups that each carry a marker, and a file already holding a
group's marker is left as it is. The recompiler must then be built again and the title
recompiled (tools/recompile.py tu).

Usage:
  python tools/patch_xenonrecomp.py            patch (if not yet)
  python tools/patch_xenonrecomp.py --check    report only
"""
import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RECOMPILER_CPP = ROOT / "third_party" / "XenonRecomp" / "XenonRecomp" / "recompiler.cpp"
MARKER = "DAO/Warden (PLAN 2.4)"

# (what, find, replace)
EDITS = [
    ("blrl: a call through the link register",
     '    case PPC_INST_BLRL:\n'
     '        println("__builtin_debugtrap();");\n'
     '        break;\n',
     '    case PPC_INST_BLRL:\n'
     '        // DAO/Warden (PLAN 2.4): a call through the link register - the target read\n'
     '        // before the link register takes the return address, then as bctrl calls.\n'
     '        println("\\t{}.u64 = ctx.lr;", temp());\n'
     '        if (!config.skipLr)\n'
     '            println("\\tctx.lr = 0x{:X};", base + 4);\n'
     '        println("\\tPPC_CALL_INDIRECT_FUNC({}.u32);", temp());\n'
     '        csrState = CSRState::Unknown; // the call could change it\n'
     '        break;\n'),

    ("vpkd3d128 type 3: two floats packed as Xenos halves (FLOAT16_2)",
     '        default:\n'
     '            println("\\t__builtin_debugtrap();");\n'
     '            break;\n'
     '        }\n'
     '        break;\n'
     '\n'
     '    case PPC_INST_VPKSHUS:\n',
     '        case 3: // float16_2\n'
     '        {\n'
     '            // DAO/Warden (PLAN 2.4): x and y (the host\'s f32[3] and [2]) as Xenos\n'
     '            // halves, truncated - (x << 16) | y, the packed word - then placed as\n'
     '            // Xenia\'s permute table for the pack and shift says.\n'
     '            for (size_t i = 0; i < 2; i++)\n'
     '            {\n'
     '                println("\\t{}.u32 = {}.u32[{}] & 0x7FFFFFFF;", temp(), v(insn.operands[1]), 3 - i);\n'
     '                println("\\t{0}.u32 = {0}.u32 >= 0x47FFE000 ? 0x7FFF : ({0}.u32 < 0x38800000 ? 0 : ((({0}.u32 + 0xC8000000) >> 13) & 0x7FFF));", temp());\n'
     '                println("\\t{}.u32[{}] = {}.u32 | (({}.u32[{}] & 0x80000000) >> 16);", vTemp(), i, temp(), v(insn.operands[1]), 3 - i);\n'
     '            }\n'
     '            println("\\t{0}.u32 = ({1}.u32[0] << 16) | {1}.u32[1];", temp(), vTemp());\n'
     '            // Per pack (1: 32-bit, 2 and 3: 64-bit) and shift, each result word\n'
     '            // (x, y, z, w) as {from the packed value?, which word}; the packed\n'
     '            // value\'s words are 0, 0, 0 and the packed word.\n'
     '            static constexpr uint8_t kPermute[3][4][8] = {\n'
     '                {{0, 0, 0, 1, 0, 2, 1, 3}, {0, 0, 0, 1, 1, 3, 0, 3}, {0, 0, 1, 3, 0, 2, 0, 3}, {1, 3, 0, 1, 0, 2, 0, 3}},\n'
     '                {{0, 0, 0, 1, 1, 2, 1, 3}, {0, 0, 1, 2, 1, 3, 0, 3}, {1, 2, 1, 3, 0, 2, 0, 3}, {1, 3, 0, 1, 0, 2, 0, 3}},\n'
     '                {{0, 0, 0, 1, 1, 2, 1, 3}, {0, 0, 1, 2, 1, 3, 0, 3}, {1, 2, 1, 3, 0, 2, 0, 3}, {0, 0, 0, 1, 0, 2, 1, 2}},\n'
     '            };\n'
     '            const size_t pack = insn.operands[3], shift = insn.operands[4];\n'
     '            if (pack < 1 || pack > 3 || shift > 3)\n'
     '            {\n'
     '                fmt::println("Unexpected float16_2 pack instruction at {:X}", base);\n'
     '                println("\\t__builtin_debugtrap();");\n'
     '                break;\n'
     '            }\n'
     '            const uint8_t* control = kPermute[pack - 1][shift];\n'
     '            for (size_t word = 0; word < 4; word++)\n'
     '            {\n'
     '                const size_t from = control[word * 2], index = control[word * 2 + 1];\n'
     '                if (from)\n'
     '                    println("\\t{}.u32[{}] = {};", vTemp(), 3 - word, index == 3 ? fmt::format("{}.u32", temp()) : std::string("0"));\n'
     '                else\n'
     '                    println("\\t{}.u32[{}] = {}.u32[{}];", vTemp(), 3 - word, v(insn.operands[0]), 3 - index);\n'
     '            }\n'
     '            println("\\t{} = {};", v(insn.operands[0]), vTemp());\n'
     '            break;\n'
     '        }\n'
     '\n'
     '        default:\n'
     '            println("\\t__builtin_debugtrap();");\n'
     '            break;\n'
     '        }\n'
     '        break;\n'
     '\n'
     '    case PPC_INST_VPKSHUS:\n'),

    ("vupkd3d128 types 3 and 5: Xenos halves unpacked (FLOAT16_2, FLOAT16_4)",
     '        default:\n'
     '            println("\\t__builtin_debugtrap();");\n'
     '            break;\n'
     '        }\n'
     '        break;\n'
     '\n'
     '    case PPC_INST_VUPKHSB:\n',
     '        case 3: // float16_2\n'
     '        case 5: // float16_4\n'
     '        {\n'
     '            // DAO/Warden (PLAN 2.4): Xenos halves to floats, a denormal half to zero:\n'
     '            // float16_2 x and y from halfwords 6 and 7 (the host\'s u16[1] and [0]),\n'
     '            // z 0 and w 1; float16_4 each element from halfwords 4-7 (the host\'s\n'
     '            // f32[j] from u16[j]). Into the scratch vector first: the source may be\n'
     '            // the destination.\n'
     '            const bool four = (insn.operands[2] >> 2) == 5;\n'
     '            for (size_t j = 0; j < (four ? 4 : 2); j++)\n'
     '            {\n'
     '                const size_t from = four ? j : 1 - j, to = four ? j : 3 - j;\n'
     '                println("\\t{}.u32 = {}.u16[{}];", temp(), v(insn.operands[1]), from);\n'
     '                println("\\t{0}.u32[{1}] = ({2}.u32 & 0x7C00) ? ((({2}.u32 & 0x8000) << 16) | (((({2}.u32 >> 10) & 0x1F) + 112) << 23) | (({2}.u32 & 0x3FF) << 13)) : (({2}.u32 & 0x8000) << 16);", vTemp(), to, temp());\n'
     '            }\n'
     '            if (!four)\n'
     '            {\n'
     '                println("\\t{}.u32[1] = 0x00000000;", vTemp());\n'
     '                println("\\t{}.u32[0] = 0x3F800000;", vTemp());\n'
     '            }\n'
     '            println("\\t{} = {};", v(insn.operands[0]), vTemp());\n'
     '            break;\n'
     '        }\n'
     '\n'
     '        default:\n'
     '            println("\\t__builtin_debugtrap();");\n'
     '            break;\n'
     '        }\n'
     '        break;\n'
     '\n'
     '    case PPC_INST_VUPKHSB:\n'),
]


# PLAN 12.4: the build's own names, given as XenonRecomp writes each file - DAORecomp's
# scripts/prefix_symbols.py in C++, because the device that makes the game's code (the
# published APK does, PLAN 12) has no Python. tools/recompile.py passes the prefix (tu6)
# as XenonRecomp's third argument; the files come out byte for byte as the script made
# them (checked against the script's output when this was written).
PREFIX_MARKER = "DAO/Warden (PLAN 12.4)"

PREFIX_FUNCTION = r'''// DAO/Warden (PLAN 12.4): DAORecomp's scripts/prefix_symbols.py as each file is written,
// its four rules in one pass - sub_XXXXXXXX (after __imp__ too) unless prefixed already;
// the register save and restore helpers (__restgprlr_14 to __tu6_restgprlr_14); the entry
// point (_xstart); PPCFuncMappings. Imports (__imp__<export>) keep their names.
static std::string ApplySymbolPrefix(const std::string& in, const std::string& prefix)
{
    auto alnum = [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    auto word = [&](char c) { return alnum(c) || c == '_'; };
    auto upperHex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); };
    const std::string mine = prefix + "_";
    const size_t n = in.size();
    std::string result;
    result.reserve(n + n / 8);
    size_t i = 0;
    while (i < n)
    {
        const char c = in[i];
        const bool afterAlnum = i > 0 && alnum(in[i - 1]);
        if (c == 's' && !afterAlnum && i + 12 <= n && in.compare(i, 4, "sub_") == 0 &&
            !(i >= mine.size() && in.compare(i - mine.size(), mine.size(), mine) == 0))
        {
            bool hex = true;
            for (size_t k = 4; k < 12; k++)
                hex = hex && upperHex(in[i + k]);
            if (hex && (i + 12 == n || !word(in[i + 12])))
            {
                result += mine;
                result += "sub_";
                i += 4;
                continue;
            }
        }
        if (c == '_' && !afterAlnum && in.compare(i, 2, "__") == 0)
        {
            size_t j = i + 2;
            std::string_view kind, set;
            for (std::string_view k : {std::string_view("rest"), std::string_view("save")})
                if (in.compare(j, k.size(), k) == 0)
                    kind = k;
            if (!kind.empty())
            {
                j += kind.size();
                for (std::string_view s : {std::string_view("gprlr"), std::string_view("fpr"), std::string_view("vmx")})
                    if (in.compare(j, s.size(), s) == 0)
                        set = s;
            }
            if (!set.empty() && j + set.size() < n && in[j + set.size()] == '_')
            {
                const size_t digits = j + set.size() + 1;
                size_t end = digits;
                while (end < n && in[end] >= '0' && in[end] <= '9')
                    end++;
                if (end > digits && (end == n || !word(in[end])))
                {
                    result += "__";
                    result += mine;
                    result += kind;
                    result += set;
                    result += '_';
                    result.append(in, digits, end - digits);
                    i = end;
                    continue;
                }
            }
        }
        if (c == '_' && !afterAlnum && in.compare(i, 7, "_xstart") == 0 && (i + 7 == n || !word(in[i + 7])))
        {
            result += '_';
            result += mine;
            result += "xstart";
            i += 7;
            continue;
        }
        if (c == 'P' && !(i > 0 && word(in[i - 1])) && in.compare(i, 15, "PPCFuncMappings") == 0 &&
            (i + 15 == n || !word(in[i + 15])))
        {
            result += "PPCFuncMappings_";
            result += prefix;
            i += 15;
            continue;
        }
        result += c;
        i++;
    }
    return result;
}

'''

PREFIX_EDITS_H = [
    ("the prefix, a member of the recompiler",
     '    std::string out;\n'
     '    size_t cppFileIndex = 0;\n'
     '    RecompilerConfig config;\n',
     '    std::string out;\n'
     '    size_t cppFileIndex = 0;\n'
     '    RecompilerConfig config;\n'
     '    // DAO/Warden (PLAN 12.4): the names\' prefix (tu6), empty for none.\n'
     '    std::string symbolPrefix;\n'),
]

PREFIX_EDITS_MAIN = [
    ("the prefix from a third argument",
     '        recompiler.Recompile(headerFilePath);\n',
     '        // DAO/Warden (PLAN 12.4): a third argument names the build\'s prefix.\n'
     '        if (argc > 3)\n'
     '            recompiler.symbolPrefix = argv[3];\n'
     '        recompiler.Recompile(headerFilePath);\n'),
]

PREFIX_EDITS_CPP = [
    ("the prefix applied as each file is written",
     'void Recompiler::SaveCurrentOutData(const std::string_view& name)\n'
     '{\n'
     '    if (!out.empty())\n'
     '    {\n',
     PREFIX_FUNCTION +
     'void Recompiler::SaveCurrentOutData(const std::string_view& name)\n'
     '{\n'
     '    if (!out.empty())\n'
     '    {\n'
     '        if (!symbolPrefix.empty())\n'
     '            out = ApplySymbolPrefix(out, symbolPrefix);\n'),
]

# DAI Phase 1 (docs/DAI-PLAN.md): the instructions Dragon Age: Inquisition's modules use
# that XenonRecomp left unrecognized at the first recompile (docs/data/dai-recompile-gaps.md),
# added before the switch's default, and the CR6 result of vcmpgtub./vcmpgtuh. Checked
# against a big-endian model of each instruction by tools/dai/test_vmx_ops.py.
DAI_MARKER = "DAI Phase 1 instructions"

DAI_CASES = r'''    // DAI Phase 1 instructions (tools/patch_xenonrecomp.py): the forms Dragon Age:
    // Inquisition's code uses that XenonRecomp left unrecognized. Vectors are kept
    // byte-reversed: the PowerPC's element i is the host's u32[3 - i], u16[7 - i],
    // u8[15 - i], and the 128-bit big-endian value is the host's little-endian one.
    case PPC_INST_VANDC:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_andnot_si128(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[2]), v(insn.operands[1]));
        break;

    case PPC_INST_VNOR:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_xor_si128(simde_mm_or_si128(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)), simde_mm_set1_epi32(-1)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        break;

    case PPC_INST_VSUBUBM:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_sub_epi8(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        break;

    case PPC_INST_VSUBUWM:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_sub_epi32(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        break;

    case PPC_INST_VSUBUWS:
        for (size_t i = 0; i < 4; i++)
            println("\t{}.u32[{}] = {}.u32[{}] > {}.u32[{}] ? {}.u32[{}] - {}.u32[{}] : 0;", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VADDSBS:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_adds_epi8(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        break;

    case PPC_INST_VAVGUH:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_avg_epu16(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        break;

    case PPC_INST_VMAXSH:
    case PPC_INST_VMAXUB:
    case PPC_INST_VMAXUH:
    case PPC_INST_VMINSH:
    case PPC_INST_VMINSW:
    case PPC_INST_VMINUB:
    case PPC_INST_VMINUH:
    {
        const char* op =
            insn.opcode->id == PPC_INST_VMAXSH ? "max_epi16" :
            insn.opcode->id == PPC_INST_VMAXUB ? "max_epu8" :
            insn.opcode->id == PPC_INST_VMAXUH ? "max_epu16" :
            insn.opcode->id == PPC_INST_VMINSH ? "min_epi16" :
            insn.opcode->id == PPC_INST_VMINSW ? "min_epi32" :
            insn.opcode->id == PPC_INST_VMINUB ? "min_epu8" : "min_epu16";
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_{}(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), op, v(insn.operands[1]), v(insn.operands[2]));
        break;
    }

    case PPC_INST_VSPLTISH:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u16, simde_mm_set1_epi16(short(0x{:X})));", v(insn.operands[0]), insn.operands[1] & 0xFFFF);
        break;

    // Per-element shifts and rotates: each element's count is the low bits of the same
    // element of vB, so the host's order does not matter.
    case PPC_INST_VSLH:
        for (size_t i = 0; i < 8; i++)
            println("\t{}.u16[{}] = uint16_t({}.u16[{}] << ({}.u16[{}] & 0xF));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VSRH:
        for (size_t i = 0; i < 8; i++)
            println("\t{}.u16[{}] = uint16_t({}.u16[{}] >> ({}.u16[{}] & 0xF));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VSRAH:
        for (size_t i = 0; i < 8; i++)
            println("\t{}.s16[{}] = int16_t({}.s16[{}] >> ({}.u16[{}] & 0xF));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VSRB:
        for (size_t i = 0; i < 16; i++)
            println("\t{}.u8[{}] = uint8_t({}.u8[{}] >> ({}.u8[{}] & 0x7));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VSRAB:
        for (size_t i = 0; i < 16; i++)
            println("\t{}.s8[{}] = int8_t({}.s8[{}] >> ({}.u8[{}] & 0x7));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VRLH:
        for (size_t i = 0; i < 8; i++)
            println("\t{}.u16[{}] = uint16_t(({}.u16[{}] << ({}.u16[{}] & 0xF)) | ({}.u16[{}] >> ((16 - ({}.u16[{}] & 0xF)) & 0xF)));", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    case PPC_INST_VRLW:
    case PPC_INST_VRLW128:
        for (size_t i = 0; i < 4; i++)
            println("\t{}.u32[{}] = __builtin_rotateleft32({}.u32[{}], {}.u32[{}] & 0x1F);", v(insn.operands[0]), i, v(insn.operands[1]), i, v(insn.operands[2]), i);
        break;

    // Whole-vector shifts: the count is in the PowerPC's byte 15, the host's u8[0].
    case PPC_INST_VSL:
        println("\t{}.u32 = {}.u8[0] & 0x7;", temp(), v(insn.operands[2]));
        println("\t{} = {};", vTemp(), v(insn.operands[1]));
        println("\t{}.u64[1] = ({}.u64[1] << {}.u32) | (({}.u64[0] >> 1) >> (63 - {}.u32));", v(insn.operands[0]), vTemp(), temp(), vTemp(), temp());
        println("\t{}.u64[0] = {}.u64[0] << {}.u32;", v(insn.operands[0]), vTemp(), temp());
        break;

    case PPC_INST_VSLO:
    case PPC_INST_VSLO128:
        println("\t{}.u32 = ({}.u8[0] >> 3) & 0xF;", temp(), v(insn.operands[2]));
        println("\t{} = {};", vTemp(), v(insn.operands[1]));
        println("\tfor (uint32_t i = 0; i < 16; i++) {}.u8[i] = i >= {}.u32 ? {}.u8[i - {}.u32] : 0;", v(insn.operands[0]), temp(), vTemp(), temp());
        break;

    case PPC_INST_VSRO:
    case PPC_INST_VSRO128:
        println("\t{}.u32 = ({}.u8[0] >> 3) & 0xF;", temp(), v(insn.operands[2]));
        println("\t{} = {};", vTemp(), v(insn.operands[1]));
        println("\tfor (uint32_t i = 0; i < 16; i++) {}.u8[i] = i + {}.u32 < 16 ? {}.u8[i + {}.u32] : 0;", v(insn.operands[0]), temp(), vTemp(), temp());
        break;

    // Compares; the record forms set CR6 (all true: lt, none true: eq).
    case PPC_INST_VCMPGTUW:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epi32(simde_mm_xor_si128(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_set1_epi32(int(0x80000000))), simde_mm_xor_si128(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_set1_epi32(int(0x80000000)))));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.setFromMask(simde_mm_load_ps({}.f32), 0xF);", cr(6), v(insn.operands[0]));
        break;

    case PPC_INST_VCMPGTSW:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epi32(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.setFromMask(simde_mm_load_ps({}.f32), 0xF);", cr(6), v(insn.operands[0]));
        break;

    case PPC_INST_VCMPGTSH:
    case PPC_INST_VCMPEQUH:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_{}(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), insn.opcode->id == PPC_INST_VCMPGTSH ? "cmpgt_epi16" : "cmpeq_epi16", v(insn.operands[1]), v(insn.operands[2]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.setFromMask(simde_mm_load_si128((simde__m128i*){}.u8), 0xFFFF);", cr(6), v(insn.operands[0]));
        break;

    // Saturating packs: the PowerPC's vA fills the host's high half, vB the low half.
    case PPC_INST_VPKSHSS:
    case PPC_INST_VPKSHSS128:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_packs_epi16(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[2]), v(insn.operands[1]));
        break;

    case PPC_INST_VPKSWUS:
    case PPC_INST_VPKSWUS128:
        println("\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_packus_epi32(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[2]), v(insn.operands[1]));
        break;

    case PPC_INST_VPKUWUS128:
        for (size_t i = 0; i < 8; i++)
        {
            const auto src = v(insn.operands[i < 4 ? 2 : 1]);
            println("\t{}.u16[{}] = {}.u32[{}] > 0xFFFF ? 0xFFFF : uint16_t({}.u32[{}]);", vTemp(), i, src, i & 3, src, i & 3);
        }
        println("\t{} = {};", v(insn.operands[0]), vTemp());
        break;

    case PPC_INST_VPKUHUS128:
        for (size_t i = 0; i < 16; i++)
        {
            const auto src = v(insn.operands[i < 8 ? 2 : 1]);
            println("\t{}.u8[{}] = {}.u16[{}] > 0xFF ? 0xFF : uint8_t({}.u16[{}]);", vTemp(), i, src, i & 7, src, i & 7);
        }
        println("\t{} = {};", v(insn.operands[0]), vTemp());
        break;

    case PPC_INST_VCTUXS:
        printSetFlushMode(true);
        for (size_t i = 0; i < 4; i++)
        {
            println("\t{}.f64 = double({}.f32[{}]) * {}.0;", temp(), v(insn.operands[1]), i, 1u << insn.operands[2]);
            println("\t{}.u32[{}] = !({}.f64 > 0.0) ? 0 : {}.f64 >= 4294967295.0 ? 0xFFFFFFFF : uint32_t({}.f64);", v(insn.operands[0]), i, temp(), temp(), temp());
        }
        break;

    case PPC_INST_VRFIP:
    case PPC_INST_VRFIP128:
        printSetFlushMode(true);
        println("\tsimde_mm_store_ps({}.f32, simde_mm_round_ps(simde_mm_load_ps({}.f32), SIMDE_MM_FROUND_TO_POS_INF | SIMDE_MM_FROUND_NO_EXC));", v(insn.operands[0]), v(insn.operands[1]));
        break;

    // Scalar forms.
    case PPC_INST_LDUX:
    case PPC_INST_LHAUX:
        println("\t{} = {}.u32 + {}.u32;", ea(), r(insn.operands[1]), r(insn.operands[2]));
        if (insn.opcode->id == PPC_INST_LDUX)
            println("\t{}.u64 = PPC_LOAD_U64({});", r(insn.operands[0]), ea());
        else
            println("\t{}.s64 = int16_t(PPC_LOAD_U16({}));", r(insn.operands[0]), ea());
        println("\t{}.u32 = {};", r(insn.operands[1]), ea());
        break;

    case PPC_INST_MULHD:
        println("\t{}.s64 = int64_t((__int128({}.s64) * __int128({}.s64)) >> 64);", r(insn.operands[0]), r(insn.operands[1]), r(insn.operands[2]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.compare<int64_t>({}.s64, 0, {});", cr(0), r(insn.operands[0]), xer());
        break;

    case PPC_INST_MULHDU:
        println("\t{}.u64 = uint64_t((static_cast<unsigned __int128>({}.u64) * {}.u64) >> 64);", r(insn.operands[0]), r(insn.operands[1]), r(insn.operands[2]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.compare<int64_t>({}.s64, 0, {});", cr(0), r(insn.operands[0]), xer());
        break;

    case PPC_INST_RLDCR:
        println("\t{}.u64 = __builtin_rotateleft64({}.u64, {}.u8 & 0x3F) & 0x{:X};", r(insn.operands[0]), r(insn.operands[1]), r(insn.operands[2]), ComputeMask(0, insn.operands[3]));
        if (strchr(insn.opcode->name, '.'))
            println("\t{}.compare<int64_t>({}.s64, 0, {});", cr(0), r(insn.operands[0]), xer());
        break;

    case PPC_INST_CROR:
    case PPC_INST_CRORC:
    case PPC_INST_CRMOVE:
    {
        // operands { BT, BA, BB }: CR bits, cr[n / 4]'s lt/gt/eq/so; crmove is cror
        // with BB = BA
        static constexpr const char* bits[] = { "lt", "gt", "eq", "so" };
        const uint32_t bb = insn.opcode->id == PPC_INST_CRMOVE ? insn.operands[1] : insn.operands[2];
        println("\t{}.{} = {}.{} | {}{}.{};", cr(insn.operands[0] / 4), bits[insn.operands[0] % 4],
            cr(insn.operands[1] / 4), bits[insn.operands[1] % 4],
            insn.opcode->id == PPC_INST_CRORC ? "!" : "", cr(bb / 4), bits[bb % 4]);
        break;
    }

'''

DAI_EDITS = [
    ("vcmpgtub.: CR6 from the result",
     '        println("\\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epu8(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));\n'
     '        break;\n',
     '        println("\\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epu8(simde_mm_load_si128((simde__m128i*){}.u8), simde_mm_load_si128((simde__m128i*){}.u8)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));\n'
     '        if (strchr(insn.opcode->name, \'.\'))\n'
     '            println("\\t{}.setFromMask(simde_mm_load_si128((simde__m128i*){}.u8), 0xFFFF);", cr(6), v(insn.operands[0]));\n'
     '        break;\n'),

    ("vcmpgtuh.: CR6 from the result",
     '        println("\\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epu16(simde_mm_load_si128((simde__m128i*){}.u16), simde_mm_load_si128((simde__m128i*){}.u16)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));\n'
     '        break;\n',
     '        println("\\tsimde_mm_store_si128((simde__m128i*){}.u8, simde_mm_cmpgt_epu16(simde_mm_load_si128((simde__m128i*){}.u16), simde_mm_load_si128((simde__m128i*){}.u16)));", v(insn.operands[0]), v(insn.operands[1]), v(insn.operands[2]));\n'
     '        if (strchr(insn.opcode->name, \'.\'))\n'
     '            println("\\t{}.setFromMask(simde_mm_load_si128((simde__m128i*){}.u8), 0xFFFF);", cr(6), v(insn.operands[0]));\n'
     '        break;\n'),

    ("the missing vector and scalar forms, before the switch's default",
     '    default:\n'
     '        return false;\n'
     '    }\n',
     DAI_CASES +
     '    default:\n'
     '        return false;\n'
     '    }\n'),
]

# DAI Phase 1, second part: the warnings the second recompile still printed in DA3.Main.
#  - vpkd3d128 float16_4 with a pack or shift other than upstream's one case (pack 2,
#    shift 0 to 2): the four halves (converted as upstream does) form the packed value's
#    words 2 (x, y) and 3 (z, w), placed by Xenia's permute table for any pack and shift,
#    as the float16_2 case above does. Upstream's own case gives the same words.
#  - rlwimi. sets CR0.
DAI2_MARKER = "DAI Phase 1 float16_4 and rlwimi."

DAI2_EDITS = [
    ("vpkd3d128 float16_4: any pack and shift",
     '            if (insn.operands[3] != 2 || insn.operands[4] > 2)\n'
     '                fmt::println("Unexpected float16_4 pack instruction at {:X}", base);\n',
     '            // DAI Phase 1 float16_4 and rlwimi. (tools/patch_xenonrecomp.py): the halves\n'
     '            // go to the temp vector\'s u16[4 + i], then the permute below places them.\n'
     '            if (insn.operands[3] < 1 || insn.operands[3] > 3)\n'
     '            {\n'
     '                fmt::println("Unexpected float16_4 pack instruction at {:X}", base);\n'
     '                println("\\t__builtin_debugtrap();");\n'
     '                break;\n'
     '            }\n'),
    ("vpkd3d128 float16_4: each half to the temp vector",
     'v(insn.operands[0]), i+(2*insn.operands[4]), vTemp(), temp());',
     'vTemp(), 4 + i, vTemp(), temp());'),
    ("vpkd3d128 float16_4: its sign, then the permute",
     'v(insn.operands[0]), i+(2*insn.operands[4]), v(insn.operands[1]), i);\n'
     '            }\n'
     '            break;\n',
     'vTemp(), 4 + i, v(insn.operands[1]), i);\n'
     '            }\n'
     '            {\n'
     '                // The packed value\'s words: 0, 0, (x << 16) | y, (z << 16) | w - the\n'
     '                // temp vector\'s u32[3] and u32[2]. Per pack (1: 32-bit, 2 and 3: 64-bit)\n'
     '                // and shift, each result word as {from the packed value?, which word}.\n'
     '                static constexpr uint8_t kPermute4[3][4][8] = {\n'
     '                    {{0, 0, 0, 1, 0, 2, 1, 3}, {0, 0, 0, 1, 1, 3, 0, 3}, {0, 0, 1, 3, 0, 2, 0, 3}, {1, 3, 0, 1, 0, 2, 0, 3}},\n'
     '                    {{0, 0, 0, 1, 1, 2, 1, 3}, {0, 0, 1, 2, 1, 3, 0, 3}, {1, 2, 1, 3, 0, 2, 0, 3}, {1, 3, 0, 1, 0, 2, 0, 3}},\n'
     '                    {{0, 0, 0, 1, 1, 2, 1, 3}, {0, 0, 1, 2, 1, 3, 0, 3}, {1, 2, 1, 3, 0, 2, 0, 3}, {0, 0, 0, 1, 0, 2, 1, 2}},\n'
     '                };\n'
     '                const uint8_t* control = kPermute4[insn.operands[3] - 1][insn.operands[4] & 3];\n'
     '                for (size_t word = 0; word < 4; word++)\n'
     '                {\n'
     '                    const size_t from = control[word * 2], index = control[word * 2 + 1];\n'
     '                    if (from)\n'
     '                        println("\\t{}.u32[{}] = {};", v(insn.operands[0]), 3 - word, index >= 2 ? fmt::format("{}.u32[{}]", vTemp(), 5 - index) : std::string("0"));\n'
     '                    else if (index != word)\n'
     '                        println("\\t{}.u32[{}] = {}.u32[{}];", v(insn.operands[0]), 3 - word, v(insn.operands[0]), 3 - index);\n'
     '                }\n'
     '            }\n'
     '            break;\n'),
    ("rlwimi.: CR0 from the result",
     '        println("\\t{}.u64 = (__builtin_rotateleft32({}.u32, {}) & 0x{:X}) | ({}.u64 & 0x{:X});", r(insn.operands[0]), r(insn.operands[1]), insn.operands[2], mask, r(insn.operands[0]), ~mask);\n'
     '        break;\n',
     '        println("\\t{}.u64 = (__builtin_rotateleft32({}.u32, {}) & 0x{:X}) | ({}.u64 & 0x{:X});", r(insn.operands[0]), r(insn.operands[1]), insn.operands[2], mask, r(insn.operands[0]), ~mask);\n'
     '        if (strchr(insn.opcode->name, \'.\'))\n'
     '            println("\\t{}.compare<int32_t>({}.s32, 0, {});", cr(0), r(insn.operands[0]), xer());\n'
     '        break;\n'),
]

# DAI Phase 2: XenonAnalyse finds no jump table in any of Inquisition's modules - its
# compiler orders a table's instructions differently from the four patterns XenonAnalyse
# knows - so every switch became an indirect call to a garbage address (the launcher's
# printf faulted on its first format character). This group replaces the pattern scan
# with one that starts at each bctr and follows the instructions before it.
DAI_JT_MARKER = "DAI jump tables"

DAI_JT_EDITS = [
    ("jump tables: from each bctr, not four fixed patterns",
     '    println("# ---- ABSOLUTE JUMPTABLE ----");\n    scanPattern(absoluteSwitch, std::size(absoluteSwitch), SWITCH_ABSOLUTE);\n\n    println("# ---- COMPUTED JUMPTABLE ----");\n    scanPattern(computedSwitch, std::size(computedSwitch), SWITCH_COMPUTED);\n\n    println("# ---- OFFSETED JUMPTABLE ----");\n    scanPattern(offsetSwitch, std::size(offsetSwitch), SWITCH_BYTEOFFSET);\n    scanPattern(wordOffsetSwitch, std::size(wordOffsetSwitch), SWITCH_SHORTOFFSET);\n',
     '    println("# ---- JUMPTABLES (DAI jump tables: from each bctr) ----");\n' + '    // DAI jump tables (tools/patch_xenonrecomp.py): Inquisition\'s compiler schedules a\n    // table\'s instructions differently from the four fixed patterns above (the shift\n    // before the table\'s addi, a nop before the add), so none of them matched and no\n    // table was found in any of its modules. This finds every bctr instead, takes the\n    // bound from the cmplwi/bgt before it (ScanTable), and runs the instructions between\n    // the bgt and the bctr over a few symbolic values: a constant (lis/addi/li), the\n    // index scaled (rlwinm), a load from a table at a constant (lwzx/lhzx/lbzx), shifted\n    // (rlwinm), plus a constant base (add). What reaches mtctr says the table\'s kind.\n    // Each table is keyed by its bctr\'s address, which the recompiler reaches before\n    // it translates that bctr.\n    {\n        enum Kind { kUnknown, kConst, kIndex, kLoad, kTarget };\n        struct Value { Kind kind = kUnknown; uint32_t value = 0; uint32_t size = 0; uint32_t shift = 0; };\n        size_t found = 0;\n        for (const auto& section : image.sections)\n        {\n            if (!(section.flags & SectionFlags_Code))\n                continue;\n            const uint32_t* words = (const uint32_t*)section.data;\n            const size_t count = section.size / 4;\n            ppc_insn insn;\n            for (size_t i = 0; i < count; i++)\n            {\n                ppc::Disassemble(&words[i], section.base + i * 4, insn);\n                if (insn.opcode == nullptr || insn.opcode->id != PPC_INST_BCTR)\n                    continue;\n                const size_t bctr = section.base + i * 4;\n                SwitchTable table{};\n                ScanTable(&words[i], bctr, table);\n                if (table.base == 0)\n                    continue;\n                // ScanTable stopped at the cmplwi: its address is table.base minus the\n                // distance walked; find it again, and the bgt after it.\n                size_t start = 0;\n                for (size_t back = 1; back < 32 && back <= i; back++)\n                {\n                    ppc::Disassemble(&words[i - back], bctr - back * 4, insn);\n                    if (insn.opcode && insn.opcode->id == PPC_INST_CMPLWI && insn.operands[1] == table.r)\n                    {\n                        start = i - back;\n                        break;\n                    }\n                }\n                if (start == 0)\n                    continue;\n                Value regs[32];\n                uint32_t targetBase[32] = {};\n                regs[table.r].kind = kIndex;\n                regs[table.r].value = 1;\n                uint32_t ctr = 32;\n                bool bad = false;\n                for (size_t k = start + 1; k < i && !bad; k++)\n                {\n                    ppc::Disassemble(&words[k], section.base + k * 4, insn);\n                    if (insn.opcode == nullptr) { bad = true; break; }\n                    const auto& o = insn.operands;\n                    switch (insn.opcode->id)\n                    {\n                    case PPC_INST_NOP:\n                    case PPC_INST_BGT:\n                    case PPC_INST_BLE:\n                    case PPC_INST_CMPLWI:\n                        break;\n                    case PPC_INST_LIS:\n                        regs[o[0]] = { kConst, uint32_t(o[1]) << 16 };\n                        break;\n                    case PPC_INST_LI:\n                        regs[o[0]] = { kConst, uint32_t(int32_t(o[1])) };\n                        break;\n                    case PPC_INST_ADDI:\n                        if (o[1] == 0)\n                            regs[o[0]] = { kConst, uint32_t(int32_t(o[2])) };\n                        else if (regs[o[1]].kind == kConst)\n                            regs[o[0]] = { kConst, regs[o[1]].value + uint32_t(int32_t(o[2])) };\n                        else\n                            regs[o[0]] = {};\n                        break;\n                    case PPC_INST_MR:\n                        regs[o[0]] = regs[o[1]];\n                        targetBase[o[0]] = targetBase[o[1]];\n                        break;\n                    case PPC_INST_RLWINM:\n                    {\n                        const Value s = regs[o[1]];\n                        // A left shift that only clears the bits shifted in.\n                        const bool shift_only = o[3] == 0 && o[4] == 31 - o[2];\n                        if (s.kind == kIndex && (shift_only || o[2] == 0))\n                            regs[o[0]] = { kIndex, s.value << o[2] };\n                        else if (s.kind == kLoad && shift_only)\n                            regs[o[0]] = { kLoad, s.value, s.size, s.shift + uint32_t(o[2]) };\n                        else\n                            regs[o[0]] = {};\n                        break;\n                    }\n                    case PPC_INST_LWZX:\n                    case PPC_INST_LHZX:\n                    case PPC_INST_LBZX:\n                    {\n                        const uint32_t size = insn.opcode->id == PPC_INST_LWZX ? 4 : insn.opcode->id == PPC_INST_LHZX ? 2 : 1;\n                        const Value a = regs[o[1]], b = regs[o[2]];\n                        const Value* c = a.kind == kConst ? &a : b.kind == kConst ? &b : nullptr;\n                        const Value* x = a.kind == kIndex ? &a : b.kind == kIndex ? &b : nullptr;\n                        if (c && x && x->value == size)\n                            regs[o[0]] = { kLoad, c->value, size, 0 };\n                        else\n                            regs[o[0]] = {};\n                        break;\n                    }\n                    case PPC_INST_ADD:\n                    {\n                        const Value a = regs[o[1]], b = regs[o[2]];\n                        const Value* c = a.kind == kConst ? &a : b.kind == kConst ? &b : nullptr;\n                        const Value* l = a.kind == kLoad ? &a : b.kind == kLoad ? &b : nullptr;\n                        if (c && l && l->size < 4)\n                        {\n                            regs[o[0]] = { kTarget, l->value, l->size, l->shift };\n                            targetBase[o[0]] = c->value;\n                        }\n                        else\n                        {\n                            regs[o[0]] = {};\n                        }\n                        break;\n                    }\n                    case PPC_INST_MTCTR:\n                        ctr = o[0];\n                        break;\n                    default:\n                        // Anything else that may write a register makes it unknown.\n                        if (insn.opcode->operands[0] != 0 && o[0] < 32)\n                            regs[o[0]] = {};\n                        break;\n                    }\n                }\n                if (bad || ctr >= 32)\n                    continue;\n                const Value v = regs[ctr];\n                if (v.kind == kLoad && v.size == 4 && v.shift == 0)\n                {\n                    const auto* entries = (const be<uint32_t>*)image.Find(v.value);\n                    if (!entries)\n                        continue;\n                    for (size_t n = 0; n < table.labels.size(); n++)\n                        table.labels[n] = entries[n];\n                }\n                else if (v.kind == kTarget)\n                {\n                    const uint32_t base = targetBase[ctr];\n                    for (size_t n = 0; n < table.labels.size(); n++)\n                    {\n                        uint32_t entry;\n                        if (v.size == 2)\n                        {\n                            const auto* entries = (const be<uint16_t>*)image.Find(v.value);\n                            if (!entries) { bad = true; break; }\n                            entry = entries[n];\n                        }\n                        else\n                        {\n                            const auto* entries = (const uint8_t*)image.Find(v.value);\n                            if (!entries) { bad = true; break; }\n                            entry = entries[n];\n                        }\n                        table.labels[n] = base + (entry << v.shift);\n                    }\n                    if (bad)\n                        continue;\n                }\n                else\n                {\n                    fmt::println("bctr at {:X}: a bounded table this scanner does not follow", bctr);\n                    continue;\n                }\n                table.base = bctr;\n                printTable(table);\n                switches.emplace_back(std::move(table));\n                ++found;\n            }\n        }\n        fmt::println("{} jump tables", found);\n    }\n'),
]

DAI_JT_RECOMP_EDITS = [
    ("jump tables: a switch's functions reach its cases",
     '    std::sort(functions.begin(), functions.end(), [](auto& lhs, auto& rhs) { return lhs.base < rhs.base; });\n}\n\nbool Recompiler::Recompile(',
     '    // DAI jump tables (tools/patch_xenonrecomp.py): a function\'s analysis stops at its\n    // bctr, so a switch\'s case blocks after it were taken for functions of their own\n    // and its cases jumped "outside the function" - returned. Each function holding a\n    // jump table now reaches past its furthest case, and takes in every function that\n    // starts inside it, until the range stops growing.\n    {\n        std::sort(functions.begin(), functions.end(), [](auto& lhs, auto& rhs) { return lhs.base < rhs.base; });\n        size_t merged = 0;\n        for (const auto& [bctr, table] : config.switchTables)\n        {\n            auto owner = std::upper_bound(functions.begin(), functions.end(), size_t(bctr),\n                [](size_t address, const Function& f) { return address < f.base; });\n            if (owner == functions.begin())\n                continue;\n            --owner;\n            if (bctr >= owner->base + owner->size + 4)\n                continue;\n            // Only functions that start at or before the furthest case are taken in:\n            // the last case\'s block may run on past it, but nothing after it is the\n            // switch\'s.\n            size_t last = 0;\n            for (auto label : table.labels)\n                last = std::max(last, size_t(label));\n            size_t end = std::max(owner->base + owner->size, last + 4);\n            auto next = owner + 1;\n            while (next != functions.end() && next->base <= last)\n            {\n                end = std::max(end, next->base + next->size);\n                auto symbol = image.symbols.find(next->base);\n                if (symbol != image.symbols.end() && symbol->address == next->base)\n                    image.symbols.erase(symbol);\n                next = functions.erase(next);\n                owner = next - 1;\n                ++merged;\n            }\n            if (end != owner->base + owner->size)\n            {\n                owner->size = end - owner->base;\n                auto symbol = image.symbols.find(owner->base);\n                if (symbol != image.symbols.end() && symbol->address == owner->base)\n                {\n                    std::string name = symbol->name;\n                    image.symbols.erase(symbol);\n                    image.symbols.emplace(std::move(name), owner->base, owner->size, Symbol_Function);\n                }\n            }\n        }\n        if (merged)\n            fmt::println("{} functions inside jump-table functions merged into them", merged);\n    }\n\n' + '    std::sort(functions.begin(), functions.end(), [](auto& lhs, auto& rhs) { return lhs.base < rhs.base; });\n}\n\nbool Recompiler::Recompile('),
]

# Each group: the file (under third_party/XenonRecomp), the marker a patched file holds,
# the edits. Groups are applied in order, each once.
# DAI Phase 2: DA3.Main's zlib inflate dispatches its state switch with no bound near
# the bctr (the bound is at the loop's head), so the scanner passed it by and its first
# case was an indirect call to the table's base. This group falls back to the bound
# found further back.
DAI_JT2_MARKER = "DAI far-bound jump tables"

DAI_JT2_EDITS = [
    ("jump tables: a bound far before the dispatch", '                SwitchTable table{};\n                ScanTable(&words[i], bctr, table);\n                if (table.base == 0)\n                    continue;\n                // ScanTable stopped at the cmplwi: its address is table.base minus the\n                // distance walked; find it again, and the bgt after it.\n                size_t start = 0;\n                for (size_t back = 1; back < 32 && back <= i; back++)\n                {\n                    ppc::Disassemble(&words[i - back], bctr - back * 4, insn);\n                    if (insn.opcode && insn.opcode->id == PPC_INST_CMPLWI && insn.operands[1] == table.r)\n                    {\n                        start = i - back;\n                        break;\n                    }\n                }\n                if (start == 0)\n                    continue;\n', "                SwitchTable table{};\n                ScanTable(&words[i], bctr, table);\n                // ScanTable stopped at the cmplwi: its address is table.base minus the\n                // distance walked; find it again, and the bgt after it.\n                size_t start = 0;\n                if (table.base != 0)\n                {\n                    for (size_t back = 1; back < 32 && back <= i; back++)\n                    {\n                        ppc::Disassemble(&words[i - back], bctr - back * 4, insn);\n                        if (insn.opcode && insn.opcode->id == PPC_INST_CMPLWI && insn.operands[1] == table.r)\n                        {\n                            start = i - back;\n                            break;\n                        }\n                    }\n                }\n                // DAI far-bound jump tables: a switch inside a loop (zlib's inflate) is\n                // bounded once, at the loop's head, and every case branches back to the\n                // dispatch, so no cmplwi is near its bctr. The dispatch is the straight\n                // run before the bctr (back to a branch, at most 12 instructions), the\n                // index is what its first shift reads, and the bound the nearest\n                // cmplwi of that register before it with a bgt/ble on the same field.\n                bool farBound = false;\n                if (start == 0)\n                {\n                    size_t first = i;\n                    for (size_t back = 1; back <= 12 && back <= i; back++)\n                    {\n                        ppc::Disassemble(&words[i - back], bctr - back * 4, insn);\n                        if (insn.opcode == nullptr || insn.opcode->name[0] == 'b')\n                            break;\n                        first = i - back;\n                    }\n                    uint32_t index = 32;\n                    for (size_t k = first; k < i; k++)\n                    {\n                        ppc::Disassemble(&words[k], section.base + k * 4, insn);\n                        if (insn.opcode && insn.opcode->id == PPC_INST_RLWINM)\n                        {\n                            index = insn.operands[1];\n                            break;\n                        }\n                    }\n                    if (index >= 32 || first == 0)\n                        continue;\n                    for (size_t back = first; back-- > 0 && first - back < 4096;)\n                    {\n                        ppc::Disassemble(&words[back], section.base + back * 4, insn);\n                        if (insn.opcode == nullptr || insn.opcode->id != PPC_INST_CMPLWI || insn.operands[1] != index)\n                            continue;\n                        const uint32_t field = insn.operands[0];\n                        const uint32_t bound = insn.operands[2];\n                        for (size_t k = back + 1; k < back + 8 && k < first; k++)\n                        {\n                            ppc_insn next;\n                            ppc::Disassemble(&words[k], section.base + k * 4, next);\n                            if (next.opcode && (next.opcode->id == PPC_INST_BGT || next.opcode->id == PPC_INST_BLE ||\n                                next.opcode->id == PPC_INST_BGTLR || next.opcode->id == PPC_INST_BLELR) &&\n                                next.operands[0] == field)\n                            {\n                                table.r = index;\n                                table.labels.assign(size_t(bound) + 1, 0);\n                                table.defaultLabel = 0;\n                                table.base = bctr;\n                                start = first - 1;\n                                farBound = true;\n                                break;\n                            }\n                        }\n                        break;\n                    }\n                    if (!farBound)\n                        continue;\n                }\n"),
]

# DAI Phase 2: the dispatch's symbolic run took a store's first operand (the register
# stored) for one it writes, so a table with stores between its bound and its bctr was
# passed by - DA3.Main's 83796B6C, reached on boot.
DAI_JT3_MARKER = "DAI jump tables (stores)"

DAI_JT3_EDITS = [
    ("jump tables: stores write no register", '                        // Anything else that may write a register makes it unknown.\n                        if (insn.opcode->operands[0] != 0 && o[0] < 32)\n                            regs[o[0]] = {};\n                        break;', '                        // Anything else that may write a register makes it unknown.\n                        // DAI jump tables (stores): stores and compares write no\n                        // general register (their first operand is read), and float\n                        // and vector instructions write registers of other files; the\n                        // stores the compiler puts between a bound and its dispatch\n                        // made the index look written.\n                        {\n                            auto starts = [&](const char* p) { return std::strncmp(insn.opcode->name, p, std::strlen(p)) == 0; };\n                            const bool writes_gpr = !(starts("st") || starts("cmp") ||\n                                starts("f") || starts("lf") || starts("v") ||\n                                starts("lv") || starts("dcb") || starts("mtc") ||\n                                starts("mtf") || starts("mts"));\n                            if (writes_gpr && insn.opcode->operands[0] != 0 && o[0] < 32)\n                                regs[o[0]] = {};\n                        }\n                        break;'),
]

# DAI Phase 2: a switch whose index is copied just before its bound check (mr r4,r3 then
# cmplwi r3) and dispatched from the copy was passed by: DA3.Main's movie player
# (8439A930) then called its default case as a function and the host stopped.
DAI_JT4_MARKER = "DAI jump tables (copied index)"

DAI_JT4_EDITS = [
    ("jump tables: an index copied before the bound", '                Value regs[32];\n                uint32_t targetBase[32] = {};\n                regs[table.r].kind = kIndex;\n                regs[table.r].value = 1;\n', "                Value regs[32];\n                uint32_t targetBase[32] = {};\n                regs[table.r].kind = kIndex;\n                regs[table.r].value = 1;\n                // DAI jump tables (copied index): the index is often copied before the\n                // bound check (mr r4,r3 / cmplwi r3,107 / ... rlwinm r0,r4,1,0,30), so the\n                // copy is an index too - DA3.Main's 8439A930, the movie player's state switch.\n                for (size_t back = 1; back <= 4 && back <= start; back++)\n                {\n                    ppc_insn copy;\n                    ppc::Disassemble(&words[start - back], section.base + (start - back) * 4, copy);\n                    if (copy.opcode == nullptr || copy.opcode->name[0] == 'b')\n                        break;\n                    if (copy.opcode->id != PPC_INST_MR)\n                        continue;\n                    const uint32_t other = copy.operands[0] == table.r ? copy.operands[1]\n                                         : copy.operands[1] == table.r ? copy.operands[0] : 32;\n                    if (other < 32)\n                        regs[other] = regs[table.r];\n                }\n"),
]

DAI_SYNC_MARKER = "DAI memory barriers"

DAI_SYNC_EDITS = [
    ("lwsync orders memory", '    case PPC_INST_LWSYNC:\n        // no op\n        break;', '    case PPC_INST_LWSYNC:\n        // DAI memory barriers: lwsync orders loads and stores (not store then\n        // load), and it must stop the host compiler moving plain accesses across\n        // it - the title publishes jobs with stores, lwsync, then a flag.\n        println("\\t__atomic_thread_fence(__ATOMIC_ACQ_REL);");\n        break;'),
    ("sync is a full barrier", '    case PPC_INST_SYNC:\n        // no op\n        break;', '    case PPC_INST_SYNC:\n        // DAI memory barriers: sync orders everything, store then load included,\n        // which x86 and arm64 both reorder without a fence.\n        println("\\t__atomic_thread_fence(__ATOMIC_SEQ_CST);");\n        break;'),
    ("eieio orders stores", '    case PPC_INST_EIEIO:\n        // no op\n        break;', '    case PPC_INST_EIEIO:\n        // DAI memory barriers: eieio orders stores to memory.\n        println("\\t__atomic_thread_fence(__ATOMIC_RELEASE);");\n        break;'),
]

DAI_RES_MARKER = "DAI reservations"

DAI_RES_EDITS = [
    ("lwarx reserves the granule", '    case PPC_INST_LWARX:\n        print("\\t{}.u32 = *(uint32_t*)(base + ", reserved());\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        println("\\t{}.u64 = __builtin_bswap32({}.u32);", r(insn.operands[0]), reserved());\n        break;\n', '    case PPC_INST_LWARX:\n        // DAI reservations: the reservation is taken on the address\'s 128-byte\n        // granule (PPCReserve, ppc_context.h), so a later stwcx. fails if any\n        // other stwcx./stdcx. hit the granule since - the console\'s rule, which a\n        // compare-and-swap on the value alone breaks (the ABA race that corrupted\n        // the title\'s lock-free free lists on more than one host core).\n        print("\\tPPCReserve(");\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        print("\\t{}.u32 = *(uint32_t*)(base + ", reserved());\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        println("\\t{}.u64 = __builtin_bswap32({}.u32);", r(insn.operands[0]), reserved());\n        break;\n'),
    ("ldarx reserves the granule", '    case PPC_INST_LDARX:\n        print("\\t{}.u64 = *(uint64_t*)(base + ", reserved());\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        println("\\t{}.u64 = __builtin_bswap64({}.u64);", r(insn.operands[0]), reserved());\n        break;\n', '    case PPC_INST_LDARX:\n        // DAI reservations: as lwarx.\n        print("\\tPPCReserve(");\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        print("\\t{}.u64 = *(uint64_t*)(base + ", reserved());\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32);", r(insn.operands[2]));\n        println("\\t{}.u64 = __builtin_bswap64({}.u64);", r(insn.operands[0]), reserved());\n        break;\n'),
    ("stwcx. checks the reservation", '    case PPC_INST_STWCX:\n        println("\\t{}.lt = 0;", cr(0));\n        println("\\t{}.gt = 0;", cr(0));\n        print("\\t{}.eq = __sync_bool_compare_and_swap(reinterpret_cast<uint32_t*>(base + ", cr(0));\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32), {}.s32, __builtin_bswap32({}.s32));", r(insn.operands[2]), reserved(), r(insn.operands[0]));\n        println("\\t{}.so = {}.so;", cr(0), xer());\n        break;\n', '    case PPC_INST_STWCX:\n        // DAI reservations: succeeds only if the granule\'s reservation still holds.\n        println("\\t{}.lt = 0;", cr(0));\n        println("\\t{}.gt = 0;", cr(0));\n        print("\\t{}.eq = PPCStoreConditional32(base, ", cr(0));\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32, {}.u32, __builtin_bswap32({}.u32));", r(insn.operands[2]), reserved(), r(insn.operands[0]));\n        println("\\t{}.so = {}.so;", cr(0), xer());\n        break;\n'),
    ("stdcx. checks the reservation", '    case PPC_INST_STDCX:\n        println("\\t{}.lt = 0;", cr(0));\n        println("\\t{}.gt = 0;", cr(0));\n        print("\\t{}.eq = __sync_bool_compare_and_swap(reinterpret_cast<uint64_t*>(base + ", cr(0));\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32), {}.s64, __builtin_bswap64({}.s64));", r(insn.operands[2]), reserved(), r(insn.operands[0]));\n        println("\\t{}.so = {}.so;", cr(0), xer());\n        break;\n', '    case PPC_INST_STDCX:\n        // DAI reservations: as stwcx.\n        println("\\t{}.lt = 0;", cr(0));\n        println("\\t{}.gt = 0;", cr(0));\n        print("\\t{}.eq = PPCStoreConditional64(base, ", cr(0));\n        if (insn.operands[1] != 0)\n            print("{}.u32 + ", r(insn.operands[1]));\n        println("{}.u32, {}.u64, __builtin_bswap64({}.u64));", r(insn.operands[2]), reserved(), r(insn.operands[0]));\n        println("\\t{}.so = {}.so;", cr(0), xer());\n        break;\n'),
]

DAI_RES_CONTEXT_EDITS = [
    ("reservation helpers", '#   error "Missing implementation for __rdtsc()"\n#endif\n\n#endif\n', '#   error "Missing implementation for __rdtsc()"\n#endif\n\n// DAI reservations: lwarx/ldarx and stwcx./stdcx. as the console runs them. Each\n// 128-byte granule has a sequence number that every successful conditional store\n// to it advances; a conditional store succeeds only if the number is the one its\n// thread saw at the reservation and the value is unchanged. An odd number means a\n// store is under way. (Plain stores do not end a reservation here, as they do on\n// the console; the title\'s lock-free code updates through conditional stores.)\n#include <atomic>\ninline std::atomic<uint64_t>* PPCReservationGranule(uint32_t ea)\n{\n    static std::atomic<uint64_t> granules[1u << 14];\n    return &granules[(ea >> 7) & ((1u << 14) - 1)];\n}\ninline thread_local uint64_t g_ppcReservation;\ninline void PPCReserve(uint32_t ea)\n{\n    g_ppcReservation = PPCReservationGranule(ea)->load(std::memory_order_acquire);\n}\ntemplate <typename T>\ninline bool PPCStoreConditional(uint8_t* base, uint32_t ea, T expected, T desired)\n{\n    std::atomic<uint64_t>* granule = PPCReservationGranule(ea);\n    uint64_t seen = g_ppcReservation;\n    g_ppcReservation = 1;  // used up, as a reservation is by any stwcx.\n    if (seen & 1)\n        return false;\n    if (!granule->compare_exchange_strong(seen, seen + 1, std::memory_order_acquire))\n        return false;\n    const bool stored = __sync_bool_compare_and_swap(reinterpret_cast<T*>(base + ea), expected, desired);\n    granule->store(stored ? seen + 2 : seen, std::memory_order_release);\n    return stored;\n}\ninline bool PPCStoreConditional32(uint8_t* base, uint32_t ea, uint32_t expected, uint32_t desired)\n{\n    return PPCStoreConditional<uint32_t>(base, ea, expected, desired);\n}\ninline bool PPCStoreConditional64(uint8_t* base, uint32_t ea, uint64_t expected, uint64_t desired)\n{\n    return PPCStoreConditional<uint64_t>(base, ea, expected, desired);\n}\n\n#endif\n'),
]

DAI_EE_MARKER = "DAI interrupt masking"

DAI_EE_EDITS = [
    ("mtmsrd masks interrupts", '    case PPC_INST_MTMSRD:\n        if (!config.skipMsr)\n            println("\\tctx.msr = ({}.u32 & 0x8020) | (ctx.msr & ~0x8020);", r(insn.operands[0]));\n        break;\n', '    case PPC_INST_MTMSRD:\n        // DAI interrupt masking: clearing MSR[EE] keeps every other thread of the\n        // same hardware thread off the core until it is set again (PPCSetMsr).\n        if (!config.skipMsr)\n            println("\\tPPCSetMsr(ctx, base, ({}.u32 & 0x8020) | (ctx.msr & ~0x8020));", r(insn.operands[0]));\n        break;\n'),
]

DAI_EE_CONTEXT_EDITS = [
    ("interrupt masking helpers", 'inline bool PPCStoreConditional64(uint8_t* base, uint32_t ea, uint64_t expected, uint64_t desired)\n{\n    return PPCStoreConditional<uint64_t>(base, ea, expected, desired);\n}\n', "inline bool PPCStoreConditional64(uint8_t* base, uint32_t ea, uint64_t expected, uint64_t desired)\n{\n    return PPCStoreConditional<uint64_t>(base, ea, expected, desired);\n}\n\n// DAI interrupt masking: on the console a thread that clears MSR[EE] cannot be\n// preempted, so no other thread on its hardware thread runs until it sets EE again,\n// and the title keeps per-core data that only such sections touch. Here each of the\n// six hardware threads (the PCR's current_cpu, r13 + 0x10C, set by\n// KeSetAffinityThread) has a lock that a thread holds while its EE is clear.\n#include <mutex>\n#define DAI_INTERRUPT_MASKING 1\ninline std::recursive_mutex& PPCCoreLock(uint32_t core)\n{\n    static std::recursive_mutex locks[6];\n    return locks[core % 6];\n}\ninline thread_local std::recursive_mutex* g_ppcHeldCoreLock;\ntemplate <typename Context>\ninline void PPCSetMsr(Context& ctx, uint8_t* base, uint64_t value)\n{\n    const bool was_enabled = (ctx.msr & 0x8000) != 0;\n    const bool enabled = (value & 0x8000) != 0;\n    if (was_enabled && !enabled && !g_ppcHeldCoreLock)\n    {\n        std::recursive_mutex& lock = PPCCoreLock(base[ctx.r13.u32 + 0x10C]);\n        lock.lock();\n        g_ppcHeldCoreLock = &lock;\n    }\n    else if (!was_enabled && enabled && g_ppcHeldCoreLock)\n    {\n        std::recursive_mutex* lock = g_ppcHeldCoreLock;\n        g_ppcHeldCoreLock = nullptr;\n        lock->unlock();\n    }\n    ctx.msr = value;\n}\n"),
]

# DAI fixed context layout (2026-12-17): XenonRecomp's *_as_local options and skip_msr
# drop their fields from PPCContext, so a title recompiled with them has a context of
# another shape than the runtime's (compiled with every field): the first test of the
# options (libdaigame v3) read zeros for every kernel call's arguments and the title
# quit 3 s in. The fields stay in the struct whatever the options; translated code
# that keeps a register in a local just never touches its field.
DAI_LAYOUT_MARKER = "DAI fixed context layout"
DAI_LAYOUT_EDITS = []
for _option, _first in (
        ("NON_ARGUMENT_AS_LOCAL", "PPCRegister r0;"),
        ("NON_ARGUMENT_AS_LOCAL", "PPCRegister r2;"),
        ("NON_ARGUMENT_AS_LOCAL", "PPCRegister r11;"),
        ("NON_ARGUMENT_AS_LOCAL", "PPCRegister f0;"),
        ("NON_ARGUMENT_AS_LOCAL", "PPCVRegister v32;"),
        ("NON_VOLATILE_AS_LOCAL", "PPCRegister r14;"),
        ("SKIP_LR", "uint64_t lr;"),
        ("CTR_AS_LOCAL", "PPCRegister ctr;"),
        ("XER_AS_LOCAL", "PPCXERRegister xer;"),
        ("RESERVED_AS_LOCAL", "PPCRegister reserved;"),
        ("SKIP_MSR", "uint32_t msr = 0x200A000;"),
        ("CR_AS_LOCAL", "PPCCRRegister cr0;")):
    DAI_LAYOUT_EDITS.append((
        "context keeps " + _first.split()[-1].rstrip(";"),
        "#ifndef PPC_CONFIG_%s\n    %s" % (_option, _first),
        "#if 1  // %s: was #ifndef PPC_CONFIG_%s\n    %s" % (DAI_LAYOUT_MARKER, _option, _first)))

GROUPS = [
    ("XenonRecomp/recompiler.cpp", MARKER, EDITS),
    ("XenonRecomp/recompiler.h", PREFIX_MARKER, PREFIX_EDITS_H),
    ("XenonRecomp/main.cpp", PREFIX_MARKER, PREFIX_EDITS_MAIN),
    ("XenonRecomp/recompiler.cpp", PREFIX_MARKER, PREFIX_EDITS_CPP),
    ("XenonRecomp/recompiler.cpp", DAI_MARKER, DAI_EDITS),
    ("XenonRecomp/recompiler.cpp", DAI2_MARKER, DAI2_EDITS),
    ("XenonAnalyse/main.cpp", DAI_JT_MARKER, DAI_JT_EDITS),
    ("XenonRecomp/recompiler.cpp", DAI_JT_MARKER, DAI_JT_RECOMP_EDITS),
    ("XenonAnalyse/main.cpp", DAI_JT2_MARKER, DAI_JT2_EDITS),
    ("XenonAnalyse/main.cpp", DAI_JT3_MARKER, DAI_JT3_EDITS),
    ("XenonAnalyse/main.cpp", DAI_JT4_MARKER, DAI_JT4_EDITS),
    ("XenonRecomp/recompiler.cpp", DAI_SYNC_MARKER, DAI_SYNC_EDITS),
    ("XenonRecomp/recompiler.cpp", DAI_RES_MARKER, DAI_RES_EDITS),
    ("XenonUtils/ppc_context.h", DAI_RES_MARKER, DAI_RES_CONTEXT_EDITS),
    ("XenonRecomp/recompiler.cpp", DAI_EE_MARKER, DAI_EE_EDITS),
    ("XenonUtils/ppc_context.h", DAI_EE_MARKER, DAI_EE_CONTEXT_EDITS),
    ("XenonUtils/ppc_context.h", DAI_LAYOUT_MARKER, DAI_LAYOUT_EDITS),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    xenon = RECOMPILER_CPP.parent.parent
    failures = 0
    written = []
    for relative, marker, edits in GROUPS:
        path = xenon / relative
        if not path.is_file():
            print("  [FAIL] %s is missing (tools/bootstrap.py fetches XenonRecomp)" % path)
            return 1
        raw = path.read_bytes().decode("utf-8")
        crlf = "\r\n" in raw
        text = raw.replace("\r\n", "\n")
        if marker in text:
            print("  [ OK ] %s already patched (%s)" % (relative, marker))
            continue
        group_failures = 0
        for what, find, replace in edits:
            n = text.count(find)
            ok = n == 1
            group_failures += 0 if ok else 1
            print("  [%s] %s: %s%s" % (" OK " if ok else "FAIL", relative, what,
                                       "" if ok else "  (matched %dx, wanted 1)" % n))
            if ok:
                text = text.replace(find, replace)
        failures += group_failures
        if group_failures or args.check:
            continue
        if crlf:
            text = text.replace("\n", "\r\n")
        path.write_bytes(text.encode("utf-8"))
        written.append(relative)
    if failures:
        print("\n%d edit(s) did not match: XenonRecomp's pin moved, or DAORecomp's "
              "patch_recompiler.py was not run first?" % failures)
        return 1
    if args.check:
        print("\nall edits apply; nothing written (--check)")
    elif written:
        print("  patched %s - build XenonRecomp again and recompile (tools/recompile.py tu)"
              % ", ".join(written))
    return 0


if __name__ == "__main__":
    sys.exit(main())
