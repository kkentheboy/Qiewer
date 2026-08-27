from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
read=lambda p:(ROOT/p).read_text(encoding='utf-8-sig')
cm=read('CMakeLists.txt'); eng=read('src/restore_engine.cpp'); hdr=read('src/restore_engine.h')
skin=read('src/restore_skin_v13.cpp'); adapter=read('src/auto_optimize_restore_adapter.cpp')
settings=read('src/settings_persistence.cpp'); sh=read('src/settings.h'); main=read('src/main.cpp')
boot=read('tools/bootstrap_deps.ps1'); rel=read('build_release.bat'); vs=read('tools/vscode_build.bat'); iss=read('installer/Qiewer.iss')
prov=read('tools/RESTORE_V13_PROVENANCE.txt')

assert 'set(QIEWER_VERSION "4.5.167")' in cm
assert 'QIEWER_OPENCV_VERSION "4.13.0"' in cm
for token in ['src/auto_optimize_restore_adapter.cpp','src/restore_engine.cpp','src/restore_skin_v13.cpp','opencv_world4130.dll','haarcascade_frontalface_alt2.xml','haarcascade_eye.xml']:
    assert token in cm, token
assert 'python_skin_v5_pending' not in eng
assert 'applySkinV13' in eng and 'applySkinV13' in skin
assert 'applyV93Residual' in skin
assert '(void)d;' not in skin
# MSVC /W4 /WX: weighted global fallback accumulates in double, then crosses explicitly into the float Lab chain.
for token in [
    'static_cast<float>(gs[1])-cs.a', 'static_cast<float>(gs[2])-cs.b',
    'static_cast<float>(gb[1])-cb.a', 'static_cast<float>(gb[2])-cb.b',
    'static_cast<float>(gf[1])-cf.a', 'static_cast<float>(gf[2])-cf.b',
]:
    assert token in skin, token
for token in ['GaussianBlur', 'candidateTile', 'edgeFade', 'validateEditGamut', 'labToLinearSrgb', 'CascadeClassifier', 'numa / den', 'numb / den']:
    assert token in skin, token
assert 'cascade_root' in hdr and 'haarcascades' in adapter
# Product order: density -> scene -> gamut -> WB -> V13 skin -> chroma-only.
runner=eng[eng.index('if (options.stage_callback) options.stage_callback("density")'):]
pos={k:runner.find(v) for k,v in {
    'density':'applyDensity(baselineLab', 'scene':'applySceneOwner(baselineLab',
    'gamut':'quality10ConditionalGamut(baselineLab', 'wb':'applyExternalWb(sourceRgb',
    'skin':'applySkinV13(sourceLab', 'chroma':'applyChromaOnlyExact(resultRgb'
}.items()}
assert all(v>=0 for v in pos.values()), pos
assert pos['density'] < pos['scene'] < pos['gamut'] < pos['wb'] < pos['skin'] < pos['chroma'], pos
# 100/100 is exact Restore result, and UI/default persistence uses the same canonical strength.
assert 'luminanceStrength >= 0.999999f && colorStrength >= 0.999999f' in adapter
assert 'int autoOptimizeStrength = 100;' in sh
assert 'DefaultsRevision", L"530"' in settings
assert 'optimizeStrength == 80 && optimizeLuminance == 80 && optimizeColor == 80' in settings
assert 'constexpr int defaultValue = 100;' in main
# OpenCV acceleration is allowed only where the established visual/math contract is preserved.
for f,toks in {
    'src/preview_proxy.cpp':['cv::resize','cv::INTER_AREA'],
    'src/split_detector.cpp':['cv::resize','cv::INTER_AREA','cv::Scharr','cv::Canny','cv::morphologyEx'],
    'src/chroma_key.cpp':['cv::connectedComponents'],
}.items():
    txt=read(f)
    for t in toks: assert t in txt,(f,t)
# Destructive scaling and chroma feather retain the original pixel contract; unsafe substitutions stay out.
assert 'cv::resize' not in read('src/image_scale.cpp')
assert 'cv::distanceTransform' not in read('src/chroma_key.cpp')
# Split OpenCV evidence is auxiliary: legacy sampled pixels remain authoritative and evidence is gated.
split=read('src/split_detector.cpp')
assert 'Keep the established nearest-sample analysis pixels exactly' in split
assert 'legacyEdge >= 3.0f' in split and 'legacyEdge * 0.25f' in split
assert '0.72f * lineEvidence' not in split
# Alpha-aware compatibility/analyzer remains in front of Restore; fully transparent images are no-op.
assert 'BuildLegacyAutoOptimizePlan(source, plan, shouldCancel)' in adapter
assert 'FindVisibleRegion' in adapter and 'alphaThreshold' in adapter
assert 'visible.bounds' in adapter and 'analysis padding only' in adapter
# OpenCV acceleration paths keep in-process legacy/runtime fallback instead of becoming failure owners.
for f in ['src/preview_proxy.cpp','src/split_detector.cpp','src/chroma_key.cpp']:
    txt=read(f)
    assert 'catch (const cv::Exception&)' in txt, f
# Runtime/data must survive all shipping paths.
for txt,name in [(boot,'bootstrap'),(rel,'release'),(vs,'vscode'),(iss,'installer')]:
    assert 'opencv' in txt.lower(), name
for txt,name in [(rel,'release'),(vs,'vscode'),(iss,'installer')]:
    for t in ['haarcascade_frontalface_alt2.xml','haarcascade_eye.xml']:
        assert t in txt,(name,t)
for sha in [
'b50651a8d8ffa668830bc796c53df5ae885bd5a722fa3ce980582fa9c6a11063',
'e1053acdc9561465ed6c05b8adef5934904c3c879b3ce54fc6f02a01a4ed2eec',
'7ed57c8a1775deedf925047b4b0ccb81cad33cbdcb3f0c77062c508775d435cd',
'224e4203d90f80163927035ff462f8bad928e87662590e852327eaa6f3efc53b',
'213d821f93c5669effaf0e51a03a68645b30b3b880a43aeb045ef6a03450677e']:
    assert sha in prov
print('opencv restore v13 contract OK')
