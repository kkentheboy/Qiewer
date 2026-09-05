param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop'
function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try {
  $identity=[Security.Principal.WindowsIdentity]::GetCurrent()
  $session=[int](Get-Process -Id $PID).SessionId
  L "DIAG_IDENTITY=$($identity.Name) sid=$($identity.User.Value) session=$session"
  if($session -le 0 -or $identity.User.Value -ne 'S-1-5-18'){throw 'isolated SYSTEM Session1 required'}
  if(@(Get-Process Qiewer -ErrorAction SilentlyContinue|Where-Object{[int]$_.SessionId -eq $session}).Count){throw 'Existing Qiewer in interactive session'}

  $profile=Join-Path $Root 'profile';New-Item -ItemType Directory -Force -Path $profile|Out-Null
  @"
[Viewing]
UiAnimations=1
AutoFit=1
StartMaximized=1
ToolbarShowOnStartup=0
"@|Set-Content (Join-Path $profile 'settings.ini') -Encoding Unicode
  $env:QIEWER_CONTROLLED_GUI_TEST_ROOT=$profile
  L "DIAG_SETTINGS=$profile UiAnimations=1"

  Add-Type -AssemblyName System.Drawing
  $drawing=[System.Drawing.Bitmap].Assembly.Location
  Add-Type -TypeDefinition @"
using System;using System.Collections.Generic;using System.Drawing;using System.Drawing.Drawing2D;using System.Drawing.Imaging;using System.Runtime.InteropServices;
public struct R14D{public int Left,Top,Right,Bottom;} public struct P14D{public int X,Y;} public struct M14D{public int Count;public long SumX,SumY,Moment;public int MinX,MaxX,MinY,MaxY;}
[StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT14D{public int dx,dy;public uint mouseData,dwFlags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT14D{public ushort vk,scan;public uint flags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)] public struct HARDWAREINPUT14D{public uint msg;public ushort low,high;}
[StructLayout(LayoutKind.Explicit)] public struct INPUTUNION14D{[FieldOffset(0)]public MOUSEINPUT14D mi;[FieldOffset(0)]public KEYBDINPUT14D ki;[FieldOffset(0)]public HARDWAREINPUT14D hi;}
[StructLayout(LayoutKind.Sequential)] public struct INPUT14D{public uint type;public INPUTUNION14D u;}
public static class N14D{
 [DllImport("user32.dll")]public static extern bool GetClientRect(IntPtr h,out R14D r);
 [DllImport("user32.dll")]public static extern bool ClientToScreen(IntPtr h,ref P14D p);
 [DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")]public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")]public static extern bool ShowWindow(IntPtr h,int c);
 [DllImport("user32.dll")]public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")]public static extern IntPtr SetFocus(IntPtr h);
 [DllImport("user32.dll")]public static extern uint GetWindowThreadProcessId(IntPtr h,IntPtr pid);
 [DllImport("kernel32.dll")]public static extern uint GetCurrentThreadId();
 [DllImport("user32.dll")]public static extern bool AttachThreadInput(uint a,uint b,bool attach);
 [DllImport("user32.dll",SetLastError=true)]public static extern uint SendInput(uint n,INPUT14D[] input,int cb);
 [DllImport("user32.dll",SetLastError=true)]public static extern bool PostMessage(IntPtr h,uint msg,UIntPtr wp,IntPtr lp);
 static HashSet<int> baseline=new HashSet<int>();static int baseW,baseH;
 static bool Orange(int r,int g,int b){return r>=220&&g>=58&&g<=135&&b<=70&&(r-g)>=95&&(g-b)>=25;}
 public static bool ForceForeground(IntPtr h){ShowWindow(h,9);IntPtr fg=GetForegroundWindow();uint cur=GetCurrentThreadId();uint ft=fg==IntPtr.Zero?0:GetWindowThreadProcessId(fg,IntPtr.Zero);uint tt=GetWindowThreadProcessId(h,IntPtr.Zero);bool af=false,at=false;try{if(ft!=0&&ft!=cur)af=AttachThreadInput(cur,ft,true);if(tt!=0&&tt!=cur)at=AttachThreadInput(cur,tt,true);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);}finally{if(at)AttachThreadInput(cur,tt,false);if(af)AttachThreadInput(cur,ft,false);}return GetForegroundWindow()==h;}
 public static void Right(){INPUT14D[] a=new INPUT14D[2];a[0].type=1;a[0].u.ki.vk=0x27;a[1].type=1;a[1].u.ki.vk=0x27;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(INPUT14D)));if(n!=2)throw new Exception("SendInput sent "+n+" err="+Marshal.GetLastWin32Error());}
 public static void Timer111(IntPtr h){if(!PostMessage(h,0x0113,(UIntPtr)111,IntPtr.Zero))throw new Exception("PostMessage WM_TIMER err="+Marshal.GetLastWin32Error());}
 static Bitmap Cap(IntPtr h,out int sw,out int sh){R14D r;if(!GetClientRect(h,out r))throw new Exception("GetClientRect");P14D p=new P14D();if(!ClientToScreen(h,ref p))throw new Exception("ClientToScreen");int w=Math.Max(1,r.Right-r.Left),hh=Math.Max(1,r.Bottom-r.Top);sw=Math.Min(1200,w);sh=Math.Max(1,(int)Math.Round((double)hh*sw/w));var src=new Bitmap(w,hh,PixelFormat.Format32bppArgb);using(var g=Graphics.FromImage(src)){g.CopyFromScreen(p.X,p.Y,0,0,new Size(w,hh));}var small=new Bitmap(sw,sh,PixelFormat.Format32bppArgb);using(var sg=Graphics.FromImage(small)){sg.InterpolationMode=InterpolationMode.NearestNeighbor;sg.PixelOffsetMode=PixelOffsetMode.Half;sg.DrawImage(src,new Rectangle(0,0,sw,sh));}src.Dispose();return small;}
 public static double CenterLuma(IntPtr h){int sw,sh;using(var b=Cap(h,out sw,out sh)){int x0=sw*2/5,x1=sw*3/5,y0=sh*2/5,y1=sh*3/5;long sum=0,n=0;for(int y=y0;y<y1;y+=4)for(int x=x0;x<x1;x+=4){Color c=b.GetPixel(x,y);sum+=c.R+c.G+c.B;n+=3;}return n==0?0:(double)sum/n;}}
 static void HudBounds(int sw,int sh,out int x0,out int y0){x0=Math.Max(0,(int)Math.Floor(sw*0.58));y0=Math.Max(0,(int)Math.Floor(sh*0.58));}
 public static int Baseline(IntPtr h){int sw,sh;using(var b=Cap(h,out sw,out sh)){baseline.Clear();baseW=sw;baseH=sh;int x0,y0;HudBounds(sw,sh,out x0,out y0);for(int y=y0;y<sh;y++){for(int x=x0;x<sw;x++){Color c=b.GetPixel(x,y);if(Orange(c.R,c.G,c.B))baseline.Add(y*sw+x);}}return baseline.Count;}}
 public static M14D Delta(IntPtr h){int sw,sh;using(var b=Cap(h,out sw,out sh)){if(sw!=baseW||sh!=baseH)throw new Exception("client geometry changed");int x0,y0;HudBounds(sw,sh,out x0,out y0);M14D m=new M14D();m.MinX=sw;m.MinY=sh;m.MaxX=-1;m.MaxY=-1;for(int y=y0;y<sh;y++){for(int x=x0;x<sw;x++){Color c=b.GetPixel(x,y);if(Orange(c.R,c.G,c.B)&&!baseline.Contains(y*sw+x)){m.Count++;m.SumX+=x;m.SumY+=y;m.Moment+=(long)x*x+(long)y*y;if(x<m.MinX)m.MinX=x;if(x>m.MaxX)m.MaxX=x;if(y<m.MinY)m.MinY=y;if(y>m.MaxY)m.MaxY=y;}}}return m;}}
}
"@ -ReferencedAssemblies $drawing

  $images=@()
  for($i=0;$i -lt 10;$i++){
    $p=Join-Path $Root ('f{0:D2}.jpg'-f$i)
    $b=[System.Drawing.Bitmap]::new(7200,4800,[System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g=[System.Drawing.Graphics]::FromImage($b)
    try{$v=35+$i*20;$g.Clear([System.Drawing.Color]::FromArgb($v,$v,$v));$pen=[System.Drawing.Pen]::new([System.Drawing.Color]::FromArgb([Math]::Min(250,$v+30),[Math]::Min(250,$v+30),[Math]::Min(250,$v+30)),64);try{$g.DrawLine($pen,0,2400,7200,2400)}finally{$pen.Dispose()}}finally{$g.Dispose()}
    $b.Save($p,[System.Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose();$images+=$p
  }

  $proc=$null
  try{
    $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$images[0]+'"') -PassThru
    for($w=0;$w -lt 150;$w++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw "Qiewer exited $($proc.ExitCode)"};$proc.Refresh();if($proc.MainWindowHandle -ne [IntPtr]::Zero){break}}
    $hwnd=$proc.MainWindowHandle;if($hwnd -eq [IntPtr]::Zero){throw 'No Qiewer window'}
    if(-not[N14D]::ForceForeground($hwnd)){throw 'foreground failed'}
    L "DIAG_FOREGROUND=$([N14D]::GetForegroundWindow() -eq $hwnd)"
    Start-Sleep -Milliseconds 2200
    $l0=[N14D]::CenterLuma($hwnd);[N14D]::Right();$l1=$l0
    for($n=0;$n -lt 24;$n++){Start-Sleep -Milliseconds 50;$l1=[N14D]::CenterLuma($hwnd);if([Math]::Abs($l1-$l0)-ge 8){break}}
    L ("DIAG_NAV_PROBE luma0={0:N2} luma1={1:N2} delta={2:N2}"-f$l0,$l1,[Math]::Abs($l1-$l0));if([Math]::Abs($l1-$l0)-lt 8){throw 'navigation did not change image'}

    Start-Sleep -Milliseconds 850
    $base=[N14D]::Baseline($hwnd);L "DIAG_NATIVE_BASELINE=$base"
    for($k=0;$k -lt 5;$k++){[N14D]::Right();Start-Sleep -Milliseconds 42}
    $nm=@();for($f=0;$f -lt 24;$f++){Start-Sleep -Milliseconds 20;$nm+=[N14D]::Delta($hwnd)}
    $na=@($nm|Where-Object{$_.Count-ge 3});$ns=@($na|ForEach-Object{"$($_.Count):$($_.SumX):$($_.Moment)"}|Select-Object -Unique);$nc=@($na|ForEach-Object{[double]$_.SumX/[double]$_.Count});$nr=if($nc.Count){($nc|Measure-Object -Maximum).Maximum-($nc|Measure-Object -Minimum).Minimum}else{0}
    L ("DIAG_NATIVE active={0} unique={1} xRange={2:N2}"-f$na.Count,$ns.Count,$nr)

    Start-Sleep -Milliseconds 900
    $base=[N14D]::Baseline($hwnd);L "DIAG_MANUAL_BASELINE=$base"
    if([N14D]::GetForegroundWindow()-ne$hwnd -and -not[N14D]::ForceForeground($hwnd)){throw 'foreground lost'}
    [N14D]::Right()
    $mm=@();for($f=0;$f -lt 24;$f++){[N14D]::Timer111($hwnd);Start-Sleep -Milliseconds 20;$mm+=[N14D]::Delta($hwnd)}
    $ma=@($mm|Where-Object{$_.Count-ge 3});$ms=@($ma|ForEach-Object{"$($_.Count):$($_.SumX):$($_.Moment)"}|Select-Object -Unique);$mc=@($ma|ForEach-Object{[double]$_.SumX/[double]$_.Count});$mr=if($mc.Count){($mc|Measure-Object -Maximum).Maximum-($mc|Measure-Object -Minimum).Minimum}else{0}
    L ("DIAG_MANUAL_TIMER active={0} unique={1} xRange={2:N2}"-f$ma.Count,$ms.Count,$mr)
    $nativePass=($na.Count-ge3 -and $ns.Count-ge3 -and $nr-ge2);$manualPass=($ma.Count-ge3 -and $ms.Count-ge3 -and $mr-ge2)
    L "DIAG_RESULT nativePass=$nativePass manualPass=$manualPass"
    if($nativePass){L 'DIAG_NATIVE_UNEXPECTED_PASS=1'}
    if($manualPass -and -not$nativePass){L 'DIAG_ROOT=scheduler_or_native_tick_delivery'}elseif(-not$manualPass){L 'DIAG_ROOT=not_scheduler; inspect capture/paint/state timing'}else{L 'DIAG_ROOT=native_now_passes'}
  }finally{if($proc-and-not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};try{if(-not$proc.WaitForExit(2500)){Stop-Process $proc.Id -Force}}catch{}}}
  exit 0
}catch{L('DIAG_ERROR='+($_|Out-String));exit 1}
