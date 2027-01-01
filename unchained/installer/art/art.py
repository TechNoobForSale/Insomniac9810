# Unchained9810 logo: a chain link that broke open. Draws the splash, the installer icon and the app icon.
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageChops
import sys
F='/usr/share/fonts/opentype/inter/'
S=1440*2
def grad(w,h,a,b):
    g=Image.linear_gradient('L').resize((w,h)).rotate(45,expand=False,resample=Image.BICUBIC)
    g=Image.linear_gradient('L').rotate(45,expand=True,resample=Image.BICUBIC).crop((90,90,272,272)).resize((w,h),Image.BICUBIC)
    return Image.composite(Image.new('RGB',(w,h),b),Image.new('RGB',(w,h),a),g)
def link(L,W,T,gap=None):
    """one chain link lying flat, mask; gap = where it is broken"""
    m=Image.new('L',(L+80,W+80),0); d=ImageDraw.Draw(m)
    d.rounded_rectangle((40,40,40+L,40+W),W//2,fill=255)
    d.rounded_rectangle((40+T,40+T,40+L-T,40+W-T),(W-2*T)//2,fill=0)
    if gap:
        x0,x1,s=gap
        d.polygon([(x0,W//2+40),(x1,W//2+40),(x1+s,W+90),(x0+s,W+90)],fill=0)
    return m
def mark(size):
    """the mark on transparent ground"""
    N=1600; im=Image.new('RGBA',(N,N),(0,0,0,0))
    L,W,T=860,430,118
    ms=[]
    a=link(L,W,T,(40+L-430,40+L-270,90)).rotate(45,expand=True,resample=Image.BICUBIC)
    b=link(L,W,T).rotate(45,expand=True,resample=Image.BICUBIC)
    la=Image.new('L',(N,N),0); la.paste(a,(N//2-a.width//2+196,N//2-a.height//2-196))
    lb=Image.new('L',(N,N),0); lb.paste(b,(N//2-b.width//2-196,N//2-b.height//2+196))
    # the links run through each other: lb over la at one side, under at the other
    cross=ImageChops.multiply(la,lb)
    half=Image.new('L',(N,N),0); ImageDraw.Draw(half).polygon([(0,0),(N,0),(0,N)],fill=255)
    halo=lb.filter(ImageFilter.MaxFilter(25))
    halo2=la.filter(ImageFilter.MaxFilter(25))
    near=cross.filter(ImageFilter.MaxFilter(61))
    cut_a=ImageChops.multiply(ImageChops.multiply(halo,half),near)
    cut_b=ImageChops.multiply(ImageChops.multiply(halo2,ImageChops.invert(half)),near)
    la=ImageChops.subtract(la,cut_a); lb=ImageChops.subtract(lb,cut_b)
    im.paste(grad(N,N,(255,196,84),(255,74,62)),(0,0),la)
    im.paste(grad(N,N,(250,250,252),(176,180,196)),(0,0),lb)
    bb=im.getbbox(); im=im.crop(bb); k=size/max(im.size)
    return im.resize((round(im.width*k),round(im.height*k)),Image.LANCZOS)
def text(size,s,font,fill,spacing=0):
    f=ImageFont.truetype(F+font,size); w=sum(f.getlength(c)+spacing for c in s)-spacing
    im=Image.new('RGBA',(round(w)+20,round(size*1.35)),(0,0,0,0)); d=ImageDraw.Draw(im); x=10
    for c in s: d.text((x,0),c,font=f,fill=fill); x+=f.getlength(c)+spacing
    return im
def put(bg,im,cx,cy): bg.alpha_composite(im,(round(cx-im.width/2),round(cy-im.height/2)))
def splash(w=1440,h=1440):
    bg=Image.new('RGBA',(w,h),(0,0,0,0))
    put(bg,mark(620),w/2,500)
    put(bg,text(132,'Unchained','InterDisplay-Bold.otf',(255,255,255,255)),w/2,1010)
    put(bg,text(58,'EXYNOS 9810','InterDisplay-Medium.otf',(255,150,74,255),14),w/2,1140)
    return bg
if __name__=='__main__':
    o=sys.argv[1]
    splash().save(o+'/splash.png',optimize=True)
    i=Image.new('RGBA',(108,108),(0,0,0,0)); put(i,mark(104),54,54); i.save(o+'/welcome.png',optimize=True)
    mark(1024).save(o+'/mark.png',optimize=True)
