$ErrorActionPreference='Stop'
$repo=(Get-Location).Path
$main='src\main.cpp'
$originalExe=Join-Path $env:RUNNER_TEMP 'Qiewer.phase14.original.exe'
$diag=Join-Path $env:LOCALAPPDATA 'Qiewer\Logs\Qiewer.log'
try {
  if((git hash-object $main).Trim() -ne '41de72f730f9766de12959a3e991c760ffcef399'){throw 'main.cpp product drift before instrumentation'}
  if(-not(Test-Path 'build\Qiewer.exe')){throw 'Missing preserved Release Qiewer.exe'}
  Copy-Item 'build\Qiewer.exe' $originalExe -Force

  @'
from pathlib import Path
p=Path('src/main.cpp')
s=p.read_text(encoding='utf-8')
def insert_after(text, fn, anchor, addition):
    start=text.find(fn)
    if start < 0: raise SystemExit('missing function '+fn)
    pos=text.find(anchor,start)
    if pos < 0: raise SystemExit('missing anchor in '+fn+': '+anchor)
    pos += len(anchor)
    return text[:pos]+addition+text[pos:]
def insert_start(text, fn, addition):
    start=text.find(fn)
    if start < 0: raise SystemExit('missing function '+fn)
    brace=text.find('{',start)
    if brace < 0: raise SystemExit('missing opening brace '+fn)
    return text[:brace+1]+addition+text[brace+1:]
s=insert_after(s,'void StartNavigationProcessFeedback(',
    'navigationAwaitingNewFrame_ = true;',
    '\n        fasticc::AppendDiagnosticLogVerbose(L"NAVDBG", L"start active=" + std::to_wstring(navigationProcessFeedbackActive_) + L" awaiting=" + std::to_wstring(navigationAwaitingNewFrame_) + L" dir=" + std::to_wstring(navigationProcessDirection_) + L" burst=" + std::to_wstring(navigationProcessBurst_) + L" started=" + std::to_wstring(navigationProcessFeedbackStartedAt_) + L" last=" + std::to_wstring(navigationProcessFeedbackLastAt_));')
s=insert_after(s,'void AdvanceUiFeedbackFrame(ULONGLONG nowMs)',
    'const ULONGLONG feedbackNow = nowMs;',
    '\n        if (navigationProcessFeedbackActive_) fasticc::AppendDiagnosticLogVerbose(L"NAVDBG", L"tick now=" + std::to_wstring(feedbackNow) + L" active=1 awaiting=" + std::to_wstring(navigationAwaitingNewFrame_) + L" opacity=" + std::to_wstring(NavigationMetadataBandOpacity()) + L" canAnimate=" + std::to_wstring(WindowCanAnimateUiFeedback()));')
s=insert_start(s,'void DrawNavigationMetadataBand(',
    '\n        if (navigationProcessFeedbackActive_) fasticc::AppendDiagnosticLogVerbose(L"NAVDBG", L"draw-enter now=" + std::to_wstring(GetTickCount64()) + L" awaiting=" + std::to_wstring(navigationAwaitingNewFrame_) + L" opacity=" + std::to_wstring(NavigationMetadataBandOpacity()) + L" rect=" + std::to_wstring(backgroundRect.left) + L"," + std::to_wstring(backgroundRect.top) + L"," + std::to_wstring(backgroundRect.right) + L"," + std::to_wstring(backgroundRect.bottom));')
s=insert_after(s,'void DisplayLoadedImage(',
    'navigationAwaitingNewFrame_ = false;',
    '\n            fasticc::AppendDiagnosticLogVerbose(L"NAVDBG", L"frame-commit active=" + std::to_wstring(navigationProcessFeedbackActive_) + L" started=" + std::to_wstring(navigationProcessFeedbackStartedAt_) + L" last=" + std::to_wstring(navigationProcessFeedbackLastAt_) + L" opacity=" + std::to_wstring(NavigationMetadataBandOpacity()));')
p.write_text(s,encoding='utf-8')
'@ | python -
  if($LASTEXITCODE){throw 'instrumentation patch failed'}
  git diff --check -- $main
  if($LASTEXITCODE){throw 'instrumentation diff invalid'}
  $count=(Select-String -Path $main -Pattern 'NAVDBG' -AllMatches).Matches.Count
  Write-Host "INSTRUMENTATION_NAVDBG_MARKERS=$count"
  if($count -ne 4){throw "expected 4 NAVDBG markers, got $count"}

  $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if(-not(Test-Path $vswhere)){throw 'vswhere missing'}
  $vs=(& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
  if(-not$vs){throw 'VS2022 BuildTools not found'}
  $vcvars=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
  if(-not(Test-Path $vcvars)){throw 'vcvars64.bat missing'}
  $buildCmd='call "'+$vcvars+'" >nul && cmake --build "'+(Join-Path $repo 'build')+'" --target Qiewer'
  cmd.exe /d /s /c $buildCmd
  if($LASTEXITCODE){throw 'instrumented Qiewer target build failed'}
  Write-Host 'INSTRUMENTED_BUILD=PASS'

  Remove-Item $diag -Force -ErrorAction SilentlyContinue
  $e=@(Get-Process explorer -ErrorAction SilentlyContinue|Where-Object{[int]$_.SessionId -gt 0}|Sort-Object SessionId,Id)
  if(-not$e.Count){throw 'No interactive Explorer session'}
  $target=[uint32]$e[0].SessionId
  $root=Join-Path $env:PUBLIC ("Documents\QiewerPhase14InstrumentV2_"+$env:GITHUB_RUN_ID)
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $root|Out-Null
  $child=Join-Path $root 'child.ps1';$childLog=Join-Path $root 'child.log';$exe=(Resolve-Path 'build\Qiewer.exe').Path
  @'
param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop';function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try{
  $id=[Security.Principal.WindowsIdentity]::GetCurrent();$session=[int](Get-Process -Id $PID).SessionId
  L "INSTR2_IDENTITY=$($id.Name) sid=$($id.User.Value) session=$session"
  if($session-le0-or$id.User.Value-ne'S-1-5-18'){throw 'SYSTEM Session1 required'}
  if(@(Get-Process Qiewer -ErrorAction SilentlyContinue|Where-Object{[int]$_.SessionId-eq$session}).Count){throw 'Existing Qiewer in target session'}
  $profile=Join-Path $Root 'profile';New-Item -ItemType Directory -Force $profile|Out-Null
  @"
[Viewing]
UiAnimations=1
AutoFit=1
StartMaximized=1
ToolbarShowOnStartup=0
"@|Set-Content (Join-Path $profile 'settings.ini') -Encoding Unicode
  $env:QIEWER_CONTROLLED_GUI_TEST_ROOT=$profile;$env:QIEWER_VERBOSE_DIAGNOSTICS='1'
  Add-Type -AssemblyName System.Drawing
  Add-Type -TypeDefinition @"
using System;using System.Runtime.InteropServices;using System.Text;
[StructLayout(LayoutKind.Sequential)]public struct MI14I2{public int dx,dy;public uint data,flags,time;public UIntPtr extra;}[StructLayout(LayoutKind.Sequential)]public struct KI14I2{public ushort vk,scan;public uint flags,time;public UIntPtr extra;}[StructLayout(LayoutKind.Sequential)]public struct HI14I2{public uint msg;public ushort low,high;}[StructLayout(LayoutKind.Explicit)]public struct IU14I2{[FieldOffset(0)]public MI14I2 mi;[FieldOffset(0)]public KI14I2 ki;[FieldOffset(0)]public HI14I2 hi;}[StructLayout(LayoutKind.Sequential)]public struct IN14I2{public uint type;public IU14I2 u;}
public static class N14I2{[DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr GetForegroundWindow();[DllImport("user32.dll")]public static extern bool ShowWindow(IntPtr h,int c);[DllImport("user32.dll")]public static extern bool BringWindowToTop(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr SetFocus(IntPtr h);[DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr h,IntPtr p);[DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();[DllImport("user32.dll")]static extern bool AttachThreadInput(uint a,uint b,bool c);[DllImport("user32.dll",SetLastError=true)]static extern uint SendInput(uint n,IN14I2[] a,int cb);[DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetWindowText(IntPtr h,StringBuilder s,int n);public static bool Foreground(IntPtr h){ShowWindow(h,9);IntPtr fg=GetForegroundWindow();uint cur=GetCurrentThreadId(),ft=fg==IntPtr.Zero?0:GetWindowThreadProcessId(fg,IntPtr.Zero),tt=GetWindowThreadProcessId(h,IntPtr.Zero);bool af=false,at=false;try{if(ft!=0&&ft!=cur)af=AttachThreadInput(cur,ft,true);if(tt!=0&&tt!=cur)at=AttachThreadInput(cur,tt,true);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);}finally{if(at)AttachThreadInput(cur,tt,false);if(af)AttachThreadInput(cur,ft,false);}return GetForegroundWindow()==h;}static void Key(ushort vk){IN14I2[] a=new IN14I2[2];a[0].type=1;a[0].u.ki.vk=vk;a[1].type=1;a[1].u.ki.vk=vk;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(IN14I2)));if(n!=2)throw new Exception("SendInput="+n+" err="+Marshal.GetLastWin32Error());}public static void Right(){Key(0x27);}public static void Left(){Key(0x25);}public static string Title(IntPtr h){var s=new StringBuilder(1024);GetWindowText(h,s,s.Capacity);return s.ToString();}}
"@
  $base=Join-Path $Root 'base.jpg';$b=[Drawing.Bitmap]::new(7200,4800,[Drawing.Imaging.PixelFormat]::Format24bppRgb);$g=[Drawing.Graphics]::FromImage($b);try{$g.Clear([Drawing.Color]::FromArgb(92,92,92))}finally{$g.Dispose()};$b.Save($base,[Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose();$images=@();for($i=0;$i-lt5;$i++){$p=Join-Path $Root ('inst{0:D2}.jpg'-f$i);Copy-Item $base $p;$images+=$p}
  $proc=$null
  try{
    $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$images[0]+'"') -PassThru
    for($w=0;$w-lt160;$w++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw "Qiewer exit $($proc.ExitCode)"};$proc.Refresh();if($proc.MainWindowHandle-ne[IntPtr]::Zero){break}}
    $h=$proc.MainWindowHandle;if($h-eq[IntPtr]::Zero){throw 'No window'};if(-not[N14I2]::Foreground($h)){throw 'foreground failed'};L "INSTR2_FOREGROUND=$([N14I2]::GetForegroundWindow()-eq$h)";Start-Sleep -Milliseconds 2200
    $t0=[N14I2]::Title($h);L "INSTR2_TITLE0=$t0";$ready=$false
    for($a=0;$a-lt20;$a++){if(-not[N14I2]::Foreground($h)){throw 'foreground lost during readiness'};[N14I2]::Right();Start-Sleep -Milliseconds 250;$t=[N14I2]::Title($h);if($t-ne$t0){$ready=$true;break};Start-Sleep -Milliseconds 150}
    L "INSTR2_READY=$ready title=$t";if(-not$ready){throw 'navigation readiness failed'}
    [N14I2]::Left();for($n=0;$n-lt30;$n++){Start-Sleep -Milliseconds 80;if([N14I2]::Title($h)-eq$t0){break}};L "INSTR2_RETURN=$([N14I2]::Title($h))";Start-Sleep -Milliseconds 850
    if(-not[N14I2]::Foreground($h)){throw 'foreground lost before measured nav'};$before=[N14I2]::Title($h);[N14I2]::Right();Start-Sleep -Milliseconds 1500;$after=[N14I2]::Title($h);L "INSTR2_MEASURED before=$before after=$after";if($after-eq$before){throw 'measured navigation did not commit'}
  }finally{if($proc-and-not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};try{if(-not$proc.WaitForExit(2500)){Stop-Process $proc.Id -Force}}catch{}}}
  exit 0
}catch{L('INSTR2_ERROR='+($_|Out-String));exit 1}
'@ | Set-Content $child -Encoding UTF8

  Add-Type -TypeDefinition @'
using System;using System.ComponentModel;using System.Runtime.InteropServices;using System.Text;
public static class L14IV2{[StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]public struct SI{public int cb;public string a,b,c;public int d,e,f,g,h,i,j,k;public short l,m;public IntPtr n,o,p,q;}[StructLayout(LayoutKind.Sequential)]public struct PI{public IntPtr p,t;public uint pid,tid;}[DllImport("kernel32.dll")]static extern IntPtr GetCurrentProcess();[DllImport("advapi32.dll",SetLastError=true)]static extern bool OpenProcessToken(IntPtr p,uint a,out IntPtr t);[DllImport("advapi32.dll",SetLastError=true)]static extern bool DuplicateTokenEx(IntPtr e,uint a,IntPtr x,int l,int ty,out IntPtr t);[DllImport("advapi32.dll",SetLastError=true)]static extern bool SetTokenInformation(IntPtr t,int c,ref uint v,uint n);[DllImport("userenv.dll",SetLastError=true)]static extern bool CreateEnvironmentBlock(out IntPtr e,IntPtr t,bool i);[DllImport("userenv.dll")]static extern bool DestroyEnvironmentBlock(IntPtr e);[DllImport("advapi32.dll",SetLastError=true,CharSet=CharSet.Unicode)]static extern bool CreateProcessAsUser(IntPtr t,string app,StringBuilder cmd,IntPtr pa,IntPtr ta,bool inh,uint f,IntPtr env,string cwd,ref SI si,out PI pi);[DllImport("kernel32.dll")]static extern uint WaitForSingleObject(IntPtr h,uint ms);[DllImport("kernel32.dll")]static extern bool GetExitCodeProcess(IntPtr h,out uint c);[DllImport("kernel32.dll")]static extern bool CloseHandle(IntPtr h);public static int Run(uint s,string app,string arg,string cwd){IntPtr a=IntPtr.Zero,t=IntPtr.Zero,e=IntPtr.Zero;PI pi=new PI();try{if(!OpenProcessToken(GetCurrentProcess(),0x10B,out a))throw new Win32Exception(Marshal.GetLastWin32Error());if(!DuplicateTokenEx(a,0x02000000,IntPtr.Zero,2,1,out t))throw new Win32Exception(Marshal.GetLastWin32Error());uint ss=s;if(!SetTokenInformation(t,12,ref ss,4))throw new Win32Exception(Marshal.GetLastWin32Error());if(!CreateEnvironmentBlock(out e,t,false))throw new Win32Exception(Marshal.GetLastWin32Error());SI si=new SI();si.cb=Marshal.SizeOf(typeof(SI));si.c="winsta0\\default";var c=new StringBuilder("\""+app+"\" "+arg);if(!CreateProcessAsUser(t,app,c,IntPtr.Zero,IntPtr.Zero,false,0x400,e,cwd,ref si,out pi))throw new Win32Exception(Marshal.GetLastWin32Error());uint w=WaitForSingleObject(pi.p,300000);if(w!=0)throw new TimeoutException("child wait="+w);uint x;if(!GetExitCodeProcess(pi.p,out x))throw new Win32Exception(Marshal.GetLastWin32Error());return(int)x;}finally{if(pi.t!=IntPtr.Zero)CloseHandle(pi.t);if(pi.p!=IntPtr.Zero)CloseHandle(pi.p);if(e!=IntPtr.Zero)DestroyEnvironmentBlock(e);if(t!=IntPtr.Zero)CloseHandle(t);if(a!=IntPtr.Zero)CloseHandle(a);}}}
'@
  $ps="$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe";$arg='-NoProfile -ExecutionPolicy Bypass -File "'+$child+'" -Exe "'+$exe+'" -Root "'+$root+'" -Log "'+$childLog+'"'
  $code=[L14IV2]::Run($target,$ps,$arg,$root)
  if(Test-Path $childLog){Get-Content $childLog}
  if(Test-Path $diag){
    $nav=@(Get-Content $diag | Select-String '\[NAVDBG\]')
    Write-Host "NAVDBG_LINES=$($nav.Count)"
    $nav | Select-Object -Last 300
  }else{Write-Host 'NAVDBG_LOG_MISSING=1'}
  Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
  if($code){throw "instrumented Session1 child failed $code"}
} finally {
  git checkout -- $main 2>$null
  if(Test-Path $originalExe){Copy-Item $originalExe 'build\Qiewer.exe' -Force;Remove-Item $originalExe -Force}
  if((git hash-object $main).Trim() -ne '41de72f730f9766de12959a3e991c760ffcef399'){throw 'main.cpp restore failed'}
}
