param([string]$Exe,[string]$Root,[string]$Log)
$ErrorActionPreference='Stop'
function L([string]$s){Add-Content $Log $s -Encoding UTF8}
try {
  $id=[Security.Principal.WindowsIdentity]::GetCurrent()
  $session=[int](Get-Process -Id $PID).SessionId
  L "DIAG_IDENTITY=$($id.Name) sid=$($id.User.Value) session=$session"
  if($id.User.Value -ne 'S-1-5-18' -or $session -le 0){throw 'Not isolated interactive SYSTEM'}
  if(@(Get-Process Qiewer -ErrorAction SilentlyContinue|Where-Object{[int]$_.SessionId -eq $session}).Count){throw 'Existing Qiewer in target session'}

  $profile=Join-Path $Root 'profile'
  New-Item -ItemType Directory -Force -Path $profile|Out-Null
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
  Add-Type -ReferencedAssemblies $drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public struct R14D { public int Left,Top,Right,Bottom; }
public struct P14D { public int X,Y; }
[StructLayout(LayoutKind.Sequential)] public struct K14D { public ushort vk,scan; public uint flags,time; public UIntPtr extra; }
[StructLayout(LayoutKind.Explicit)] public struct U14D { [FieldOffset(0)] public K14D ki; }
[StructLayout(LayoutKind.Sequential)] public struct I14D { public uint type; public U14D u; }
public struct O14D { public int Count,MinX,MaxX; public long SumX; }
public static class N14D {
 [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h,out R14D r);
 [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h,ref P14D p);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h,int c);
 [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr SetFocus(IntPtr h);
 [DllImport("user32.dll",SetLastError=true)] public static extern uint SendInput(uint n,I14D[] a,int cb);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,UIntPtr w,IntPtr l);
 public static bool Focus(IntPtr h){ShowWindow(h,9);BringWindowToTop(h);SetForegroundWindow(h);SetFocus(h);return GetForegroundWindow()==h;}
 public static void Right(){var a=new I14D[2];a[0].type=1;a[0].u.ki.vk=0x27;a[1].type=1;a[1].u.ki.vk=0x27;a[1].u.ki.flags=2;uint n=SendInput(2,a,Marshal.SizeOf(typeof(I14D)));if(n!=2)throw new Exception("SendInput="+n);}
 static bool Orange(int r,int g,int b){return r>=220&&g>=58&&g<=135&&b<=70&&(r-g)>=95&&(g-b)>=25;}
 public static O14D OrangeMetrics(IntPtr h){
  R14D r;if(!GetClientRect(h,out r))throw new Exception("GetClientRect");P14D p=new P14D();if(!ClientToScreen(h,ref p))throw new Exception("ClientToScreen");
  int w=Math.Max(1,r.Right-r.Left),hh=Math.Max(1,r.Bottom-r.Top),sw=Math.Min(900,w),sh=Math.Max(1,(int)Math.Round((double)hh*sw/w));
  using(var src=new Bitmap(w,hh,PixelFormat.Format32bppArgb)){
   using(var g=Graphics.FromImage(src))g.CopyFromScreen(p.X,p.Y,0,0,new Size(w,hh));
   using(var b=new Bitmap(sw,sh,PixelFormat.Format32bppArgb)){
    using(var g=Graphics.FromImage(b)){g.InterpolationMode=InterpolationMode.NearestNeighbor;g.DrawImage(src,new Rectangle(0,0,sw,sh));}
    O14D m=new O14D();m.MinX=sw;m.MaxX=-1;
    var d=b.LockBits(new Rectangle(0,0,sw,sh),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
    try{int n=Math.Abs(d.Stride)*sh;byte[]v=new byte[n];Marshal.Copy(d.Scan0,v,0,n);for(int y=0;y<sh;y+=2){int row=y*d.Stride;for(int x=0;x<sw;x+=2){int j=row+x*4;if(Orange(v[j+2],v[j+1],v[j])){m.Count++;m.SumX+=x;if(x<m.MinX)m.MinX=x;if(x>m.MaxX)m.MaxX=x;}}}}finally{b.UnlockBits(d);}return m;
   }
  }
 }
}
'@

  for($i=0;$i -lt 8;$i++){
    $p=Join-Path $Root ('f{0:D2}.jpg'-f$i)
    $b=[System.Drawing.Bitmap]::new(7200,4800,[System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g=[System.Drawing.Graphics]::FromImage($b)
    try{$v=45+$i*24;$g.Clear([System.Drawing.Color]::FromArgb($v,$v,$v))}finally{$g.Dispose()}
    $b.Save($p,[System.Drawing.Imaging.ImageFormat]::Jpeg);$b.Dispose()
  }

  $first=Join-Path $Root 'f00.jpg'
  $proc=Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList ('"'+$first+'"') -PassThru
  try {
    for($i=0;$i -lt 120;$i++){Start-Sleep -Milliseconds 100;if($proc.HasExited){throw 'Qiewer exited'};$proc.Refresh();if($proc.MainWindowHandle -ne [IntPtr]::Zero){break}}
    $h=$proc.MainWindowHandle
    if($h -eq [IntPtr]::Zero){throw 'No Qiewer window'}
    if(-not[N14D]::Focus($h)){throw 'Qiewer not foreground'}
    Start-Sleep -Milliseconds 2200
    $idle=[N14D]::OrangeMetrics($h)
    L "DIAG_IDLE_ORANGE=$($idle.Count)"
    [N14D]::Right()
    $frames=@()
    for($f=0;$f -lt 24;$f++){
      $null=[N14D]::PostMessage($h,0x0113,[UIntPtr]111,[IntPtr]::Zero)
      Start-Sleep -Milliseconds 25
      $frames+=[N14D]::OrangeMetrics($h)
    }
    $active=@($frames|Where-Object{$_.Count -ge 3})
    $centers=@($active|ForEach-Object{[double]$_.SumX/[double]$_.Count})
    $range=if($centers.Count){($centers|Measure-Object -Maximum).Maximum-($centers|Measure-Object -Minimum).Minimum}else{0.0}
    $unique=@($active|ForEach-Object{"$($_.Count):$($_.SumX):$($_.MinX):$($_.MaxX)"}|Select-Object -Unique)
    L ("DIAG_MANUAL_TIMER active={0} unique={1} xRange={2:N2}" -f $active.Count,$unique.Count,$range)
    if($active.Count -ge 3 -and $unique.Count -ge 3 -and $range -ge 2.0){L 'DIAG_SPLIT=TICKER_OR_SCHEDULER'}else{L 'DIAG_SPLIT=STATE_OR_REPAINT'}
  } finally {
    if($proc -and -not$proc.HasExited){try{$null=$proc.CloseMainWindow()}catch{};Start-Sleep -Milliseconds 300;try{if(-not$proc.HasExited){Stop-Process $proc.Id -Force}}catch{}}
  }
  exit 0
} catch {L ('DIAG_ERROR='+($_|Out-String));exit 1}
