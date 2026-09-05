param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop'
function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try{
  $id=[Security.Principal.WindowsIdentity]::GetCurrent();$session=[int](Get-Process -Id $PID).SessionId
  L "HUDDIAG_IDENTITY=$($id.Name) sid=$($id.User.Value) session=$session"
  if($session -le 0 -or $id.User.Value -ne 'S-1-5-18'){throw 'SYSTEM Session1 required'}
  if(@(Get-Process Qiewer -ErrorAction SilentlyContinue|Where-Object{[int]$_.SessionId -eq $session}).Count){throw 'Existing Qiewer in target session'}
  $profile=Join-Path $Root 'profile';New-Item -ItemType Directory -Force $profile|Out-Null
  @"
[Viewing]
UiAnimations=1
AutoFit=1
StartMaximized=1
ToolbarShowOnStartup=0
"@|Set-Content (Join-Path $profile 'settings.ini') -Encoding Unicode
  $env:QIEWER_CONTROLLED_GUI_TEST_ROOT=$profile

  Add-Type -AssemblyName System.Drawing
  $drawing=[System.Drawing.Bitmap].Assembly.Location
  Add-Type -TypeDefinition @"
using System;using System.Drawing;using System.Drawing.Imaging;using System.Runtime.InteropServices;
public struct R14H{public int Left,Top,Right,Bottom;} public struct P14H{public int X,Y;}
[StructLayout(LayoutKind.Sequential)]public struct MI14H{public int dx,dy;public uint data,flags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)]public struct KI14H{public ushort vk,scan;public uint flags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)]public struct HI14H{public uint msg;public ushort low,high;}
[StructLayout(LayoutKind.Explicit)]public struct IU14H{[FieldOffset(0)]public MI14H mi;[FieldOffset(0)]public KI14H ki;[FieldOffset(0)]public HI14H hi;}
[StructLayout(LayoutKind.Sequential)]public struct IN14H{public uint type;public IU14H u;}
public struct D14H{public long Sum;public int Changed;public long SumX;public long SumY;public int MaxDelta;}
public static class N14H{
 [DllImport("user32.dll")]static extern bool GetClientRect(IntPtr h,out R14H r);
 [DllImport("user32.dll")]static extern bool ClientToScreen(IntPtr h,ref P14H p);
 [DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")]public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")]public static extern bool ShowWindow(IntPtr h,int c);
 [DllImport("user32.dll")]public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")]public static extern IntPtr SetFocus(IntPtr h);
 [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr h,IntPtr p);
 [DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();
 [DllImport("user32.dll")]static extern bool AttachThreadInput(uint a,uint b,bool c);
 [DllImport("user32.dll",SetLastError=true)]static extern uint SendInput(uint n,IN14H[] a,int cb);
 public static bool Foreground(IntPtr h){ShowWindow(h,9);IntPtr fg=GetForegroundWindow();uint cur=GetCurrentThreadId(),ft=fg==IntPtr.Zero?0:GetWindowThreadProcessId(fg,IntPtr.Zero),tt=GetWindowThreadProcessId(h,IntPtr.Zero);bool af=false,at=false;try{if(ft!=0&&ft!=cur)af=AttachThreadInput(cur,ft,true);if(tt!=0&&tt!=cur)at=AttachThreadInput(cur,tt,true);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);}finally{if(at)AttachThreadInput(cur,tt,false);if(af)AttachThreadInput(cur,ft,false);}return GetForegroundWindow()==h;}
 public static void Right(){IN14H[] a=new IN14H[2];a[0].type=1;a[0].u.ki.vk=0x27;a[1].type=1;a[1].u.ki.vk=0x27;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(IN14H)));if(n!=2)throw new Exception("SendInput="+n+" err="+Marshal.GetLastWin32Error());}
 public static Bitmap Hud(IntPtr h){R14H r;if(!GetClientRect(h,out r))throw new Exception("GetClientRect");P14H p=new P14H();if(!ClientToScreen(h,ref p))throw new Exception("ClientToScreen");int w=Math.Max(1,r.Right-r.Left),hh=Math.Max(1,r.Bottom-r.Top);int cw=Math.Min(1000,Math.Max(300,w/2)),ch=Math.Min(520,Math.Max(220,hh/2));int x=p.X+w-cw,y=p.Y+hh-ch;var b=new Bitmap(cw,ch,PixelFormat.Format32bppArgb);using(var g=Graphics.FromImage(b)){g.CopyFromScreen(x,y,0,0,new Size(cw,ch));}return b;}
 public static int Marker(IntPtr h){R14H r;if(!GetClientRect(h,out r))return -1;P14H p=new P14H();ClientToScreen(h,ref p);int w=r.Right-r.Left,hh=r.Bottom-r.Top;int x=p.X+Math.Max(8,w/10),y=p.Y+Math.Max(8,hh/10);using(var b=new Bitmap(1,1)){using(var g=Graphics.FromImage(b)){g.CopyFromScreen(x,y,0,0,new Size(1,1));}Color c=b.GetPixel(0,0);return (c.R+c.G+c.B)/3;}}
 public static D14H Diff(Bitmap a,Bitmap b){if(a.Width!=b.Width||a.Height!=b.Height)throw new Exception("size");var d=new D14H();for(int y=0;y<a.Height;y+=2)for(int x=0;x<a.Width;x+=2){Color c=a.GetPixel(x,y),e=b.GetPixel(x,y);int q=Math.Abs(c.R-e.R)+Math.Abs(c.G-e.G)+Math.Abs(c.B-e.B);d.Sum+=q;if(q>d.MaxDelta)d.MaxDelta=q;if(q>=18){d.Changed++;d.SumX+=x;d.SumY+=y;}}return d;}
}
"@ -ReferencedAssemblies $drawing

  $images=@();for($i=0;$i -lt 6;$i++){
    $p=Join-Path $Root ('motion{0:D2}.jpg'-f$i);$b=[Drawing.Bitmap]::new(3600,2400,[Drawing.Imaging.PixelFormat]::Format24bppRgb);$g=[Drawing.Graphics]::FromImage($b)
    try{$g.Clear([Drawing.Color]::FromArgb(92,92,92));$v=45+$i*30;$br=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb($v,$v,$v));try{$g.FillRectangle($br,0,0,1200,900)}finally{$br.Dispose()}}finally{$g.Dispose()};$b.Save($p,[Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose();$images+=$p
  }
  $proc=$null
  try{
    $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$images[0]+'"') -PassThru
    for($w=0;$w-lt140;$w++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw "Qiewer exit $($proc.ExitCode)"};$proc.Refresh();if($proc.MainWindowHandle-ne[IntPtr]::Zero){break}}
    $h=$proc.MainWindowHandle;if($h-eq[IntPtr]::Zero){throw 'No window'};if(-not[N14H]::Foreground($h)){throw 'foreground failed'};L "HUDDIAG_FOREGROUND=$([N14H]::GetForegroundWindow()-eq$h)";Start-Sleep -Milliseconds 2200
    $m0=[N14H]::Marker($h);[N14H]::Right();$m1=$m0;for($n=0;$n-lt30;$n++){Start-Sleep -Milliseconds 40;$m1=[N14H]::Marker($h);if([Math]::Abs($m1-$m0)-ge10){break}};L "HUDDIAG_NAV_PROBE marker0=$m0 marker1=$m1 delta=$([Math]::Abs($m1-$m0))";if([Math]::Abs($m1-$m0)-lt10){throw 'navigation probe failed'}
    Start-Sleep -Milliseconds 800
    $idle=@();$prev=[N14H]::Hud($h);for($f=0;$f-lt18;$f++){Start-Sleep -Milliseconds 20;$cur=[N14H]::Hud($h);$idle+=[N14H]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose()
    $idleActive=@($idle|Where-Object{$_.Changed-ge8});$idleMax=($idle|Measure-Object Changed -Maximum).Maximum;$idleSumMax=($idle|Measure-Object Sum -Maximum).Maximum
    L "HUDDIAG_IDLE frames=$($idle.Count) active=$($idleActive.Count) maxChanged=$idleMax maxSum=$idleSumMax"
    if(-not[N14H]::Foreground($h)){throw 'lost foreground'}
    $prev=[N14H]::Hud($h);[N14H]::Right();$nav=@();for($f=0;$f-lt34;$f++){Start-Sleep -Milliseconds 12;$cur=[N14H]::Hud($h);$nav+=[N14H]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose()
    $navActive=@($nav|Where-Object{$_.Changed-ge([Math]::Max(8,$idleMax+5))});$navMax=($nav|Measure-Object Changed -Maximum).Maximum;$navSumMax=($nav|Measure-Object Sum -Maximum).Maximum;$centers=@($navActive|Where-Object{$_.Changed-gt0}|ForEach-Object{[double]$_.SumX/$_.Changed});$xr=if($centers.Count){($centers|Measure-Object -Maximum).Maximum-($centers|Measure-Object -Minimum).Minimum}else{0}
    $series=($nav|ForEach-Object{$_.Changed}) -join ','
    L "HUDDIAG_NAV frames=$($nav.Count) active=$($navActive.Count) maxChanged=$navMax maxSum=$navSumMax centroidXRange=$([Math]::Round($xr,2))"
    L "HUDDIAG_CHANGED_SERIES=$series"
    $motion=($navActive.Count-ge4 -and $navMax-gt($idleMax+10) -and $xr-ge3)
    L "HUDDIAG_MOTION=$motion"
  }finally{if($proc-and-not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};try{if(-not$proc.WaitForExit(2500)){Stop-Process $proc.Id -Force}}catch{}}}
  exit 0
}catch{L('HUDDIAG_ERROR='+($_|Out-String));exit 1}
