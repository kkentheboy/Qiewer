param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop'
function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try{
  $id=[Security.Principal.WindowsIdentity]::GetCurrent();$session=[int](Get-Process -Id $PID).SessionId
  L "HUD2_IDENTITY=$($id.Name) sid=$($id.User.Value) session=$session"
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
public struct R14V2{public int Left,Top,Right,Bottom;} public struct P14V2{public int X,Y;}
[StructLayout(LayoutKind.Sequential)]public struct MI14V2{public int dx,dy;public uint data,flags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)]public struct KI14V2{public ushort vk,scan;public uint flags,time;public UIntPtr extra;}
[StructLayout(LayoutKind.Sequential)]public struct HI14V2{public uint msg;public ushort low,high;}
[StructLayout(LayoutKind.Explicit)]public struct IU14V2{[FieldOffset(0)]public MI14V2 mi;[FieldOffset(0)]public KI14V2 ki;[FieldOffset(0)]public HI14V2 hi;}
[StructLayout(LayoutKind.Sequential)]public struct IN14V2{public uint type;public IU14V2 u;}
public struct D14V2{public long Sum;public int Changed;public long SumX,SumY;public int MaxDelta;}
public static class N14V2{
 [DllImport("user32.dll")]static extern bool GetClientRect(IntPtr h,out R14V2 r);[DllImport("user32.dll")]static extern bool ClientToScreen(IntPtr h,ref P14V2 p);
 [DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr GetForegroundWindow();[DllImport("user32.dll")]public static extern bool ShowWindow(IntPtr h,int c);[DllImport("user32.dll")]public static extern bool BringWindowToTop(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr SetFocus(IntPtr h);[DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr h,IntPtr p);[DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();[DllImport("user32.dll")]static extern bool AttachThreadInput(uint a,uint b,bool c);[DllImport("user32.dll",SetLastError=true)]static extern uint SendInput(uint n,IN14V2[] a,int cb);
 public static bool Foreground(IntPtr h){ShowWindow(h,9);IntPtr fg=GetForegroundWindow();uint cur=GetCurrentThreadId(),ft=fg==IntPtr.Zero?0:GetWindowThreadProcessId(fg,IntPtr.Zero),tt=GetWindowThreadProcessId(h,IntPtr.Zero);bool af=false,at=false;try{if(ft!=0&&ft!=cur)af=AttachThreadInput(cur,ft,true);if(tt!=0&&tt!=cur)at=AttachThreadInput(cur,tt,true);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);}finally{if(at)AttachThreadInput(cur,tt,false);if(af)AttachThreadInput(cur,ft,false);}return GetForegroundWindow()==h;}
 public static void Right(){IN14V2[] a=new IN14V2[2];a[0].type=1;a[0].u.ki.vk=0x27;a[1].type=1;a[1].u.ki.vk=0x27;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(IN14V2)));if(n!=2)throw new Exception("SendInput="+n+" err="+Marshal.GetLastWin32Error());}
 static Bitmap Grab(IntPtr h,int mode){R14V2 r;if(!GetClientRect(h,out r))throw new Exception("GetClientRect");P14V2 p=new P14V2();if(!ClientToScreen(h,ref p))throw new Exception("ClientToScreen");int w=Math.Max(1,r.Right-r.Left),hh=Math.Max(1,r.Bottom-r.Top);int x,y,cw,ch;if(mode==1){cw=Math.Min(1000,Math.Max(360,w/2));ch=Math.Min(520,Math.Max(240,hh/2));x=p.X+w-cw;y=p.Y+hh-ch;}else{cw=Math.Max(24,w/5);ch=Math.Max(24,hh/5);x=p.X+(w-cw)/2;y=p.Y+(hh-ch)/2;}var b=new Bitmap(cw,ch,PixelFormat.Format32bppArgb);using(var g=Graphics.FromImage(b)){g.CopyFromScreen(x,y,0,0,new Size(cw,ch));}return b;}
 public static Bitmap Hud(IntPtr h){return Grab(h,1);} public static double Center(IntPtr h){using(var b=Grab(h,0)){long s=0,n=0;for(int y=0;y<b.Height;y+=4)for(int x=0;x<b.Width;x+=4){Color c=b.GetPixel(x,y);s+=c.R+c.G+c.B;n+=3;}return n==0?0:(double)s/n;}}
 public static D14V2 Diff(Bitmap a,Bitmap b){if(a.Width!=b.Width||a.Height!=b.Height)throw new Exception("size");D14V2 d=new D14V2();for(int y=0;y<a.Height;y+=2)for(int x=0;x<a.Width;x+=2){Color c=a.GetPixel(x,y),e=b.GetPixel(x,y);int q=Math.Abs(c.R-e.R)+Math.Abs(c.G-e.G)+Math.Abs(c.B-e.B);d.Sum+=q;if(q>d.MaxDelta)d.MaxDelta=q;if(q>=18){d.Changed++;d.SumX+=x;d.SumY+=y;}}return d;}
}
"@ -ReferencedAssemblies $drawing
  $images=@();for($i=0;$i-lt6;$i++){$p=Join-Path $Root ('motion{0:D2}.jpg'-f$i);$b=[Drawing.Bitmap]::new(3600,2400,[Drawing.Imaging.PixelFormat]::Format24bppRgb);$g=[Drawing.Graphics]::FromImage($b);try{$g.Clear([Drawing.Color]::FromArgb(92,92,92));$v=40+$i*35;$br=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb($v,$v,$v));try{$g.FillRectangle($br,1150,700,1300,1000)}finally{$br.Dispose()}}finally{$g.Dispose()};$b.Save($p,[Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose();$images+=$p}
  $proc=$null
  try{
    $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$images[0]+'"') -PassThru
    for($w=0;$w-lt140;$w++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw "Qiewer exit $($proc.ExitCode)"};$proc.Refresh();if($proc.MainWindowHandle-ne[IntPtr]::Zero){break}}
    $h=$proc.MainWindowHandle;if($h-eq[IntPtr]::Zero){throw 'No window'};if(-not[N14V2]::Foreground($h)){throw 'foreground failed'};L "HUD2_FOREGROUND=$([N14V2]::GetForegroundWindow()-eq$h)";Start-Sleep -Milliseconds 2200
    $c0=[N14V2]::Center($h);L ("HUD2_CENTER0={0:N2}"-f$c0)
    $idle=@();$prev=[N14V2]::Hud($h);for($f=0;$f-lt18;$f++){Start-Sleep -Milliseconds 20;$cur=[N14V2]::Hud($h);$idle+=[N14V2]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose();$idleMax=($idle|Measure-Object Changed -Maximum).Maximum;$idleSumMax=($idle|Measure-Object Sum -Maximum).Maximum;$idleActive=@($idle|Where-Object{$_.Changed-ge8});L "HUD2_IDLE frames=$($idle.Count) active=$($idleActive.Count) maxChanged=$idleMax maxSum=$idleSumMax"
    if(-not[N14V2]::Foreground($h)){throw 'lost foreground before nav'}
    $prev=[N14V2]::Hud($h);[N14V2]::Right();$nav=@();for($f=0;$f-lt40;$f++){Start-Sleep -Milliseconds 10;$cur=[N14V2]::Hud($h);$nav+=[N14V2]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose()
    $c1=$c0;for($n=0;$n-lt20;$n++){Start-Sleep -Milliseconds 40;$c1=[N14V2]::Center($h);if([Math]::Abs($c1-$c0)-ge6){break}};L ("HUD2_NAV_PROBE center0={0:N2} center1={1:N2} delta={2:N2}"-f$c0,$c1,[Math]::Abs($c1-$c0));if([Math]::Abs($c1-$c0)-lt6){throw 'real navigation not observed'}
    $threshold=[Math]::Max(8,[int]$idleMax+5);$active=@($nav|Where-Object{$_.Changed-ge$threshold});$navMax=($nav|Measure-Object Changed -Maximum).Maximum;$navSumMax=($nav|Measure-Object Sum -Maximum).Maximum;$centers=@($active|Where-Object{$_.Changed-gt0}|ForEach-Object{[double]$_.SumX/$_.Changed});$xr=if($centers.Count){($centers|Measure-Object -Maximum).Maximum-($centers|Measure-Object -Minimum).Minimum}else{0};$series=($nav|ForEach-Object{$_.Changed})-join','
    L "HUD2_NAV frames=$($nav.Count) active=$($active.Count) threshold=$threshold maxChanged=$navMax maxSum=$navSumMax centroidXRange=$([Math]::Round($xr,2))";L "HUD2_SERIES=$series";$motion=($active.Count-ge4-and$navMax-gt($idleMax+10)-and$xr-ge3);L "HUD2_MOTION=$motion"
  }finally{if($proc-and-not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};try{if(-not$proc.WaitForExit(2500)){Stop-Process $proc.Id -Force}}catch{}}}
  exit 0
}catch{L('HUD2_ERROR='+($_|Out-String));exit 1}
