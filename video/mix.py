"""Mix the voice lines, score and a few synthesized accents into video/build/mix.wav, and write captions."""
import subprocess, numpy as np, wave
SR, DUR, B = 48000, 80, "video/build/"
def load(f):
    raw = subprocess.run(["ffmpeg","-v","error","-i",B+f,"-f","f32le","-ac","2","-ar",str(SR),"-"],capture_output=True,check=True).stdout
    return np.frombuffer(raw,np.float32).reshape(-1,2).copy()
N = SR*DUR; vo = np.zeros((N,2)); fx = np.zeros((N,2))
starts = [1.2,7.2,15.3,21.2,36.3,46.8,58.9,70.8]
for i,s in enumerate(starts,1):
    v = load(f"vo{i}.mp3"); rms = np.sqrt(np.mean(v[np.abs(v).max(1)>.02]**2)); v *= .13/rms
    a = int(s*SR); vo[a:a+len(v)] += v[:N-a]
def put(sig,t,g):
    a=int(t*SR); n=min(len(sig),N-a); fx[a:a+n]+=sig[:n,None]*g
rng=np.random.default_rng(7); t=np.arange(int(1.8*SR))/SR
boom=np.sin(2*np.pi*(38*t+30*(1-np.exp(-t*9))/9))*np.exp(-t*2.6)
t=np.arange(int(1.6*SR))/SR; n=rng.standard_normal(len(t)); n=np.convolve(n,np.ones(24)/24,"same"); rise=n*(t/1.6)**3
for at,g in ((8.6,.35),(15.0,.6),(70.4,.35)): put(boom,at,g)
put(rise,13.4,.9)
t=np.arange(int(.03*SR))/SR; click=rng.standard_normal(len(t))*np.exp(-t*260)
for a,n in ((36.25,24),(38.5,52)):
    for k in range(0,n,2): put(click,a+k*.022+rng.uniform(0,.008),.05)
m=load("music.mp3")[:N]; m=np.pad(m,((0,N-len(m)),(0,0))); m*=.1/np.sqrt(np.mean(m**2))
env=np.abs(vo).max(1); w=int(.02*SR); env=env[:N//w*w].reshape(-1,w).max(1); g=np.ones(len(env)); c=1.0
for i in range(len(env)):
    tgt=.34 if env[max(0,i-2):i+14].max()>.02 else .95
    c+=(tgt-c)*(.16 if tgt<c else .035); g[i]=c
duck=np.interp(np.arange(N),np.arange(len(g))*w,g)[:,None]
out=vo+m*duck+fx*.5; f=int(1.0*SR); out[-f:]*=np.linspace(1,0,f)[:,None]; out=np.tanh(out*1.1)
print("peak",abs(out).max(),"music/voice dB",20*np.log10(.1*.34/.13))
with wave.open(B+"mix.wav","wb") as h: h.setnchannels(2);h.setsampwidth(2);h.setframerate(SR);h.writeframes((np.clip(out,-1,1)*32000).astype("<i2").tobytes())
caps=[(1.2,4.4,"This robot has one job that really matters."),(4.8,6.6,"Stop before the line."),(7.2,9.4,"But one of its threads just hit a bug."),(9.6,12.4,"It's spinning. It outranks the controller."),(12.7,14.4,"And nobody is braking."),
(15.3,16.6,"Meet ThreadWarden."),(16.8,20.3,"It stops a runaway thread from taking the whole robot with it."),(21.2,26.8,"It watches the thread's own CPU clock, and catches the runaway in about thirty milliseconds."),(27.1,29.8,"Then it hands the job to the QNX kernel."),(30.2,35.4,"Sporadic scheduling gives that thread a small slice of time, then moves it out of the way."),
(36.3,40.2,"Here it is, running on QNX 8. One command."),(40.5,43.3,"Runaway detected. Contained by the kernel."),(43.6,45.8,"And the robot stops short of the line."),(46.8,48.6,"And you can see all of it."),(48.8,54.9,"Without ThreadWarden: 500 missed deadlines, and a robot almost 8 meters past the line."),(55.2,58.1,"With it: three. And a clean stop."),
(58.9,60.8,"We ran it thirty times."),(60.9,63.7,"We even starved the host machine of CPU."),(64.0,65.7,"Some deadlines slipped."),(65.9,69.9,"But the robot stopped before the line. Every single time."),(70.8,71.8,"ThreadWarden."),(71.9,75.9,"Detect the runaway. Let the kernel contain it. Stop in time.")]
ts=lambda s:f"00:{int(s)//60:02d}:{int(s)%60:02d},{int(round(s%1*1000)):03d}"
open("video/threadwarden-film.srt","w",encoding="utf-8",newline="\n").write("\n".join(f"{i}\n{ts(a)} --> {ts(b)}\n{x}\n" for i,(a,b,x) in enumerate(caps,1)))
