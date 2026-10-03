import ctypes, importlib.util, json, os, pathlib, shutil, struct, subprocess, time
root=pathlib.Path(__file__).resolve().parents[1]
import argparse
parser=argparse.ArgumentParser(description='Controlled five-format B4 return and identity replacement regression; no visual acceptance.')
parser.add_argument('--exr',type=pathlib.Path,required=True)
parser.add_argument('--hdr',type=pathlib.Path,required=True)
parser.add_argument('--exe',type=pathlib.Path,default=root/'build/b1/blurfix/Qiewer.exe')
args=parser.parse_args()
spec=importlib.util.spec_from_file_location('gui_test',root/'tools/test_b2_psd_gpu_cache.py')
gui=importlib.util.module_from_spec(spec); spec.loader.exec_module(gui)
gui.EXE_PATH=args.exe
out=root/'test_artifacts'/('b4-repair-'+str(time.time_ns())); out.mkdir(parents=True)
real_exr=args.exr
real_hdr=args.hdr
results=[]
for fmt in ['exr','hdr','pic','tga','dds']:
    case=out/fmt; fixtures=case/'fixtures'; fixtures.mkdir(parents=True)
    a=fixtures/('a.'+fmt); b=fixtures/'b.tga'
    if fmt in ['exr','hdr','pic']:
        source=real_exr if fmt=='exr' else real_hdr
        shutil.copyfile(source,a)
    elif fmt=='tga':
        header=struct.pack('<BBBHHBHHHHBB',0,0,2,0,0,0,0,0,64,32,32,0x28)
        a.write_bytes(header+bytes([15,40,220,255])*2048); b.write_bytes(header+bytes([220,40,15,255])*2048)
    else:
        hdr=[124,0x100f,32,64,256,0,0]+[0]*11+[32,0x41,0,32,0xff,0xff00,0xff0000,0xff000000]+[0x1000,0,0,0,0]
        assert len(hdr)==31
        a.write_bytes(b'DDS '+struct.pack('<31I',*hdr)+bytes([220,40,15,255])*2048)
        b.write_bytes(b'DDS '+struct.pack('<31I',*hdr)+bytes([15,40,220,255])*2048)
    header=struct.pack('<BBBHHBHHHHBB',0,0,2,0,0,0,0,0,64,32,32,0x28)
    b.write_bytes(header+bytes([220,40,15,255])*2048)
    log=case/'run/Logs/Qiewer.log'
    env=os.environ.copy(); env['QIEWER_CONTROLLED_GUI_TEST_ROOT']=str(case/'run'); env['QIEWER_VERBOSE_DIAGNOSTICS']='1'
    proc=subprocess.Popen([str(gui.EXE_PATH),str(a)],env=env)
    hwnd=None
    try:
        deadline=time.monotonic()+10
        while time.monotonic()<deadline and not hwnd:
            hwnd=gui.find_qiewer_window(proc.pid); time.sleep(.1)
        if not hwnd: raise RuntimeError('no window')
        def records(): return gui.parse_diagnostic_logs(log)
        def wait_commit(name,prior):
            deadline=time.monotonic()+15
            while time.monotonic()<deadline:
                rs=records()
                if any(x['tag']=='DEFERRED_2D_GPU_UPLOAD' and name in x['message'] for x in rs[prior:]): return rs
                # Older upload diagnostic name: presentation epoch is committed only after successful ApplyCompletion.
                if any(x['tag']=='PRESENT_EPOCH' and 'advanced-preview-browse2d' in x['message'] and name in x['message'] for x in rs[prior:]): return rs
                time.sleep(.1)
            raise RuntimeError('no successful presentation '+name)
        wait_commit(a.name,0)
        start=len(records()); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYDOWN,gui.VK_RIGHT,0); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYUP,gui.VK_RIGHT,0)
        wait_commit(b.name,start)
        start=len(records()); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYDOWN,gui.VK_LEFT,0); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYUP,gui.VK_LEFT,0)
        rs=wait_commit(a.name,start); back=rs[start:]
        hits=[x for x in back if x['tag']=='DEFERRED_2D_CPU_HIT' and a.name in x['message']]
        decodes=[x for x in back if x['tag']=='DEFERRED_2D_DECODE' and a.name in x['message']]
        if not hits or decodes: raise RuntimeError('return must hit CPU and skip decode')
        result={'format':fmt,'status':'PASS','source_decodes':sum(x['tag']=='DEFERRED_2D_DECODE' for x in rs),'return_cpu_hits':len(hits),'return_decodes':len(decodes),'visual_acceptance':'NOT_TESTED'}
        if fmt=='tga':
            # Replace the project-owned A while viewing B, then return. Its old CPU record must be rejected.
            start=len(records()); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYDOWN,gui.VK_RIGHT,0); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYUP,gui.VK_RIGHT,0); wait_commit(b.name,start)
            replacement=fixtures/'a.replacement'; replacement.write_bytes(header+bytes([30,210,80,255])*2048); os.replace(replacement,a)
            start=len(records()); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYDOWN,gui.VK_LEFT,0); ctypes.windll.user32.PostMessageW(hwnd,gui.WM_KEYUP,gui.VK_LEFT,0)
            rs=wait_commit(a.name,start); changed=rs[start:]
            if not any(x['tag']=='DEFERRED_2D_MISS' and 'identity_mismatch' in x['message'] for x in changed): raise RuntimeError('replacement did not reject old identity')
            if not any(x['tag']=='DEFERRED_2D_DECODE' for x in changed): raise RuntimeError('replacement did not decode new pixels')
            result['identity_replacement']='PASS'
        results.append(result)
    except Exception as e:
        results.append({'format':fmt,'status':'FAIL','error':str(e)})
    finally:
        if hwnd: ctypes.windll.user32.PostMessageW(hwnd,gui.WM_CLOSE,0,0)
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired: proc.kill(); proc.wait(timeout=5)
    print(json.dumps(results[-1]),flush=True)
(out/'results.json').write_text(json.dumps(results,indent=2),encoding='utf-8')
print('ARTIFACTS='+str(out),flush=True)
raise SystemExit(0 if all(x['status']=='PASS' for x in results) else 1)
