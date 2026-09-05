param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop'
function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try{
  $id=[Security.Principal.WindowsIdentity]::GetCurrent();$session=[int](Get-Process -Id $PID).SessionId
  L "HUD3_IDENTITY=$($id.Name) sid=$($id.User.Value) session=$session"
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
  Add-Type -AssemblyName System.Drawing;$drawing=[System.Drawing.Bitmap].Assembly.Location
  Add-Type -TypeDefinition @"
using System;using System.Drawing;using System.Drawing.Imaging;using System.Runtime.InteropServices;using System.Text;
public struct R14V3{public int Left,Top,Right,Bottom;} public struct P14V3{public int X,Y;}
[StructLayout(LayoutKind.Sequential)]public struct MI14V3{public int dx,dy;public uint data,flags,time;public UIntPtr extra;}[StructLayout(LayoutKind.Sequential)]public struct KI14V3{public ushort vk,scan;public uint flags,time;public UIntPtr extra;}[StructLayout(LayoutKind.Sequential)]public struct HI14V3{public uint msg;public ushort low,high;}[StructLayout(LayoutKind.Explicit)]public struct IU14V3{[FieldOffset(0)]public MI14V3 mi;[FieldOffset(0)]public KI14V3 ki;[FieldOffset(0)]public HI14V3 hi;}[StructLayout(LayoutKind.Sequential)]public struct IN14V3{public uint type;public IU14V3 u;}public struct D14V3{public long Sum;public int Changed;public long SumX,SumY;public int MaxDelta;}
public static class N14V3{
 [DllImport("user32.dll")]static extern bool GetClientRect(IntPtr h,out R14V3 r);[DllImport("user32.dll")]static extern bool ClientToScreen(IntPtr h,ref P14V3 p);[DllImport("user32.dll")]public static extern bool SetForegroundWindow(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr GetForegroundWindow();[DllImport("user32.dll")]public static extern bool ShowWindow(IntPtr h,int c);[DllImport("user32.dll")]public static extern bool BringWindowToTop(IntPtr h);[DllImport("user32.dll")]public static extern IntPtr SetFocus(IntPtr h);[DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr h,IntPtr p);[DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();[DllImport("user32.dll")]static extern bool AttachThreadInput(uint a,uint b,bool c);[DllImport("user32.dll",SetLastError=true)]static extern uint SendInput(uint n,IN14V3[] a,int cb);[DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
 public static bool Foreground(IntPtr h){ShowWindow(h,9);IntPtr fg=GetForegroundWindow();uint cur=GetCurrentThreadId(),ft=fg==IntPtr.Zero?0:GetWindowThreadProcessId(fg,IntPtr.Zero),tt=GetWindowThreadProcessId(h,IntPtr.Zero);bool af=false,at=false;try{if(ft!=0&&ft!=cur)af=AttachThreadInput(cur,ft,true);if(tt!=0&&tt!=cur)at=AttachThreadInput(cur,tt,true);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);}finally{if(at)AttachThreadInput(cur,tt,false);if(af)AttachThreadInput(cur,ft,false);}return GetForegroundWindow()==h;}
 static void Key(ushort vk){IN14V3[] a=new IN14V3[2];a[0].type=1;a[0].u.ki.vk=vk;a[1].type=1;a[1].u.ki.vk=vk;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(IN14V3)));if(n!=2)throw new Exception("SendInput="+n+" err="+Marshal.GetLastWin32Error());} public static void Right(){Key(0x27);} public static void Left(){Key(0x25);} public static string Title(IntPtr h){var s=new StringBuilder(1024);GetWindowText(h,s,s.Capacity);return s.ToString();}
 public static Bitmap Hud(IntPtr h){R14V3 r;if(!GetClientRect(h,out r))throw new Exception("GetClientRect");P14V3 p=new P14V3();if(!ClientToScreen(h,ref p))throw new Exception("ClientToScreen");int w=Math.Max(1,r.Right-r.Left),hh=Math.Max(1,r.Bottom-r.Top);int cw=Math.Min(1000,Math.Max(360,w/2)),ch=Math.Min(520,Math.Max(240,hh/2));int x=p.X+w-cw,y=p.Y+hh-ch;var b=new Bitmap(cw,ch,PixelFormat.Format32bppArgb);using(var g=Graphics.FromImage(b)){g.CopyFromScreen(x,y,0,0,new Size(cw,ch));}return b;}
 public static D14V3 Diff(Bitmap a,Bitmap b){if(a.Width!=b.Width||a.Height!=b.Height)throw new Exception("size");D14V3 d=new D14V3();for(int y=0;y<a.Height;y+=2)for(int x=0;x<a.Width;x+=2){Color c=a.GetPixel(x,y),e=b.GetPixel(x,y);int q=Math.Abs(c.R-e.R)+Math.Abs(c.G-e.G)+Math.Abs(c.B-e.B);d.Sum+=q;if(q>d.MaxDelta)d.MaxDelta=q;if(q>=18){d.Changed++;d.SumX+=x;d.SumY+=y;}}return d;}
}
"@ -ReferencedAssemblies $drawing
  $base=Join-Path $Root 'base.jpg';$b=[Drawing.Bitmap]::new(7200,4800,[Drawing.Imaging.PixelFormat]::Format24bppRgb);$g=[Drawing.Graphics]::FromImage($b);try{$g.Clear([Drawing.Color]::FromArgb(92,92,92));$pen=[Drawing.Pen]::new([Drawing.Color]::FromArgb(112,112,112),72);try{$g.DrawRectangle($pen,800,600,5600,3600)}finally{$pen.Dispose()}}finally{$g.Dispose()};$b.Save($base,[Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose()
  $images=@();for($i=0;$i-lt6;$i++){$p=Join-Path $Root ('motion{0:D2}.jpg'-f$i);Copy-Item $base $p;$images+=$p}
  $proc=$null
  try{
    $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$images[0]+'"') -PassThru
    for($w=0;$w-lt160;$w++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw "Qiewer exit $($proc.ExitCode)"};$proc.Refresh();if($proc.MainWindowHandle-ne[IntPtr]::Zero){break}}
    $h=$proc.MainWindowHandle;if($h-eq[IntPtr]::Zero){throw 'No window'};if(-not[N14V3]::Foreground($h)){throw 'foreground failed'};Start-Sleep -Milliseconds 2200
    $t0=[N14V3]::Title($h);L "HUD3_TITLE0=$t0"
    $changed=$false;$t1=$t0;for($attempt=0;$attempt-lt20;$attempt++){if(-not[N14V3]::Foreground($h)){throw 'foreground lost during readiness'};[N14V3]::Right();Start-Sleep -Milliseconds 250;$t1=[N14V3]::Title($h);if($t1-ne$t0){$changed=$true;break};Start-Sleep -Milliseconds 150}
    L "HUD3_READINESS changed=$changed title1=$t1";if(-not$changed){throw 'directory navigation never became available'}
    [N14V3]::Left();for($n=0;$n-lt30;$n++){Start-Sleep -Milliseconds 80;$tb=[N14V3]::Title($h);if($tb-eq$t0){break}};L "HUD3_RETURN_TITLE=$([N14V3]::Title($h))";Start-Sleep -Milliseconds 850
    $idle=@();$prev=[N14V3]::Hud($h);for($f=0;$f-lt18;$f++){Start-Sleep -Milliseconds 20;$cur=[N14V3]::Hud($h);$idle+=[N14V3]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose();$idleMax=($idle|Measure-Object Changed -Maximum).Maximum;$idleSumMax=($idle|Measure-Object Sum -Maximum).Maximum;L "HUD3_IDLE frames=$($idle.Count) maxChanged=$idleMax maxSum=$idleSumMax"
    if(-not[N14V3]::Foreground($h)){throw 'foreground lost before measured nav'}
    $before=[N14V3]::Title($h);$prev=[N14V3]::Hud($h);[N14V3]::Right();$nav=@();for($f=0;$f-lt44;$f++){Start-Sleep -Milliseconds 10;$cur=[N14V3]::Hud($h);$nav+=[N14V3]::Diff($prev,$cur);$prev.Dispose();$prev=$cur};$prev.Dispose();$after=[N14V3]::Title($h);L "HUD3_MEASURED_TITLE before=$before after=$after";if($after-eq$before){throw 'measured real navigation did not occur'}
    $threshold=[Math]::Max(8,[int]$idleMax+5);$active=@($nav|Where-Object{$_.Changed-ge$threshold});$navMax=($nav|Measure-Object Changed -Maximum).Maximum;$navSumMax=($nav|Measure-Object Sum -Maximum).Maximum;$centers=@($active|Where-Object{$_.Changed-gt0}|ForEach-Object{[double]$_.SumX/$_.Changed});$xr=if($centers.Count){($centers|Measure-Object -Maximum).Maximum-($centers|Measure-Object -Minimum).Minimum}else{0};$series=($nav|ForEach-Object{$_.Changed})-join',';L "HUD3_NAV frames=$($nav.Count) active=$($active.Count) threshold=$threshold maxChanged=$navMax maxSum=$navSumMax centroidXRange=$([Math]::Round($xr,2))";L "HUD3_SERIES=$series";$motion=($active.Count-ge4-and$navMax-gt($idleMax+10)-and$xr-ge3);L "HUD3_MOTION=$motion"
  }finally{if($proc-and-not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};try{if(-not$proc.WaitForExit(2500)){Stop-Process $proc.Id -Force}}catch{}}}
  exit 0
}catch{L('HUD3_ERROR='+($_|Out-String));exit 1}
