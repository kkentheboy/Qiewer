from pathlib import Path

src = Path('.github/workflows/qiewer-task-phase14-ui-only.yml').read_text(encoding='utf-8').splitlines()
step_name = '      - name: Live fast-browse metadata-band animation in isolated Session1 SYSTEM identity'
try:
    i = src.index(step_name)
except ValueError:
    raise SystemExit('existing UI-only acceptance step missing')

if i + 2 >= len(src) or src[i + 1].strip() != 'shell: powershell' or src[i + 2].strip() != 'run: |':
    raise SystemExit('existing UI-only acceptance step shape changed')

out = []
for line in src[i + 3:]:
    if line.startswith('      - name: '):
        break
    if line.startswith('          '):
        out.append(line[10:])
    elif line.strip() == '':
        out.append('')
    else:
        raise SystemExit('unexpected indentation in UI-only acceptance body: ' + line)

if not any('PHASE14_FAST_BROWSE_UI_FEEDBACK=PASS' in line for line in out):
    raise SystemExit('strict acceptance body incomplete')

matches = []
for j, line in enumerate(out[:-1]):
    if line.strip() == 'Start-Sleep -Milliseconds 2200' and out[j + 1].strip() == '$base=[N14]::CaptureBaseline($hwnd)':
        matches.append(j)
if len(matches) != 1:
    raise SystemExit(f'expected one readiness wait/baseline pair, got {len(matches)}')

j = matches[0]
indent = out[j][:len(out[j]) - len(out[j].lstrip())]
replacement = [
    indent + '$readyLuma=255.0',
    indent + 'for($ready=0;$ready -lt 40;$ready++){',
    indent + '  Start-Sleep -Milliseconds 250',
    indent + '  $readyLuma=[N14]::CenterLuma($hwnd)',
    indent + '  if($readyLuma -lt 245.0){break}',
    indent + '}',
    indent + 'L ("PHASE14_INITIAL_READY_LUMA={0:N2}" -f $readyLuma)',
    indent + "if($readyLuma -ge 245.0){throw 'Initial fixture never became visibly ready'}",
    out[j + 1],
]
out[j:j + 2] = replacement

Path('phase14_strict_ui_gate.ps1').write_text('\n'.join(out) + '\n', encoding='utf-8-sig')
print('PHASE14_STRICT_GATE_EXTRACT=PASS')
