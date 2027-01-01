import socket,json,sys,time,os
from PIL import Image
q,o,keys=sys.argv[1],sys.argv[2],sys.argv[3:]
s=socket.socket(socket.AF_UNIX)
for i in range(60):
    try: s.connect(q); break
    except OSError: time.sleep(.5)
f=s.makefile('rw'); f.readline()
def c(x,**a):
    f.write(json.dumps({'execute':x,'arguments':a})+'\n'); f.flush()
    while True:
        r=json.loads(f.readline())
        if 'return' in r or 'error' in r: return r
c('qmp_capabilities')
def log(): 
    try: return open(o+'/serial',errors='replace').read()
    except OSError: return ''
t=time.time()
while '== start' not in log() and time.time()-t<150: time.sleep(1)
print('recovery up after %.0f s'%(time.time()-t))
N={'vd':'volumedown','vu':'volumeup','pw':'power'}
for k in keys:
    if k[0]=='w': time.sleep(float(k[1:]))
    elif k[0]=='s':
        c('screendump',filename=''+o+'/sd.ppm'); time.sleep(1.5)
        Image.open(''+o+'/sd.ppm').convert('RGB').resize((480,987)).save('%s/%s.png'%(o,k[1:]))
    elif k[0]=='t':     # tX,Y = touch, in percent of the screen
        x,y=(int(float(v)*327.67) for v in k[1:].split(','))
        ab=lambda a,v:{'type':'mtt','data':{'type':'data','slot':0,'tracking-id':7,'axis':a,'value':v}}
        r=c('input-send-event',events=[{'type':'mtt','data':{'type':'begin','slot':0,'tracking-id':7,'axis':'x','value':0}},ab('x',x),ab('y',y),{'type':'btn','data':{'button':'touch','down':True}}]); time.sleep(.3)
        c('input-send-event',events=[{'type':'mtt','data':{'type':'end','slot':0,'tracking-id':-1,'axis':'x','value':0}},{'type':'btn','data':{'button':'touch','down':False}}]); print(k,r); time.sleep(1.2)
    else: print(k,c('send-key',keys=[{'type':'qcode','data':N[k]}])); time.sleep(1.2)
t=time.time()
while '== TEST end' not in log() and time.time()-t<60: time.sleep(1)
if '== TEST end' not in log(): print('did not end'); c('quit')
