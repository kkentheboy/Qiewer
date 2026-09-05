from pathlib import Path

p = Path('phase14_strict_ui_gate.ps1')
s = p.read_text(encoding='utf-8-sig')
needle = "$env:QIEWER_CONTROLLED_GUI_TEST_ROOT="
lines = s.splitlines()
hits = [i for i, line in enumerate(lines) if needle in line]
if len(hits) != 1:
    raise SystemExit(f'expected one controlled GUI env line, got {len(hits)}')
i = hits[0]
indent = lines[i][:len(lines[i]) - len(lines[i].lstrip())]
lines.insert(i + 1, indent + "$env:QIEWER_VERBOSE_DIAGNOSTICS='1'")
p.write_text('\n'.join(lines) + '\n', encoding='utf-8-sig')
print('PHASE14_VERBOSE_GATE_PATCH=PASS')
