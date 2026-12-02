"""Tests for Yo-kai Watch 1 multi-version address tables and runtime consistency."""
import ast
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
RUNTIME = REPO / 'runtime'
sys.path.insert(0, str(TOOLS))

import game_addresses as ga  # noqa: E402

V130_KEY = 'vyw1_jp_v1_3_0'
V130_BID = 'B6E172353E696E656A538CEBD5722661C89B368F'
V140_KEY = 'vyw1_jp_v1_4_0'
V140_BID = '7F35BDFC5DE46CF1EDE9C0618B47047BAFF49E12'


def _make_npdm(title_id: int) -> bytes:
    """Build a minimal valid main.npdm containing META header + ACI0 Title ID."""
    meta = bytearray(0xA0)
    meta[0:4] = b'META'
    struct.pack_into('<I', meta, 0x70, 0x80)  # aci0_off
    meta[0x80:0x84] = b'ACI0'
    struct.pack_into('<Q', meta, 0x90, title_id)
    return bytes(meta)


def _make_nso(build_id_hex: str) -> bytes:
    """Build a minimal 0x60-byte NSO0 header carrying the given 20-byte Build ID."""
    hdr = bytearray(0x60)
    hdr[0:4] = b'NSO0'
    hdr[0x40:0x54] = bytes.fromhex(build_id_hex)
    return bytes(hdr)


def _find_clang() -> str | None:
    env_cc = os.environ.get('LARECOMP_CC')
    if env_cc and Path(env_cc).exists():
        return env_cc
    for cand in ('clang', r'C:\msys64\ucrt64\bin\clang.exe', 'gcc'):
        hit = shutil.which(cand)
        if hit:
            return hit
        if Path(cand).exists():
            return cand
    return None


def _read_hook_sites(name: str) -> dict:
    tree = ast.parse((TOOLS / 'gen.py').read_text(encoding='utf-8'))
    for node in tree.body:
        if isinstance(node, ast.Assign):
            for tgt in node.targets:
                if isinstance(tgt, ast.Name) and tgt.id == name:
                    return ast.literal_eval(node.value)
    raise AssertionError(f'{name} not found in tools/gen.py')


def test_python_versions_and_universal():
    assert V130_KEY in ga.VERSIONS, f'missing {V130_KEY}'
    assert V140_KEY in ga.VERSIONS, f'missing {V140_KEY}'
    assert ga.VERSIONS[V130_KEY][1] == V130_BID
    assert ga.VERSIONS[V140_KEY][1] == V140_BID

    for key, bid in ((V130_KEY, V130_BID), (V140_KEY, V140_BID)):
        assert ga.version_for_build_id(bid) == key
        assert ga.version_for_build_id(bid.lower()) == key
        assert ga.version_for_build_id(bid + '0' * 24) == key
        assert ga.select_build_id(bid) == key
        assert ga.SELECTED == key

    for bad in ('', '0' * 40, 'B6E172353E696E65', V130_BID + '1' + '0' * 23):
        try:
            ga.version_for_build_id(bad)
            raise AssertionError(f'unexpected match for {bad!r}')
        except ga.UnknownGameVersion:
            pass

    with tempfile.TemporaryDirectory() as tmp:
        exefs = Path(tmp) / 'exefs'
        exefs.mkdir()
        nso = exefs / 'main'
        nso.write_bytes(_make_nso('11223344556677889900AABBCCDDEEFF00112233'))

        (exefs / 'main.npdm').write_bytes(_make_npdm(ga.YW1_TITLE_ID))
        assert ga.select_for_nso('11223344556677889900AABBCCDDEEFF00112233', nso) == 'vyw1_universal'
        assert ga.SELECTED == 'vyw1_universal'

        (exefs / 'main.npdm').write_bytes(_make_npdm(0x0100000000010000))
        try:
            ga.select_for_nso('11223344556677889900AABBCCDDEEFF00112233', nso)
            raise AssertionError('unexpected universal accept for wrong Title ID')
        except ga.UnknownGameVersion:
            pass

        (exefs / 'main.npdm').unlink()
        try:
            ga.select_for_nso('11223344556677889900AABBCCDDEEFF00112233', nso)
            raise AssertionError('unexpected universal accept without main.npdm')
        except ga.UnknownGameVersion:
            pass


def test_gen_hook_sites_consistency():
    k130 = ('main', V130_BID[:16])
    k140 = ('main', V140_BID[:16])
    expected_keys = {k130, k140}

    bcond = _read_hook_sites('BCOND_HOOK_SITES')
    assert bcond.get(k130) == {0x198958}, bcond
    assert bcond.get(k140) == {0x198968}, bcond
    assert set(bcond.keys()) == expected_keys

    post_inst = _read_hook_sites('POST_INST_HOOK_SITES')
    assert post_inst.get(k130) == {0x2c3218, 0x2c3358, 0x196ee4, 0x19a050}, post_inst
    assert post_inst.get(k140) == {0x2c3318, 0x2c3458, 0x196ef4, 0x19a060}, post_inst
    assert set(post_inst.keys()) == expected_keys

    call_gate = _read_hook_sites('CALL_GATE_HOOK_SITES')
    assert call_gate.get(k130) == {0x1437d0, 0x1437e0, 0x14381c, 0x143874}, call_gate
    assert call_gate.get(k140) == {0x1437e0, 0x1437f0, 0x14382c, 0x143884}, call_gate
    assert set(call_gate.keys()) == expected_keys


def test_native_c_table():
    cc = _find_clang()
    assert cc is not None, 'no C compiler (clang/gcc) found for native game_addresses test'

    c_src = f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "game_addresses.h"

FILE *plat_fopen(const char *path, const char *mode) {{ return fopen(path, mode); }}
bool rt_find_subdir_icase(const char *dir, const char *name, char *out, size_t cap) {{
    snprintf(out, cap, "%s/%s", dir, name);
    return true;
}}
const char *game_release_label(const char *exefs_dir, char *buf, size_t size) {{
    const GameVersion *v = game_version();
    (void)exefs_dir;
    snprintf(buf, size, "%s", v && v->label ? v->label : "Universal");
    return buf;
}}
void rt_fatal_msg(const char *fmt, ...) {{ (void)fmt; }}
void rt_fatal_trace(void) {{}}

static void hex_to_bytes(const char *hex, uint8_t out[20]) {{
    for (int i = 0; i < 20; i++) {{
        unsigned v = 0;
        sscanf(hex + i * 2, "%2x", &v);
        out[i] = (uint8_t)v;
    }}
}}

int main(int argc, char **argv) {{
    assert(argc == 4);
    const char *dir130 = argv[1];
    const char *dir140 = argv[2];
    const char *dir_uni = argv[3];

    uint8_t id130[20], id140[20], id_bad[20] = {{0xaa}};
    hex_to_bytes("{V130_BID}", id130);
    hex_to_bytes("{V140_BID}", id140);

    const GameVersion *v130 = game_version_by_build_id(id130);
    const GameVersion *v140 = game_version_by_build_id(id140);
    assert(v130 && strcmp(v130->key, "{V130_KEY}") == 0);
    assert(v140 && strcmp(v140->key, "{V140_KEY}") == 0);
    assert(game_version_by_build_id(id_bad) == NULL);

    assert(v130->addrs->pacing_off == 0x8c3d60ull);
    assert(v130->addrs->cam60_hook_off == 0x198958ull);
    assert(v130->addrs->cam_mgr_off == 0x8d19a0ull);
    assert(v130->addrs->cam_rpg_vtable_off == 0x88bc60ull);
    assert(v130->addrs->pacing_cur_vsync_off == 0x7c8ull);
    assert(v130->addrs->pacing_prev_vsync_off == 0x7ccull);
    assert(v130->addrs->pacing_base_vsync_off == 0x7d0ull);
    assert(v130->addrs->pacing_target_vsync_off == 0x7d4ull);
    assert(v130->addrs->pacing_base_fps_off == 0x7d8ull);
    assert(v130->addrs->pacing_ratio_off == 0x7dcull);
    assert(v130->addrs->pacing_flag_off == 0x7e0ull);
    assert(v130->addrs->pacing_dt_out_off == 0x131cull);
    assert(v130->addrs->pacing_time_scale_off == 0x1328ull);
    assert(v130->addrs->vcursor_analog_hook_off == 0x2c3218ull);
    assert(v130->addrs->vcursor_digital_hook_off == 0x2c3358ull);
    assert(v130->addrs->cam_pitch_hook_off == 0x196ee4ull);
    assert(v130->addrs->cam_yaw_hook_off == 0x19a050ull);
    assert(v130->addrs->cmnd_seq_hook_offs[0] == 0x1437d0ull);
    assert(v130->addrs->cmnd_seq_hook_offs[1] == 0x1437e0ull);
    assert(v130->addrs->cmnd_seq_hook_offs[2] == 0x14381cull);
    assert(v130->addrs->cmnd_seq_hook_offs[3] == 0x143874ull);

    assert(v140->addrs->pacing_off == 0x8c3d60ull);
    assert(v140->addrs->cam60_hook_off == 0x198968ull);
    assert(v140->addrs->cam_mgr_off == 0x8d19a0ull);
    assert(v140->addrs->cam_rpg_vtable_off == 0x88bc60ull);
    assert(v140->addrs->pacing_cur_vsync_off == 0x7c8ull);
    assert(v140->addrs->pacing_prev_vsync_off == 0x7ccull);
    assert(v140->addrs->pacing_base_vsync_off == 0x7d0ull);
    assert(v140->addrs->pacing_target_vsync_off == 0x7d4ull);
    assert(v140->addrs->pacing_base_fps_off == 0x7d8ull);
    assert(v140->addrs->pacing_ratio_off == 0x7dcull);
    assert(v140->addrs->pacing_flag_off == 0x7e0ull);
    assert(v140->addrs->pacing_dt_out_off == 0x131cull);
    assert(v140->addrs->pacing_time_scale_off == 0x1328ull);
    assert(v140->addrs->vcursor_analog_hook_off == 0x2c3318ull);
    assert(v140->addrs->vcursor_digital_hook_off == 0x2c3458ull);
    assert(v140->addrs->cam_pitch_hook_off == 0x196ef4ull);
    assert(v140->addrs->cam_yaw_hook_off == 0x19a060ull);
    assert(v140->addrs->cmnd_seq_hook_offs[0] == 0x1437e0ull);
    assert(v140->addrs->cmnd_seq_hook_offs[1] == 0x1437f0ull);
    assert(v140->addrs->cmnd_seq_hook_offs[2] == 0x14382cull);
    assert(v140->addrs->cmnd_seq_hook_offs[3] == 0x143884ull);

    char why[256] = {{0}};
    assert(game_version_select(dir130, why, sizeof why));
    assert(game_version() == v130 && g_ga == v130->addrs);
    assert(GA(cam60_hook_off) == 0x198958ull);
    assert(GA(vcursor_analog_hook_off) == 0x2c3218ull);

    assert(game_version_select(dir140, why, sizeof why));
    assert(game_version() == v140 && g_ga == v140->addrs);
    assert(GA(cam60_hook_off) == 0x198968ull);
    assert(GA(vcursor_analog_hook_off) == 0x2c3318ull);

    assert(game_version_select(dir_uni, why, sizeof why));
    assert(strcmp(game_version()->key, "vyw1_universal") == 0);
    assert(g_ga->pacing_off == 0 && g_ga->cam60_hook_off == 0 &&
           g_ga->vcursor_analog_hook_off == 0 && g_ga->vcursor_digital_hook_off == 0 &&
           g_ga->cam_pitch_hook_off == 0 && g_ga->cam_yaw_hook_off == 0 &&
           g_ga->cmnd_seq_hook_offs[0] == 0 && g_ga->cmnd_seq_hook_offs[1] == 0 &&
           g_ga->cmnd_seq_hook_offs[2] == 0 && g_ga->cmnd_seq_hook_offs[3] == 0);
    return 0;
}}
"""
    with tempfile.TemporaryDirectory() as tmp:
        tdir = Path(tmp)
        harness = tdir / 'test_ga.c'
        exe = tdir / ('test_ga.exe' if os.name == 'nt' else 'test_ga')
        harness.write_text(c_src, encoding='utf-8')

        for tag, bid, tid in (
            ('d130', V130_BID, ga.YW1_TITLE_ID),
            ('d140', V140_BID, ga.YW1_TITLE_ID),
            ('duni', '11223344556677889900AABBCCDDEEFF00112233', ga.YW1_TITLE_ID),
        ):
            root = tdir / tag
            (root / 'exefs').mkdir(parents=True)
            (root / 'romfs').mkdir(parents=True)
            (root / 'exefs' / 'main').write_bytes(_make_nso(bid))
            (root / 'exefs' / 'main.npdm').write_bytes(_make_npdm(tid))
            (root / 'romfs' / 'yw1_a.fa').write_bytes(b'test')

        subprocess.check_call([
            cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
            f'-I{RUNTIME}', str(RUNTIME / 'game_addresses.c'), str(harness),
            '-o', str(exe),
        ])
        subprocess.check_call([str(exe), str(tdir / 'd130'), str(tdir / 'd140'), str(tdir / 'duni')])


def test_runtime_static_audit():
    base_lit_re = re.compile(r'\b(?:MAIN_BASE|SDK_BASE|SUBSDK0_BASE)\s*\+\s*0x[0-9a-fA-F]+')
    bid_re = re.compile(r'B6E17235|7F35BDFC', re.IGNORECASE)
    allowed_bid_files = {
        (RUNTIME / 'game_addresses' / 'versions.h').resolve(),
        (RUNTIME / 'gamelib.c').resolve(),
    }
    for p in sorted(RUNTIME.rglob('*')):
        if p.suffix.lower() not in ('.c', '.cpp', '.mm', '.h'):
            continue
        text = p.read_text(encoding='utf-8')
        assert not base_lit_re.search(text), f'hardcoded base+hex offset literal in {p}'
        if p.resolve() not in allowed_bid_files:
            assert not bid_re.search(text), f'hardcoded Build ID in {p}'


def main():
    test_python_versions_and_universal()
    test_gen_hook_sites_consistency()
    test_native_c_table()
    test_runtime_static_audit()
    print('test_game_addresses: ALL PASS')


if __name__ == '__main__':
    main()
