#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): moves Renut's Direct3D device layout (Beautiful Katamari's, XDK 2.0.5632, as the base has
it) to Max Payne 3's (XDK 2.0.21076, the layout of asura-nx's / S4ep2-XBLA-nx's 2.0.20871 and sa2-nx's 2.0.21076).

Every value below was read in Max Payne 3's own Direct3D code (out/renut_image.bin through the generated tree); the
evidence is the function and the instruction, listed in docs/MPayne3-notes.md ("Renut's device layout at Max Payne 3's
offsets"). The bands, by Katamari's offset: below 0x2A70 unchanged (XenonGpu_Initialize 0x83045888 writes the same
register image words); 0x2A80-0x2ABF +128; the private render state +440 (+414 for the mip levels, +420 for the
high-precision blend; the max anisotropy and Z filter bytes moved to 0x2A70 / 0x2A8A, as S4ep2-XBLA-nx found at
2.0.20871); 0x2F93-0x3390 +384; 0x3474 +416; 0x34A8-0x3A84 +428; 0x4098-0x4144 and 0x5404 +432; 0x540C-0x5438 +436;
0x56E4-0x56F8 +2120 / +2128.

Only the code part of a line (before its // comment) is changed, a literal at a time, and the line gets
`  // MPayne3-nx: old->new`. Idempotent: a value already moved is not in the tables any more.

  python -P tools/renut_layout_mpayne3.py [--dry-run]

A line already carrying an `MPayne3-nx:` note is left alone, so a second run changes only lines added to the tables.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GPU = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu')

# Named constants: file -> {name: (old, new)}; the literal after `name =` in the code part.
NAMED = {
    'd3d/d3d.h': {
        'kDeviceAllocSize': ('0x5700', '0x6080'),
        'kDeviceOffsetCreationThreadId': ('10888', '11016'),
        'kDeviceOffsetIsTitleProcess': ('10892', '11020'),
        'kDeviceOffsetBehaviorFlags': ('22264', '24392'),
        'kDeviceOffsetVertexDeclaration': ('0x2E24', '0x2FD0'),
        'kDeviceOffsetIndexBuffer': ('0x308C', '0x320C'),
        'kDeviceOffsetRenderTargets': ('0x3090', '0x3210'),
        'kDeviceOffsetDepthStencil': ('0x30A0', '0x3220'),
        'kDeviceOffsetStreamSources': ('0x30A4', '0x3224'),
        'kDeviceOffsetStreamStrides': ('0x30E8', '0x3268'),
        'kDeviceOffsetTextures': ('0x30F8', '0x3278'),
        'kDeviceOffsetPixelShader': ('0x318C', '0x330C'),
        'kDeviceOffsetVertexShader': ('0x3190', '0x3310'),
        'kDeviceOffsetViewport': ('0x3160', '0x32E0'),
        'kDeviceOffsetPredication': ('0x319C', '0x331C'),
        'kDeviceOffsetCommandBuffer': ('13492', '13920'),
        'kDeviceSnapshotSize': ('0x31A0', '0x3320'),
        'kDeviceOffsetVerticesRingEnd': ('0x3474', '0x3614'),
        'kDeviceOffsetSwapCount': ('0x4098', '0x4248'),
        'kDeviceOffsetFenceTag': ('0x2A9C', '0x2B1C'),
        'kDeviceOffsetSwapFenceTag': ('0x2AB0', '0x2B30'),
        'kDeviceOffsetPresentFenceTag': ('0x3A44', '0x3BF0'),
        'kDeviceOffsetSwapFlags': ('0x2ABD', '0x2B3D'),
    },
    'd3d/d3d_native.h': {
        'FenceCompletion': ('0x2A90', '0x2B10'),
        'FenceTag': ('0x2A9C', '0x2B1C'),
        'FenceNoWrite': ('0x5404', '0x55B4'),
        'FenceRingBits': ('0x3A30', '0x3BDC'),
        'CommandBufferTagMask': ('0x2AA0', '0x2B20'),
        'TilePredication': ('0x2AB4', '0x2B34'),
        'RunPredication': ('0x2AB8', '0x2B38'),
        'Flags': ('0x2ABC', '0x2B3C'),
        'Flags1': ('0x2ABD', '0x2B3D'),
        'Flags2': ('0x2ABE', '0x2B3E'),
        'Flags3': ('0x2ABF', '0x2B3F'),
        'ScissorRect': ('0x317C', '0x32FC'),
        'IndexBuffer': ('0x308C', '0x320C'),
        'RenderTargets': ('0x3090', '0x3210'),
        'DepthStencil': ('0x30A0', '0x3220'),
        'StreamSources': ('0x30A4', '0x3224'),
        'StreamStrides': ('0x30E8', '0x3268'),
        'Textures': ('0x30F8', '0x3278'),
        'Predication': ('0x319C', '0x331C'),
        'RunPredicationState': ('0x31A0', '0x3320'),
        'PredicationSet': ('0x31A4', '0x3324'),
        'TilingSurfaces': ('0x31B0', '0x3330'),
        'TileCount': ('0x31C4', '0x3344'),
        'TileRects': ('0x31C8', '0x3348'),
        'TileOrigins': ('0x32B8', '0x3438'),
        'TilingExtent': ('0x3374', '0x34F4'),
        'CommandBuffer': ('0x34B4', '0x3660'),
        'SideBuffer': ('0x4140', '0x42F0'),
        'AutoDepthStencil': ('0x39D0', '0x3B7C'),
        'AutoFrontBuffer': ('0x39D4', '0x3B80'),
        'AutoBackBuffer': ('0x39D8', '0x3B84'),
    },
    'd3d/d3d_native_state.cpp': {
        'kBlendState': ('0x2E40', '0x2FF8'),
        'kBlendFlags': ('0x2E44', '0x2FFC'),
        'kScissorTestEnable': ('0x2E48', '0x3000'),
        'kColorWriteEnable': ('0x2E4C', '0x3004'),
        'kZEnable': ('0x2E5C', '0x3014'),
        'kStencilEnable': ('0x2E60', '0x3018'),
        'kPointSpriteEnable': ('0x2E64', '0x301C'),
        'kPointSize': ('0x2E6C', '0x3024'),
        'kPointSizeMin': ('0x2E70', '0x3028'),
        'kPointSizeMax': ('0x2E74', '0x302C'),
        'kHighPrecisionBlend': ('0x2EF4', '0x3078'),
        'kPresentInterval': ('0x3504', '0x36B0'),
        'kMaxAnisotropy': ('0x2E8C', '0x2A70'),
        'kMaxMipLevel': ('0x2EA6', '0x3044'),
        'kMinMipLevel': ('0x2EC0', '0x305E'),
        'kZFilter': ('0x2EDA', '0x2A8A'),
        'kStreamDeclStrides': ('0x2E30', '0x2FE8'),
        'kGprAllocation': ('0x2AA8', '0x2B28'),
        'kScreenExtentQueryMode': ('0x2AA4', '0x2B24'),
        'kRenderStateTable': ('0x82AD8E48', '0x831B26D8'),
        'kSamplerStateTable': ('0x82AD9308', '0x831B2B98'),
        'kFormatTable': ('0x820FA9D0', '0x8212B278'),
        'kExportCount': ('0x34A8', '0x3654'),
        'kExportNanVertexDone': ('0x34AC', '0x3658'),
        'kExportFlags': ('0x34B0', '0x365C'),
    },
    'd3d/hooks/device.cpp': {
        'kDeviceOffsetFlags': ('10940', '11068'),
        'kDeviceOffsetFlags2': ('10941', '11069'),
        'kDeviceOffsetFenceCompletion': ('10896', '11024'),
        'kDeviceOffsetInKickOff': ('13216', '13600'),
        'kDeviceOffsetSideBuffer': ('16704', '17136'),
        'kDeviceOffsetGlobalQword': ('10880', '11008'),
        'kGlobalQwordVa': ('0x82AD93F8', '0x831B2CE8'),
        'kDeviceOffsetCriticalSection0': ('14920', '15348'),
        'kDeviceOffsetCriticalSection1': ('14948', '15376'),
        'kDeviceOffsetPerfFrequency': ('21560', '21996'),
        'kDeviceOffsetTitleMinusOne': ('21672', '23792'),
        'kVdGlobalDeviceImportSlot': ('0x82000750', '0x820008C4'),
        'kDeviceOffsetGammaRamp': ('0x3A84', '0x3C30'),
        'kDeviceOffsetScalerParameters': ('0x3584', '0x3730'),
        'kDeviceOffsetGammaUpdateFlags': ('0x412C', '0x42DC'),
        'kDeviceOffsetOwnerThread': ('0x2A88', '0x2B08'),
        # Not found yet: D3DDevice_GetDeviceCaps is not hooked (GuestPtr(0) is null: the hook copies nothing).
        'kDeviceCapsVa': ('0x820FC1F8', '0'),
    },
    'd3d/hooks/draw.cpp': {
        'kFullViewport': ('0x820FAEB4', '0x8212B098'),
    },
    'd3d/hooks/resource.cpp': {
        'kGameNoLargePagesVa': ('0x8315DFE0', '0x831CF7BC'),
        'kFormatTable': ('0x820FA9D0', '0x8212B278'),
        # Not found yet: only the resource hooks read it, and none is placed (GuestPtr(0) is null).
        'kHiZOwnerVa': ('0x8315E830', '0'),
    },
    'render/draw.cpp': {
        'kDeviceDeclarationOffset': ('0x2F98', '0x3118'),
    },
}

# Literals in code parts: file -> {old: new}, every occurrence in the code part of a line.
LITERALS = {
    'd3d/hooks/device.cpp': {
        # XenonGpu_Initialize (0x83045888): std -1 -> +12248; li 14 -> +11044.
        '0x2E28': '0x2FD8', '0x00000000FFFFFFFFull': '~0ull', '0x2AA4': '0x2B24',
        # InitializeApiState (0x8303F820, 0x830326F8): 5 / 1 -> +12568 / +12572, 2 -> +12808, the declaration
        # -> device + 12568; the present interval +14000 (0x83027260), the behaviour flags +24392 (0x830260E8).
        '0x3504': '0x36B0', '0x56F8': '0x5F48', '0x2F98': '0x3118', '0x2F9C': '0x311C', '0x3088': '0x3208',
        # The device's own declaration's header and elements (+384 with it).
        '0x2FD0': '0x3150', '0x2FCC': '0x314C', '0x2FCE': '0x314E', '0x2FD4': '0x3154', '0x2FD5': '0x3155',
        '0x2FD6': '0x3156', '0x2FDC': '0x315C', '0x2FE0': '0x3160', '0x2FD8': '0x3158', '0x2FB0': '0x3130',
        '0x2FB4': '0x3134', '0x2FC8': '0x3148',
        # InitializePresentationParameters (0x830401F0): the video mode +21952..+21964, the parameters' copy +13948,
        # the front buffer format +14012.
        '0x540C': '0x55C0', '0x5410': '0x55C4', '0x5414': '0x55C8', '0x5418': '0x55CC',
        '0x34D0': '0x367C', '0x34D4': '0x3680', '0x34D8': '0x3684', '0x3510': '0x36BC',
        # The hardware init (0x8303FE40): 0 -> +17120.
        '16688': '17120',
        # ConfigureForOnePassZPass (0x8302B930): per tile +13488, pitch +13548, +13552; the blend flags +12284.
        '0x3330': '0x34B0', '0x336C': '0x34EC', '0x3370': '0x34F0', '0x2E44': '0x2FFC',
        # BeginCommandBuffer (0x83038D40): 8 -> +15332, 0 -> +15320, the allocator size -> +15316, six words
        # +13924..+13944, 0 -> +13564, 2 -> +13096.
        '0x3A38': '0x3BE4', '0x3A2C': '0x3BD8', '0x3A28': '0x3BD4', '0x34B8': '0x3664', '0x34CC': '0x3678',
        '0x337C': '0x34FC', '0x31A8': '0x3328', '0x3198': '0x3318',
        # StoreGamma (0x83028060): the display's pending copy +24364, its flag +24368.
        '0x56E4': '0x5F2C', '0x56E8': '0x5F30',
        # The no-hardware device's three minus-one words (0x8303FF48: +21968, +21972, +15340).
        '21532': '21968', '21536': '21972', '14912': '15340',
    },
    'd3d/d3d_native_state.cpp': {
        # UpdateTilePredicated inline in InitializeApiState (0x8303F820): lbz +12563.
        '0x2F93': '0x3113',
        # The one-pass Z pass pitch (0x8302B930: +13548).
        '0x336C': '0x34EC',
    },
    'd3d/d3d_native.h': {
        # The private render state the game's inline setters write: 0x2FA0-0x307F here (the declaration 0x2FD0 to
        # the high-precision blend words' end), and the sampler bytes at 0x2A70-0x2AA3 (the first chunk on: 0x340).
        'TouchBits(0x2780, 0x300)': 'TouchBits(0x2780, 0x340)', 'TouchBits(0x2DF4, 0x108)': 'TouchBits(0x2FA0, 0xE0)',
    },
    'd3d/hooks/draw.cpp': {
        # BeginTiling / EndTiling (0x8302BBC0 / 0x8302BF30): the flags +13564, the clear colour +13568 (16 bytes),
        # Z +13584, stencil +13588, the resolve target +13100, 2 -> +13096 (all +384 from Katamari's); the Present's
        # parameters' copy +0x60 (+13948 + 0x60 = +14044).
        '0x337C': '0x34FC', '0x3380': '0x3500', '0x3390': '0x3510', '0x3394': '0x3514', '0x31AC': '0x332C',
        '0x31A8': '0x3328', '0x3530': '0x36DC',
    },
    'render/draw.h': {
        'kDeviceOwnDeclarationBegin = 0x2F98, kDeviceOwnDeclarationEnd = 0x2F98':
            'kDeviceOwnDeclarationBegin = 0x3118, kDeviceOwnDeclarationEnd = 0x3118',
        'at < 0x2DF8': 'at < 0x2FA4', 'at < 0x2EF8': 'at < 0x307C', 'at < 0x317C': 'at < 0x32FC',
    },
    'render/draw.cpp': {
        # The private words no draw reads: 11008-12223 at this XDK (asura-nx's and SA2's bounds).
        '10880': '11008', '11776': '12224',
    },
    'backend/queued.cpp': {
        'kDeltaPrivateUnreadBegin = 10880, kDeltaPrivateUnreadEnd = 11776':
            'kDeltaPrivateUnreadBegin = 11008, kDeltaPrivateUnreadEnd = 12224',
        'kDeltaReadChunks.count == 39': 'kDeltaReadChunks.count == 40',
    },
}


def split_code(line):
    """The code part and the comment part of a C++ line (// outside a string literal)."""
    in_str = False
    i = 0
    while i < len(line) - 1:
        c = line[i]
        if c == '"' and (i == 0 or line[i - 1] != '\\'):
            in_str = not in_str
        elif not in_str and line[i:i + 2] == '//':
            return line[:i], line[i:]
        i += 1
    return line, ''


def literals_re(table):
    """One alternation of a file's literals, longest first, so the substitution is simultaneous (a new value that is
    another literal's old one, 0x2FD8 here, is not moved twice)."""
    parts = []
    for old in sorted(table, key=len, reverse=True):
        if re.fullmatch(r'0x[0-9A-Fa-f]+|\d+|0x[0-9A-Fa-f]+ull', old):
            parts.append(r'(?<![0-9A-Za-z_])' + re.escape(old) + r'(?![0-9A-Za-z_])')
        else:
            parts.append(re.escape(old))
    return re.compile('|'.join(parts)) if parts else None


def patch(rel, dry):
    path = os.path.join(GPU, rel)
    text = open(path, encoding='utf-8', newline='').read()
    nl = '\r\n' if '\r\n' in text else '\n'
    lines = text.split(nl)
    named = NAMED.get(rel, {})
    table = LITERALS.get(rel, {})
    lits_rx = literals_re(table)
    found = {n: 0 for n in named}
    changed = 0
    for k, line in enumerate(lines):
        if 'MPayne3-nx:' in line:
            continue  # moved already (or a hook line): a new value may be another literal's old one (0x2FD8)
        code, comment = split_code(line)
        done = []
        for name, (old, new) in named.items():
            m = re.search(r'(\b(?:constexpr\s+)?(?:u32|u8|uint32_t)\s+' + re.escape(name) + r'\s*=\s*)' +
                          re.escape(old) + r'(u?\s*;)', code)
            if m:
                code = code[:m.start()] + m.group(1) + new + m.group(2) + code[m.end():]
                done.append(f'{old}->{new}')
                found[name] += 1
        if lits_rx:
            def sub(m):
                done.append(f'{m.group(0)}->{table[m.group(0)]}')
                return table[m.group(0)]
            code = lits_rx.sub(sub, code)
        if done:
            tag = '  // MPayne3-nx: ' + ', '.join(dict.fromkeys(done))
            lines[k] = (code.rstrip() + ('  ' + comment if comment else '') + tag) if comment else code.rstrip() + tag
            changed += 1
    missing = [n for n, c in found.items() if c == 0]
    if not dry:
        open(path, 'w', encoding='utf-8', newline='').write(nl.join(lines))
    print(f'{rel}: {changed} lines' + (f'; not found: {missing}' if missing else ''))


def main():
    dry = '--dry-run' in sys.argv
    for rel in sorted(set(NAMED) | set(LITERALS)):
        patch(rel, dry)


if __name__ == '__main__':
    main()
