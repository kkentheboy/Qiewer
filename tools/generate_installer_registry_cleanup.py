"""Derive uninstall value expectations from the installer's single Registry table.

The generated JSON is package data, not a second maintained registration list.
No registry APIs are used by this build adapter.
"""
import argparse
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def derive_plan(source: str, version_source: str) -> dict:
    definitions = dict(re.findall(r'^#define\s+(\w+)\s+"([^"\n]*)"\s*$',
                                  source + '\n' + version_source, re.M))
    definitions['MyAppVersion'] = definitions['QiewerVersion']
    section = source.split('[Registry]', 1)[1].split('[Code]', 1)[0]
    rows = []
    for line in section.splitlines():
        if not line.startswith('Root:'): continue
        fields = dict(re.findall(r'(\w+):\s*("(?:[^"\n]|"")*"|[^;\n]+)', line))
        for name, value in list(fields.items()):
            fields[name] = value.strip().strip('"').replace('""', '"') if not value.strip().startswith('"') else value.strip()[1:-1].replace('""', '"')
        if 'ValueType' not in fields:
            continue  # Container-only rows never authorize a value/tree deletion.
        if fields['Root'] != 'HKLM' or fields['ValueType'] != 'string':
            raise ValueError('Unsupported registry table row: ' + line)
        row = {k: fields[k] for k in ('Subkey', 'ValueName', 'ValueData')}
        for key in row:
            row[key] = re.sub(r'\{#(\w+)\}', lambda m: definitions.get(m[1], m[0]), row[key])
            # Inno's escaped literal opening brace in CLSID values.
            row[key] = row[key].replace('{{', '{')
        unknown = set(re.findall(r'\{#(\w+)\}', '\n'.join(row.values())))
        if unknown - {'ShellProviderFileName', 'CmykThumbnailFileName'}:
            raise ValueError('Unresolved registry constants: ' + str(unknown))
        rows.append(row)
    groups = {}
    for row in rows:
        path = row['Subkey']
        if path.startswith('Software\\Classes\\SystemFileAssociations\\') and '\\shell\\' in path:
            prefix, verb = path.split('\\shell\\', 1)
            group = prefix + '\\shell\\' + verb.split('\\', 1)[0]
        elif path.startswith('Software\\Classes\\'):
            rest = path[len('Software\\Classes\\'):]
            count = 2 if rest.startswith('Applications\\') else 1
            group = 'Software\\Classes\\' + '\\'.join(rest.split('\\')[:count])
        else:
            group = path
        groups.setdefault(group, []).append(row)
    result = []
    for values in groups.values():
        guard = next((r for r in values if r['Subkey'].endswith('\\command') and r['ValueName'] == ''), None)
        guard = guard or next((r for r in values if r['Subkey'].endswith('\\DropTarget') and r['ValueName'] == 'Clsid'), None)
        # Independent private values have no shared class owner; match each value.
        if guard is None:
            result.extend({'Guard': r, 'Values': [r]} for r in values)
        else:
            result.append({'Guard': guard, 'Values': [r for r in values if r != guard] + [guard]})
    # Capability names and targets come from the existing production calls,
    # rather than interpreting every value in this shared container as ours.
    capabilities = []
    seen = set()
    for extension, constant in re.findall(
            r"RegisterCapability\('([^']+)',\s*(\w+)\)", source):
        if not constant.endswith('ProgIdName'):
            raise ValueError('Unsupported capability target: ' + constant)
        target = definitions[constant.removesuffix('Name')]
        pair = (extension, target)
        if pair in seen: continue
        seen.add(pair)
        row = {'Subkey': 'Software\\Qiewer\\Capabilities\\FileAssociations',
               'ValueName': extension, 'ValueData': target}
        capabilities.append({'Guard': row, 'Values': [row]})
    if not capabilities:
        raise ValueError('Installer capability declarations are missing')
    return {'Groups': result + capabilities, 'Capabilities': capabilities}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    destination = args.output.resolve()
    destination.relative_to(ROOT)
    plan = derive_plan((ROOT / 'installer/Qiewer_core.iss').read_text(encoding='utf-8-sig'),
                       (ROOT / 'version.iss').read_text(encoding='utf-8-sig'))
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(json.dumps(plan, ensure_ascii=False, indent=2), encoding='utf-8')
    print('Derived installer registry cleanup:', sum(len(g['Values']) for g in plan['Groups']), 'values')
