"""host_divergence_sites: log parsing, symbolizer output and guest-instruction lookup.

Inputs are small hand-written samples in the exact formats the tool reads:
report lines from guest_runtime.cpp, llvm-symbolizer --inlines output, and lifted C.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import host_divergence_sites as tool  # noqa: E402

LOG = [
    '11-30 16:00:01.000  1  2 W NFSU2   : Host divergence float-cast-overflow site=+0x1a2b func=004e1740 hits=5 new=5',
    '11-30 16:00:03.000  1  2 W NFSU2   : Host divergence float-cast-overflow site=+0x1a2b func=004e1740 hits=12 new=7',
    '11-30 16:00:03.000  1  2 W NFSU2   : Host divergence float-cast-overflow site=+0x30 func=00401000 hits=1 new=1',
    '11-30 16:00:03.000  1  2 I NFSU2   : Audio mix: active=1 peak=0.5 clipped=0',
]

# llvm-symbolizer --inlines: function line, location line, blank line between addresses.
SYMBOLIZED = """fp_i16_store
D:/x/recomp_types.h:961:5
sub_004E1740
D:/x/gen/recomp_0016.c:4896:27

sub_00401000
D:\\x\\gen\\recomp_0000.c:12:3

"""

SOURCE = [
    'void sub_004E1740(void) {',                       # line 1
    '    int _fpu_cmp = 0;',                            # line 2
    '    MEM16(esp + 0x18) = (uint16_t)fp_to_i16(fp_pop()); /* 0x004E179C: fistp word ptr [esp + 0x18] */',  # 3
    '    { V128 _s = v128_q(g_mm[6]); V128 _r = _s; }',  # line 4
    '    /* 0x00814C3E: pmulhw mm4, mm6 */',              # line 5
]


def test_parse_log_keeps_highest_total_and_first_function():
    # źródło: policzone ręcznie z LOG: site 0x1a2b ma sumy 5 i 12, site 0x30 sumę 1.
    assert tool.parse_log(LOG) == {0x1a2b: (0x004E1740, 12), 0x30: (0x00401000, 1)}


def test_symbolizer_blocks_and_frame_choice():
    blocks = tool.parse_symbolizer(SYMBOLIZED)
    # źródło: SYMBOLIZED ma dwa adresy, pierwszy z dwiema ramkami (inline helper + funkcja).
    assert [len(block) for block in blocks] == [2, 1]
    # źródło: najgłębsza ramka w recomp_NNNN.c to druga ramka pierwszego bloku.
    assert tool.pick_frame(blocks[0]) == ('sub_004E1740', 'D:/x/gen/recomp_0016.c', 4896)
    # źródło: ścieżka z ukośnikami wstecznymi też jest plikiem gry.
    assert tool.pick_frame(blocks[1])[2] == 12
    # źródło: same ramki nagłówka nie wskazują instrukcji gry.
    assert tool.pick_frame([('fp_i16_store', 'D:/x/recomp_types.h', 961)]) is None


def test_guest_instruction_same_line_and_next_line():
    # źródło: komentarz w linii 3 SOURCE.
    assert tool.guest_instruction(SOURCE, 3) == (0x004E179C, 'fistp word ptr [esp + 0x18]')
    # źródło: kod SIMD w linii 4, komentarz w linii 5 (format lifta MMX).
    assert tool.guest_instruction(SOURCE, 4) == (0x00814C3E, 'pmulhw mm4, mm6')
    # źródło: ani linia 1, ani linia 2 SOURCE nie mają komentarza z adresem -> brak.
    assert tool.guest_instruction(SOURCE, 1) == (None, None)
    # źródło: definicja funkcji w linii 1.
    assert tool.enclosing_function(SOURCE, 3) == 0x004E1740
