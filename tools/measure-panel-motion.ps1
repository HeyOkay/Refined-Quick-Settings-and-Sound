<# Benchmark the real Control Center on the primary display. A shortcut takes focus.
   Run from Windows PowerShell. No screen data is saved, only per-sample counts.
   Escape or a mouse click cancels the series. Use an otherwise static desktop. #>
param(
  [Parameter(Mandatory=$true)][string]$OutputDirectory,
  [Parameter(Mandatory=$true)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Label,
  [ValidateSet('Quick','Sound','Both')][string]$Panel='Both',
  [ValidateRange(0,100)][int]$Runs=10,
  [ValidateRange(0,3600000)][int]$IdleMs=30000,
  [ValidateRange(0,20)][int]$IdleRuns=1,
  [ValidateRange(200,10000)][int]$PauseMs=1200,
  [switch]$NoWarmup,
  # For dark Quick Settings with a saturated accent, both sliders above 15%
  # and no pointer over them. Also sample the outer columns for the buttons.
  [switch]$SliderMetrics
)
$ErrorActionPreference='Stop'
if(!(Test-Path -LiteralPath $OutputDirectory -PathType Container)){throw 'Missing output directory'}
if(!('MotionProbe' -as [type])){
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.IO;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Threading;
using System.Collections.Generic;
public sealed class MotionProbe: IDisposable {
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr dpi);
  [DllImport("user32.dll")] static extern uint GetDpiForSystem();
  [DllImport("user32.dll")] static extern bool SystemParametersInfo(int a,int b,ref RECT r,int c);
  [DllImport("user32.dll")] static extern void keybd_event(byte vk,byte scan,uint flags,UIntPtr extra);
  [DllImport("user32.dll")] static extern uint MapVirtualKey(uint k,uint type);
  [DllImport("user32.dll")] static extern short GetAsyncKeyState(int k);
  [DllImport("user32.dll")] static extern IntPtr FindWindowEx(IntPtr root,IntPtr after,string cls,string title);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr hwnd,int attr,out int value,int size);
  [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint p);
  [DllImport("winmm.dll")] static extern uint timeEndPeriod(uint p);
  [StructLayout(LayoutKind.Sequential)] struct RECT { public int left,top,right,bottom; }
  IntPtr dpi;
  Bitmap bmp; Graphics graphics;
  int w,h,x,y;
  double scale;
  bool sliderMetrics;
  int[] pixels,prev,baseFrame;
  List<string> frames=new List<string>();
  static string F(double x){return x.ToString("0.0", CultureInfo.InvariantCulture);}
  static void Key(byte k,bool down){keybd_event(k,(byte)MapVirtualKey(k,0),down?0u:2u,UIntPtr.Zero);}
  static bool Pressed(int k){return GetAsyncKeyState(k)<0;}
  public static void Check(){
    if(Pressed(27))throw new OperationCanceledException("Escape interrupted the benchmark");
    if(Pressed(1)||Pressed(2))throw new OperationCanceledException("Mouse click interrupted the benchmark");
  }
  public static void Wait(int delay){
    for(int left=delay;left>0;left-=25){Check();Thread.Sleep(Math.Min(25,left));}
  }
  static IntPtr Panel(){
    IntPtr a=IntPtr.Zero;
    while((a=FindWindowEx(IntPtr.Zero,a,"ControlCenterWindow",null))!=IntPtr.Zero){
      int cloaked;
      if(IsWindowVisible(a) && DwmGetWindowAttribute(a,14,out cloaked,4)==0 && cloaked==0)return a;
    }
    return IntPtr.Zero;
  }
  public MotionProbe(bool sliders){
    dpi=SetThreadDpiAwarenessContext(new IntPtr(-4));
    RECT r=new RECT();
    if(!SystemParametersInfo(0x30,0,ref r,0))throw new Exception("No work area");
    w=Math.Min(324,r.right-r.left);h=Math.Min(930,r.bottom-r.top-15);
    x=r.right-w-44;y=r.bottom-h-14;
    sliderMetrics=sliders;
    if(sliderMetrics){
      scale=GetDpiForSystem()/96.0;
      w=Math.Min(Px(360),r.right-r.left-Px(12));x=r.right-w-Px(12);
    }
    bmp=new Bitmap(w,h,PixelFormat.Format32bppRgb);graphics=Graphics.FromImage(bmp);
    pixels=new int[w*h];prev=new int[w*h];baseFrame=new int[w*h];timeBeginPeriod(1);
  }
  public void Dispose(){graphics.Dispose();bmp.Dispose();timeEndPeriod(1);SetThreadDpiAwarenessContext(dpi);}
  void Grab(){
    graphics.CopyFromScreen(x,y,0,0,bmp.Size);
    BitmapData d=bmp.LockBits(new Rectangle(0,0,w,h),ImageLockMode.ReadOnly,PixelFormat.Format32bppRgb);
    try {Marshal.Copy(d.Scan0,pixels,0,pixels.Length);} finally {bmp.UnlockBits(d);}
  }
  static bool Different(int a,int b,int tolerance){
    return Math.Abs((a&255)-(b&255))>tolerance || Math.Abs(((a>>8)&255)-((b>>8)&255))>tolerance || Math.Abs(((a>>16)&255)-((b>>16)&255))>tolerance;
  }
  int Px(int dip){return (int)Math.Round(dip*scale);}
  static bool Accent(int color){
    int r=(color>>16)&255,g=(color>>8)&255,b=color&255;
    int high=Math.Max(r,Math.Max(g,b));
    return high>120 && high-Math.Min(r,Math.Min(g,b))>48;
  }
  // Detect two thin accent bars in the last two rows. A resting thumb adds
  // accent pixels above the bar. Count the span of the adjacent monochrome
  // glyph to catch a late change from the shell's split button to a single icon.
  string Sliders(){
    string result="";
    int count=0,previousMid=-h;
    int probe=Px(84);
    if(w>Px(310)){
      for(int j=Math.Max(Px(11),h-Px(98));j<h && count<2;j++){
        int color=pixels[j*w+probe];
        if(!Accent(color)||Different(color,pixels[j*w+probe+Px(10)],14))continue;
        int end=j+1;
        while(end<h && !Different(color,pixels[end*w+probe],18))end++;
        if(end==h || end-j>Px(6)||end-j<2){j=end-1;continue;}
        int mid=(j+end-1)/2;
        j=end-1;
        // A fading bar can have two distinct accent bands. Never report
        // those bands as two different sliders or measure a clipped edge.
        if(mid-previousMid<Px(20) || mid+Px(3)>=h)continue;
        int start=probe,stop=probe;
        while(start>Px(42) && !Different(color,pixels[mid*w+start-1],30))start--;
        while(stop<w-Px(42) && !Different(color,pixels[mid*w+stop+1],30))stop++;
        if(start<=Px(42)||start>Px(73)||stop-start<Px(20))continue;
        int above=0;
        // The native fill can end just before the thumb's dark outline.
        // Allow both sides of that outline and a pixel of antialiasing.
        for(int i=stop-Px(15);i<=stop+Px(17);i++){
          int p=pixels[(mid-Px(4))*w+i],q=pixels[(mid-Px(4)+1)*w+i];
          if((Accent(p)&&!Different(color,p,60))||(Accent(q)&&!Different(color,q,60)))above++;
        }
        int lo=w,hi=-1;
        for(int row=mid-Px(9);row<=Math.Min(h-1,mid+Px(9));row++)
          for(int i=w-Px(56);i<w-Px(16);i++){
            int p=pixels[row*w+i];
            if((p&255)>160 && ((p>>8)&255)>160 && ((p>>16)&255)>160){
              lo=Math.Min(lo,i);hi=Math.Max(hi,i);
            }
          }
        result+=","+(h-mid)+","+start+","+stop+","+above+","+Math.Max(0,hi-lo+1);
        previousMid=mid;
        count++;
      }
    }
    while(count++<2)result+=",,,,,";
    return result;
  }
  string Measure(bool opening,bool sound){
    byte[] keys=opening?(sound?new byte[]{0x5B,0x11,0x56}:new byte[]{0x5B,0x41}):new byte[]{27};
    int held=0;double first=-1,last=-1,previous=0,worst=0;int samples=0;int height=0;
    try{
      for(int i=0;i<keys.Length-1;i++){Key(keys[i],true);held++;Thread.Sleep(30);}
      Stopwatch watch=Stopwatch.StartNew();
      Key(keys[keys.Length-1],true);held++;
      while(watch.ElapsedMilliseconds<2500){
        if(held>0&&watch.ElapsedMilliseconds>=(opening?60:25)){while(held>0)Key(keys[--held],false);}
        if(opening||held==0)Check();
        Grab();
        double t=watch.Elapsed.TotalMilliseconds;
        int n=0,active=0,top=h,streak=0;
        for(int row=0;row<h;row+=3){
          int rowChanged=0;
          for(int i=row*w;i<(row+1)*w;i+=4){
            int p=pixels[i];
            if(Different(p,prev[i],6))n++;
            if(Different(p,baseFrame[i],12))rowChanged++;
            prev[i]=p;
          }
          if(rowChanged>=w/16){streak++;if(streak>=3&&top==h)top=row-6;}else streak=0;
          active+=rowChanged;
        }
        height=h-top;
        if(n>=24){
          if(first<0)first=t;
          last=t;
        }
        samples++;
        frames.Add((opening?"open":"close")+","+F(t)+","+n+","+active+","+height+
                   (sliderMetrics ? Sliders() : ""));
        worst=Math.Max(worst,t-previous);previous=t;
        if(first>=0 && t-last>=300 && t>=(opening?850:480))break;
      }
    }finally{while(held>0)Key(keys[--held],false);}
    return F(first)+","+F(last)+","+height+","+samples+","+F(worst);
  }
  public string Run(bool sound,string trace){
    Check();
    if(Panel()!=IntPtr.Zero)throw new Exception("Control Center already open");
    if(Pressed(17)||Pressed(16)||Pressed(18)||Pressed(91)||Pressed(92))throw new OperationCanceledException("Modifier down");
    frames.Clear();frames.Add("phase,timeMs,changed,active,heightPx"+
      (sliderMetrics?",bottom1,left1,right1,above1,glyph1,bottom2,left2,right2,above2,glyph2":""));
    Grab();Thread.Sleep(55);Grab();Array.Copy(pixels,baseFrame,pixels.Length);Array.Copy(pixels,prev,pixels.Length);
    string open=Measure(true,sound);
    IntPtr cc=Panel();uint ccPid,fgPid;
    GetWindowThreadProcessId(cc,out ccPid);GetWindowThreadProcessId(GetForegroundWindow(),out fgPid);
    if(cc==IntPtr.Zero||ccPid!=fgPid){
      File.WriteAllLines(trace,frames);
      throw new Exception("No foreground Control Center after hotkey. Panel PID="+ccPid+" foreground="+fgPid);
    }
    Check();string close=Measure(false,sound);
    File.WriteAllLines(trace,frames);
    if(Panel()!=IntPtr.Zero)throw new Exception("Panel did not close");
    return open+","+close+","+ccPid;
  }
}
'@
}
$panels=if($Panel -eq 'Both'){@('Quick','Sound')}else{@($Panel)}
if($SliderMetrics -and $Panel -ne 'Quick'){throw 'Use -Panel Quick with -SliderMetrics'}
$probe=New-Object MotionProbe -ArgumentList ([bool]$SliderMetrics)
try {
 $file=Join-Path $OutputDirectory ($Label+'.csv')
 if(Test-Path -LiteralPath $file){throw 'Use a new label to preserve previous runs'}
 'panel,kind,run,idleMs,firstMs,settleMs,heightPx,samples,maxSampleMs,closeFirstMs,closeSettleMs,closedHeightPx,closeSamples,closeMaxSampleMs,pid' | Set-Content -LiteralPath $file -Encoding ASCII
 foreach($mode in $panels){
   $start=if($NoWarmup){1}else{0}
   for($i=$start;$i -le $Runs+$IdleRuns;$i++){
     $kind=if(!$i){'cold'}elseif($i -le $IdleRuns){'idle'}else{'warm'}
     $delay=if($kind -eq 'idle'){$IdleMs}else{$PauseMs}
     $idle=[Diagnostics.Stopwatch]::StartNew()
     [MotionProbe]::Wait($delay)
     $elapsed=$idle.ElapsedMilliseconds
     $trace=Join-Path $OutputDirectory ("$Label-$mode-$i.frames.csv")
     $values=$probe.Run($mode -eq 'Sound',$trace)
     $row="$mode,$kind,$i,$elapsed,$values"
     Add-Content -LiteralPath $file -Value $row -Encoding ASCII
     Write-Output $row
   }
 }
} finally {$probe.Dispose()}

