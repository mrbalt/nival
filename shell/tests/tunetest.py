import importlib.machinery, importlib.util, json, os, random, threading
l=importlib.machinery.SourceFileLoader("t",os.path.expanduser("~/.local/bin/nival-boost-tune")); import sys; sys.dont_write_bytecode=True
t=importlib.util.module_from_spec(importlib.util.spec_from_loader("t",l)); l.exec_module(t)
K=lambda g,lab,lo,hi,st,u="": dict(group=g,label=lab,min=lo,max=hi,stock=st,value=st,unit=u,names=None)
class PC:
    def __init__(s,knobs,cpu=lambda v:100,gpu=lambda v:60,noise=.004,hot=None): s.k=knobs;s.c=cpu;s.g=gpu;s.n=noise;s.hot=hot;s.v={};s.msg="";s.stop=threading.Event();s.log=[];s.calls=0;s.warm=0
    def val(s): return {k:s.v.get(k,x["stock"]) for k,x in s.k.items()}
    def run(s,*a):
        if a[0]=="preset": s.v={};s.msg=""
        elif a[0]=="set":
            k=s.k.get(a[1]); 
            if not k or not k["min"]<=int(a[2])<=k["max"]: return 1,"","bad value %s %s"%a[1:]
            s.v[a[1]]=int(a[2])
            if s.hot and s.hot(s.val()): s.v={};s.msg="the NVIDIA card reached 87 C"
        elif a[0]=="status": return 0,json.dumps(dict(knobs={k:dict(x,value=s.v.get(k,x["stock"])) for k,x in s.k.items()},limit=95,message=s.msg)),""
        return 0,"",""
    def j(s): s.calls+=1; s.warm+=1; return (1+random.gauss(0,s.n))*(1-min(s.warm,30)*.0005)
    def go(s):
        kept,text=t.tune(s.run,s.log.append,s.stop,cpu=lambda:s.c(s.val())*s.j(),gpu=lambda e:s.g(s.val())*s.j()); assert {k:v for k,v in s.v.items()}==kept,(s.v,kept); return kept,text
bad=0
def check(name,pc,want):
    global bad; ok=0; N=40
    for i in range(N):
        random.seed(i); pc.v={};pc.msg="";pc.warm=0;pc.calls=0; kept,text=pc.go(); ok+= want(kept)
    bad+= ok<N*.95; print("%-52s %d/%d right, %d tests each  %s"%(name,ok,N,pc.calls,kept))
    return text
nv=lambda: {"mode":K("cpu","Speed preference",0,2,1),"turbo":K("cpu","Turbo",0,1,1),"nvcore":K("gpu","NVIDIA: core overclock",0,200,0),"nvpower":K("gpu","NVIDIA: power limit",40,80,60),"gpulevel":K("gpu","Radeon built-in: Performance level",0,2,1)}
print(check("Ryzen laptop + NVIDIA with watts to spare",PC(nv(),lambda v:100+4*v["mode"],lambda v:60+v["nvcore"]*.03+(v["nvpower"]-60)*.2),lambda k:k=={"mode":2,"nvpower":80,"nvcore":150})); print()
check("NVIDIA at its power cap: more MHz makes it slower",PC(nv(),lambda v:100,lambda v:60-v["nvcore"]*.02),lambda k:k=={})
check("NVIDIA: +100 good, +150 worse",PC(nv(),lambda v:100,lambda v:60+[0,2,4,1][v["nvcore"]//50]),lambda k:k=={"nvcore":100})
check("NVIDIA: too hot from +100",PC(nv(),lambda v:100,lambda v:60+v["nvcore"]*.04,hot=lambda v:v["nvcore"]>=100),lambda k:k=={"nvcore":50})
rx={"mode":K("cpu","Speed preference",0,2,1),"gpupower":K("gpu","Card power limit",150,250,220),"gpulevel":K("gpu","Performance level",0,2,1),"coreclock":K("gpu","Core clock",500,2700,2500)}
check("desktop Ryzen + Radeon",PC(rx,lambda v:100+3*v["mode"],lambda v:90+(v["gpupower"]-220)*.15),lambda k:k=={"mode":2,"gpupower":250})
arc={"mode":K("cpu","Speed preference",0,2,2),"gpumin":K("gpu","Core clock: lowest",300,2400,300),"gpumax":K("gpu","Core clock: highest",300,2400,2400),"gpupower":K("gpu","Card power limit",95,190,190)}
check("Intel Arc",PC(arc,lambda v:100,lambda v:50+(v["gpumin"]-300)*.002),lambda k:k in({"gpumin":2400},{"gpumin":1350}))
check("built-in graphics only",PC({"gpulevel":K("gpu","Performance level",0,2,1),"mode":K("cpu","Speed preference",0,2,1)},lambda v:100+5*v["mode"],lambda v:20+v["gpulevel"]),lambda k:k=={"mode":2,"gpulevel":2})
check("ASUS laptop, maker's watts",PC({"fw_ppt_pl1_spl":K("cpu","Sustained power (maker)",15,80,45),"profile":K("cpu","Laptop power mode",0,2,1),"fw_nv_dynamic_boost":K("gpu","NVIDIA extra power (maker)",5,25,5),"nvcore":K("gpu","NVIDIA: core overclock",0,200,0)},lambda v:100+v["fw_ppt_pl1_spl"]*.8+v["profile"]*8,lambda v:60+v["fw_nv_dynamic_boost"]*.3),lambda k:k=={"profile":2,"fw_ppt_pl1_spl":80,"fw_nv_dynamic_boost":25})
check("old PC with nothing to adjust",PC({}),lambda k:k=={})
check("nothing helps, uneven PC (1% noise)",PC(nv(),noise=.01),lambda k:k=={})
def broken(v): raise RuntimeError("the 3D test does not run on this card")
check("3D test does not run",PC(nv(),lambda v:100+4*v["mode"],broken),lambda k:k=={"mode":2})
pc=PC(nv(),lambda v:pc.stop.set() or 100); 
try: pc.go(); print("cancel: NOT stopped"); bad+=1
except RuntimeError as e: print("cancel:",e)
# Intel path is the old one, plus graphics
seen=[]
class Old:
    def __init__(s,k,l,say,stop): pass
    def go(s): seen.append(1); return [(20,1e5,70,20),(28,1.2e5,80,28)],(28,1.2e5,80,28),"20% faster than normal."
pc=PC({"pl1":K("cpu","Sustained power",10,35,20),"pl2":K("cpu","Burst power",20,60,45),"gpumax":K("gpu","Core clock: highest",300,1300,1300)}); kept,text=t.tune(pc.run,pc.log.append,pc.stop,gpu=lambda e:20*pc.j(),old=Old); print("Intel laptop:",kept,bool(seen)); bad+= kept!={"pl1":28,"pl2":45}
print("PROBLEMS:",bad)
