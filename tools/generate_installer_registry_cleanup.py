"""Derive uninstall value expectations from the installer's single Registry table.

The generated JSON is package data, not a second maintained registration list.
No registry APIs are used by this build adapter.
"""
import argparse
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def derive_provider_version_defines(header: str) -> str:
    raster = re.search(r'kRasterProvider\[\]\s*=\s*L"(\d+\.\d+\.\d+)"', header)
    revision = re.search(r'kRasterCacheRevision\s*=\s*(\d+)u', header)
    shell = re.search(r'kShellProvider\[\]\s*=\s*L"(\d+)"', header)
    if not raster or not revision or not shell:
        raise ValueError("Invalid thumbnail provider version authority")
    return (
        f'#define CmykThumbnailProviderVersion "{raster[1]}"\n'
        f'#define CmykThumbnailCacheRevision "{revision[1]}"\n'
        f'#define ShellThumbnailProviderVersion "{shell[1]}"\n'
    )


def derive_dynamic_rows(source: str, definitions: dict) -> tuple[list, list]:
    """Evaluate the narrowly scoped production Inno registration procedures.

    Fail closed if a new expression cannot be understood; do not silently
    omit a dynamic value from the package ownership plan.
    """
    constants = dict(re.findall(r"^\s*(\w+)\s*=\s*'([^']*)';", source, re.M))
    for name, value in constants.items():
        if name.endswith('ProgIdName') or name in ('ThumbnailHandlerGuid', 'ShellThumbnailClsidName', 'CmykThumbnailClsidName'):
            definitions[name] = re.sub(r'\{#(\w+)\}', lambda m: definitions[m[1]], value)
    def evaluate(expression, variables):
        parts = re.findall(r"'[^']*'|\w+|\+", expression)
        if ''.join(parts) != re.sub(r"'[^']*'|\s+", lambda m: m[0] if m[0].startswith("'") else '', expression):
            raise ValueError("Unsupported Inno registry expression: " + expression)
        values = []
        for part in parts:
            if part == '+':
                continue
            if part.startswith("'"):
                values.append(re.sub(r'\{#(\w+)\}', lambda m: definitions[m[1]], part[1:-1]))
            elif part in variables:
                values.append(variables[part])
            else:
                values.append(definitions[part])
        return ''.join(values)
    def writes(procedure, variables):
        body = source.split('procedure ' + procedure, 1)[1].split('\nend;', 1)[0]
        matches = re.findall(r"RegWriteStringValue\((HKLM|HKCU),\s*(.*?),\s*(.*?),\s*(.*?)\);", body, re.S)
        if not matches or len(re.findall(r'\bRegWrite\w+Value\s*\(', body)) != len(matches):
            raise ValueError("Unparsed dynamic registry writes: " + procedure)
        for root, subkey, name, value in matches:
            yield {'Root': root, 'Subkey': evaluate(subkey, variables),
                   'ValueName': evaluate(name, variables), 'ValueData': evaluate(value, variables)}
    # Account for every write site, not just the two registration procedures.
    # TypeOverlay below is a restoration of a captured prior value, not a
    # Qiewer-owned registration, so never add it to the deletion plan.
    code = source.split('[Code]', 1)[1]
    known_sites = []
    for procedure in ('RegisterProgIdThumbnailBindings', 'RegisterCapability'):
        body = source.split('procedure ' + procedure, 1)[1].split('\nend;', 1)[0]
        known_sites.extend(re.findall(r'\bRegWrite\w+Value\s*\(', body))
    restore = re.findall(r"RegWriteStringValue\(HKLM,\s*AssociationKey,\s*'TypeOverlay',\s*Previous\)", code)
    if len(restore) != 1:
        raise ValueError('Unexpected TypeOverlay restoration write')
    mui = re.findall(
        r"RegWriteStringValue\(HKCU,\s*('Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\Shell\\MuiCache'),\s*ExpandConstant\(('[^']+')\),\s*('Qiewer')\);",
        code)
    if len(mui) != 1:
        raise ValueError('Unparsed installer MuiCache write')
    all_sites = re.findall(r'\bRegWrite\w+Value\s*\(', code)
    if len(all_sites) != len(known_sites) + len(restore) + len(mui):
        raise ValueError('Unclassified dynamic registry write in installer Code')

    capabilities = []
    dynamic = list(writes('RegisterProgIdThumbnailBindings', {}))
    subkey, name, value = mui[0]
    # The name contains {app}; expand it at uninstall against the actual
    # install directory, just as for registry value data.
    dynamic.append({'Root': 'HKCU', 'Subkey': evaluate(subkey, {}),
                    'ValueName': evaluate(name, {}), 'ValueData': evaluate(value, {})})
    for extension, constant in dict.fromkeys(re.findall(r"RegisterCapability\('([^']+)',\s*(\w+)\)", source)):
        for row in writes('RegisterCapability', {'Ext': extension, 'ProgId': definitions[constant]}):
            if row['Subkey'] == 'Software\\Qiewer\\Capabilities\\FileAssociations':
                capabilities.append(row)
            else:
                dynamic.append(row)
    if not capabilities:
        raise ValueError('Installer capability declarations are missing')
    return dynamic, capabilities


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
    dynamic_rows, capability_rows = derive_dynamic_rows(source, definitions)
    # Dynamic rows, including ProgID handlers, each have their own value guard.
    # Never rely on a shared ProgID's command to prove handler ownership.
    independent = [{'Guard': row, 'Values': [row]} for row in dynamic_rows]
    capabilities = [{'Guard': row, 'Values': [row]} for row in capability_rows]
    return {'Groups': result + independent + capabilities, 'Capabilities': capabilities}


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
    (destination.parent / 'thumbnail_provider_versions.iss').write_text(
        derive_provider_version_defines((ROOT / 'src/thumbnail_provider_versions.h').read_text(encoding='utf-8-sig')),
        encoding='ascii')
    print('Derived installer registry cleanup:', sum(len(g['Values']) for g in plan['Groups']), 'values')
