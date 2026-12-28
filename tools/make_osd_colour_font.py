#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Draws the colour OSD font, assets/osd.bmp: HDZero's layout (16 x 32 characters of 36x54, Betaflight's positions), 8 bits a
dot with a table of 256 colours, each with how solid it is, run-length coded (RLE8). Icons are drawn here; the letters are Atkinson Hyperlegible Regular (OFL,
licenses/OFL-1.1-AtkinsonHyperlegible.txt), given as the only argument:
    python3 tools/make_osd_colour_font.py <tinkerglass>/device/lib/ui/font/AtkinsonHyperlegible-Regular.ttf
Needs Pillow and NumPy."""
import os
import sys
import math
import struct
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter, ImageChops
W,H,S=36,54,8

class G:
    """A mask drawn S times larger than the cell it is for"""
    def __init__(s): s.m=Image.new('L',(W*S,H*S),0); s.d=ImageDraw.Draw(s.m)
    def line(s,pts,w=5.6,ink=255,round_=True):
        p=[(x*S,y*S) for x,y in pts]; s.d.line(p,fill=ink,width=int(w*S),joint='curve')
        if round_:
            for x,y in p: s.d.ellipse([x-w*S/2,y-w*S/2,x+w*S/2,y+w*S/2],fill=ink)
    def poly(s,pts,ink=255): s.d.polygon([(x*S,y*S) for x,y in pts],fill=ink)
    def dot(s,x,y,r,ink=255): s.d.ellipse([(x-r)*S,(y-r)*S,(x+r)*S,(y+r)*S],fill=ink)
    def rect(s,x0,y0,x1,y1,r=0,ink=255): s.d.rounded_rectangle([x0*S,y0*S,x1*S,y1*S],radius=r*S,fill=ink)

def arc(cx,cy,rx,ry,a0,a1,n=24):
    return [(cx+rx*math.cos(math.radians(a0+(a1-a0)*i/n)),cy+ry*math.sin(math.radians(a0+(a1-a0)*i/n))) for i in range(n+1)]

# letters on a 0..10 x 0..14 grid; corners cut at 45 degrees for a wide squared-round look
def P(s): return [[tuple(map(float,p.split(','))) for p in st.split()] for st in s.split('|')]
F={
'A':'0,14 0,4 3,0 7,0 10,4 10,14|0,9 10,9','B':'0,0 7,0 9,2 9,5 7,7 0,7|7,7 10,9 10,12 8,14 0,14 0,0',
'C':'10,3 7,0 3,0 0,3 0,11 3,14 7,14 10,11','D':'0,0 6,0 10,4 10,10 6,14 0,14 0,0','E':'10,0 0,0 0,14 10,14|0,7 7,7',
'F':'10,0 0,0 0,14|0,7 7,7','G':'10,3 7,0 3,0 0,3 0,11 3,14 7,14 10,11 10,8 6,8','H':'0,0 0,14|10,0 10,14|0,7 10,7',
'I':'2,0 8,0|5,0 5,14|2,14 8,14','J':'9,0 9,11 6,14 3,14 0,11','K':'0,0 0,14|10,0 0,9|3.5,6 10,14','L':'0,0 0,14 10,14',
'M':'0,14 0,0 5,7 10,0 10,14','N':'0,14 0,0 10,14 10,0','O':'3,0 7,0 10,3 10,11 7,14 3,14 0,11 0,3 3,0',
'P':'0,14 0,0 7,0 10,3 10,5 7,8 0,8','Q':'3,0 7,0 10,3 10,10 6,14 3,14 0,11 0,3 3,0|6,10 10,14.5',
'R':'0,14 0,0 7,0 10,3 10,5 7,8 0,8|6,8 10,14','S':'10,2 7,0 3,0 0,3 0,4 3,7 7,7 10,10 10,11 7,14 3,14 0,12',
'T':'0,0 10,0|5,0 5,14','U':'0,0 0,11 3,14 7,14 10,11 10,0','V':'0,0 5,14 10,0','W':'0,0 2,14 5,6 8,14 10,0',
'X':'0,0 10,14|10,0 0,14','Y':'0,0 5,7 10,0|5,7 5,14','Z':'0,0 10,0 0,14 10,14',
'0':'3,0 7,0 10,3 10,11 7,14 3,14 0,11 0,3 3,0|7,4.5 3,9.5','1':'1,3 5,0 5,14|1,14 9,14','2':'0,3 3,0 7,0 10,3 10,5 0,14 10,14',
'3':'0,0 10,0 4.5,6 7,6 10,9 10,11 7,14 3,14 0,11','4':'7,14 7,0 0,10 10,10','5':'10,0 1,0 0,7 7,6 10,9 10,11 7,14 3,14 0,12',
'6':'8,0 4,0 0,5 0,11 3,14 7,14 10,11 10,9.5 7,7 0,7.5','7':'0,0 10,0 4,14','8':'3,0 7,0 9,2 9,5 7,7 3,7 1,5 1,2 3,0|3,7 0,10 0,11 3,14 7,14 10,11 10,10 7,7',
'9':'10,6.5 3,7 0,4.5 0,3 3,0 7,0 10,3 10,9 6,14 2,14',
'!':'5,0 5,9|5,14 5,14','"':'3,0 3,4|7,0 7,4','#':'3,1 2,13|8,1 7,13|0,4.5 10,4.5|0,9.5 10,9.5',
'%':'10,0 0,14|1.5,1.5 1.5,3|8.5,11 8.5,12.5','&':'10,14 2,5 2,2 4,0 6,2 6,4 0,9 0,11 3,14 6,14 10,9',"'":'5,0 5,4',
'(':'7,-1 3,3 3,11 7,15',')':'3,-1 7,3 7,11 3,15','*':'5,3 5,11|1.5,4.5 8.5,9.5|8.5,4.5 1.5,9.5','+':'5,3 5,11|1,7 9,7',
',':'5,12.5 3.5,15.5','-':'2,7 8,7','.':'5,13.5 5,13.5','/':'10,0 0,14',':':'5,4 5,4|5,11 5,11',';':'5,4 5,4|5,11 3.5,14.5',
'<':'9,1 2,7 9,13','=':'1,5 9,5|1,10 9,10','>':'1,1 8,7 1,13','?':'0,3 3,0 7,0 10,3 10,4 5,8 5,9.5|5,14 5,14',
'@':'7,9 7,5 4,5 3,6 3,8 4,9 8,9 10,7 10,3 7,0 3,0 0,3 0,11 3,14 9,14','[':'7,-1 3,-1 3,15 7,15','\\':'0,0 10,14',
']':'3,-1 7,-1 7,15 3,15','^':'1,5 5,0 9,5','_':'0,14 10,14',
}
def text(g,s,x0,y0,w,h,sw,gap):
    n=len(s); cw=(w-gap*(n-1))/n
    for i,c in enumerate(s):
        for st in P(F[c.upper()]):
            g.line([(x0+i*(cw+gap)+px*cw/10,y0+py*h/14) for px,py in st],sw)
# ---- the white signs: drawn hard-edged here, and smoothed like the rest at the end
white={}
def sign(code,fn):
    g=G(); fn(g); white[code]=g.m
sign(0x02,lambda g:g.line([(23,14),(11,27),(23,40)],5))
sign(0x03,lambda g:g.line([(13,14),(25,27),(13,40)],5))
for code,y in ((0x08,10),(0x09,27),(0x0A,44)): sign(code,lambda g,y=y:g.dot(18,y,5))
sign(0x0B,lambda g:(g.line([(1,27),(35,27)],3,round_=False),g.line([(18,1),(18,53)],3,round_=False)))
sign(0x13,lambda g:[g.line([(13,y),(23,y)],3.6) for y in (9,27,45)])
for code in (0x16,0x7C): sign(code,lambda g:g.line([(18,4),(18,50)],4))
sign(0x17,lambda g:g.line([(0,27),(36,27)],4,round_=False))
def ticks(g): [g.line([(x,3),(x,(12 if x==18 else 8))],3) for x in (4,18,32)]
sign(0x1C,lambda g:(g.line([(18,3),(18,22)],4),g.line([(4,3),(4,8)],3),g.line([(32,3),(32,8)],3)))
sign(0x1D,ticks)
sign(0x77,lambda g:g.poly([(8,15),(28,27),(8,39),(13,27)]))
sign(0x78,lambda g:g.poly([(28,15),(8,27),(28,39),(23,27)]))
# horizon line at nine heights
for i in range(9): sign(0x80+i,lambda g,i=i:g.line([(10,7+i*5),(26,7+i*5)],4))
# progress bar
def bar(kind):
    def f(g):
        x0,x1=0,36
        if kind=='start': g.rect(14,15,20,39,2); x0=17
        if kind=='end': g.rect(16,15,22,39,2); x1=19
        if kind=='close': g.rect(2,15,8,39,2); return
        g.line([(x0,17),(x1,17)],4,round_=False); g.line([(x0,37),(x1,37)],4,round_=False)
        fill={'start':(20,36),'full':(0,36),'half':(0,18)}.get(kind)
        if fill: g.rect(fill[0],22,fill[1],32)
    return f
for code,k in zip(range(0x8A,0x90),('start','full','half','empty','end','close')): sign(code,bar(k))

# ---- painting
T=(W*S,H*S)
def shift(m,dx,dy):
    o=Image.new(m.mode,m.size,0); o.paste(m,(dx,dy)); return o
def mk(*fns):
    g=G()
    for f in fns: f(g)
    return g.m
def shade(col,k):  # k>0 towards white, k<0 towards black
    return tuple(int(c+(255-c)*k) if k>0 else int(c*(1+k)) for c in col)
def layer(canvas,m,col,depth=1.6):
    bb=m.getbbox()
    if not bb: return
    top,bot=bb[1],bb[3]; grad=Image.new('RGB',T); d=ImageDraw.Draw(grad)
    hi,lo=shade(col,.35),shade(col,-.28)
    for y in range(top,bot):
        t=(y-top)/max(1,bot-top-1); d.line([(0,y),(T[0],y)],fill=tuple(int(a+(b-a)*t) for a,b in zip(hi,lo)))
    o=int(depth*S)
    light=ImageChops.subtract(m,shift(m,o,o)); dark=ImageChops.subtract(m,shift(m,-o,-o))
    grad.paste(shade(col,.7),mask=light); grad.paste(shade(col,-.5),mask=dark)
    canvas.paste(grad,mask=m)
def finish(rgb,sil,even=False):
    # dark rim all round, thicker to the lower right, and a soft shadow under it; edges keep their part-solid dots
    rim=sil.filter(ImageFilter.MaxFilter(int(1.4*S)*2+1)).filter(ImageFilter.GaussianBlur(.35*S)).point(lambda v:max(0,min(255,(v-128)*3+128)))
    if not even: rim=ImageChops.lighter(rim,shift(rim,int(1.2*S),int(1.2*S)))
    soft=(rim if even else shift(rim,int(1.0*S),int(1.4*S))).filter(ImageFilter.GaussianBlur(1.1*S)).point(lambda v:v*55//100)
    base=Image.new('RGB',T,(12,14,20)); base.paste(rgb,mask=sil)
    out=base.resize((W,H),Image.LANCZOS).convert('RGBA')
    out.putalpha(ImageChops.lighter(rim,soft).resize((W,H),Image.BOX))
    return out
def paint(parts,depth=1.6,even=False):
    canvas=Image.new('RGB',T); sil=Image.new('L',T,0)
    for m,col in parts:
        layer(canvas,m,col,depth); sil=ImageChops.lighter(sil,m)
    return finish(canvas,sil,even)
# ---- letters
FNT=sys.argv[1]
TYPED={0x06:'V',0x0C:'M',0x9A:'A'}       # Betaflight's unit signs
cells={}
def letter_mask(c):
    f=ImageFont.truetype(FNT,200); cap=f.getbbox('H'); f=ImageFont.truetype(FNT,int(200*34*S/(cap[3]-cap[1]))); cap=f.getbbox('H'); bb=f.getbbox(c)
    im=Image.new('L',(W*S*2,H*S*3),0); ImageDraw.Draw(im).text((W*S//2-bb[0],H*S-cap[1]),c,font=f,fill=255,stroke_width=int(.2*S),stroke_fill=255)
    box=im.getbbox(); part=im.crop((box[0],H*S-10*S,box[2],2*H*S-10*S))
    if part.width>29*S: part=part.resize((29*S,part.height),Image.LANCZOS)
    m=Image.new('L',T,0); m.paste(part,((W*S-part.width)//2,0)); return m
FACE=(236,240,246)
for c in [c for c in range(0x21,0x60) if chr(c) in F]+[0x06,0x0C,0x9A]:
    cells[c]=paint([(letter_mask(TYPED.get(c,chr(c))),FACE)],1.2)
# zero without the slash: the O, narrower, so the two stay apart
o=letter_mask('O'); bb=o.getbbox(); part=o.crop(bb); part=part.resize((round(part.width*.80),part.height),Image.LANCZOS)
z=Image.new('L',T,0); z.paste(part,((bb[0]+bb[2]-part.width)//2,bb[1])); cells[0x30]=paint([(z,FACE)],1.2)
# ---- icons
GREEN=(40,205,80); YEL=(250,196,20); RED=(225,45,40); BLUE=(35,110,235); ORG=(245,130,25); SILV=(190,200,214); CREAM=(245,225,180); BROWN=(140,85,40); SKY=(60,200,250)
R=lambda *a,**k:(lambda g:g.rect(*a,**k))
D=lambda *a:(lambda g:g.dot(*a))
Po=lambda pts:(lambda g:g.poly(pts))
Ln=lambda pts,w:(lambda g:g.line(pts,w))
def bars(x0,base,hs,w,gap): return [(mk(R(x0+i*(w+gap),base-h,x0+i*(w+gap)+w,base,1.2)),GREEN) for i,h in enumerate(hs)]
cells[0x01]=paint(bars(3,45,(10,18,27,36),5.6,2))
cells[0x7B]=paint([(mk(lambda g:text(g,'LQ',6,5,24,15,3.4,4)),FACE)]+bars(4,48,(7,12,17,22),5.4,2.2),1.1)
cells[0x05]=paint([(mk(R(7,23,29,45,1.5)),CREAM),(mk(R(25,9,30,18,.8)),BROWN),(mk(Po([(18,6),(35,25),(1,25)])),RED),(mk(R(14,30,22,45,1.5)),BROWN),(mk(D(20,38,1.2)),YEL)],1.4)
cells[0x11]=paint([(mk(Ln([(8,9),(8,46)],3.6)),SILV),(mk(D(8,7,3.4)),YEL),(mk(Po([(10,9),(33,17),(10,28)])),RED)],1.3)
# satellite: left cell a blue solar panel, right cell body, dish and signal
panel=[(6,13),(21,6),(35,31),(20,38)]
cells[0x1E]=paint([(mk(Ln([(27,31),(36,27)],3.4)),SILV),(mk(Po(panel)),BLUE),(mk(Ln([(13.5,10),(27.5,34.5)],1.3),Ln([(11,22),(26,15)],1.3),Ln([(15.5,30),(30.5,23)],1.3)),SKY)],1.2)
cells[0x1F]=paint([(mk(Ln([(0,27),(10,24)],3.4)),SILV),(mk(D(13,23,8)),SILV),(mk(D(13,23,3.6)),YEL),
                   (mk(Ln(arc(13,23,13.5,13.5,15,75),3.0)),SKY),(mk(Ln(arc(13,23,20,20,20,70),3.0)),SKY)],1.3)
cells[0x7A]=paint([(mk(R(12,5,24,39,6),D(18,40,9.5)),SILV),(mk(Ln([(18,17),(18,38)],4.4),D(18,40,6)),RED)],1.3)
def dial(needle_col,ang):
    a=math.radians(ang)
    return paint([(mk(D(18,29,17)),SILV),(mk(D(18,29,13)),(40,48,64)),(mk(Ln(arc(18,29,10,10,150,260),2.8)),GREEN),(mk(Ln(arc(18,29,10,10,262,320),2.8)),YEL),
                  (mk(Ln(arc(18,29,10,10,322,390),2.8)),RED),(mk(Ln([(18,29),(18+11*math.cos(a),29+11*math.sin(a))],3)),needle_col),(mk(D(18,29,3.4)),SILV)],1.1)
cells[0x70]=dial(FACE,-55)
# throttle: a two-bladed propeller, standing a little tilted so both blades use the cell's height
def blade(turn):
    a=math.radians(turn); ux,uy=math.sin(a),-math.cos(a); vx,vy=-uy,ux       # along the blade, and across it
    edge=((2,2.2),(7,4.6),(12,6.6),(17,6.8),(21,5.4),(23.5,2.6),(24,0),(22,-1.8),(17,-2.8),(10,-2.7),(5,-2.4),(2,-2.2))
    return mk(Po([(18+ux*r+vx*s,27+uy*r+vy*s) for r,s in edge]))
cells[0x04]=paint([(blade(22),SKY),(blade(202),SKY),(mk(D(18,27,5)),SILV),(mk(D(18,27,1.8)),(40,48,64))],1.5)
cells[0x71]=paint([(mk(Ln([(8,44),(27,36),(10,26),(24,19)],3.4)),SKY),(mk(D(8,44,4.6)),GREEN),(mk(D(25,11,8),Po([(18,14),(32,14),(25,27)])),RED),(mk(D(25,11,3)),FACE)],1.2)
cells[0x10]=paint([(mk(R(4,7,32,47,4.5)),ORG),(mk(R(8,12,28,28,2)),(40,48,64)),(mk(D(13,37,4)),SILV),(mk(D(23,37,4)),RED)],1.4)
prop=[]
for a in (-90,30,150):
    r=math.radians(a); prop.append((mk(Ln([(18,30),(18+14*math.cos(r),30+14*math.sin(r))],8.2)),ORG))
cells[0x12]=paint(prop+[(mk(D(18,30,6.6)),SILV),(mk(D(18,30,2.4)),(40,48,64))],1.4)
for i in range(16):
    a=math.radians(i*22.5); dx,dy=math.sin(a),math.cos(a); px,py=-dy,dx
    P_=lambda f,s:(18+dx*f+px*s,27+dy*f+py*s)
    cells[0x60+i]=paint([(mk(Po([P_(16.5,0),P_(0,14),P_(0,5.5),P_(-15,5.5),P_(-15,-5.5),P_(0,-5.5),P_(0,-14)])),YEL)],2.2)
def deg(c): return paint([(mk(Ln(arc(9,13,4.5,4.5,0,360),3)),ORG),(mk(lambda g:text(g,c,18,17,14,26,4.4,0)),FACE)],1.2)
cells[0x0D]=deg('F'); cells[0x0E]=deg('C')
# crosshair: four tapered strokes at 45 degrees round an open middle, drawn across three cells as one picture
def cross():
    global W,T
    w0,t0=W,T; W,T=3*w0,(3*w0*S,H*S)
    parts=[]
    for i in (-1,1):
        for j in (-1,1):
            u,v=i*.7071,j*.7071
            P_=lambda r,s:(54+u*r-v*s,27+v*r+u*s)
            parts.append(mk(Po([P_(14,2.9),P_(33,1.3),P_(33,-1.3),P_(14,-2.9)]),D(*P_(33,0),1.3)))
    m=parts[0]
    for p in parts[1:]: m=ImageChops.lighter(m,p)
    im=paint([(m,GREEN)],1.0,True); W,T=w0,t0
    return [im.crop((k*w0,0,(k+1)*w0,H)) for k in range(3)]
cells[0x72],cells[0x73],cells[0x74]=cross()
for c,pts in ((0x75,[(8,23),(18,11),(28,23)]),(0x76,[(8,31),(18,43),(28,31)])): cells[c]=paint([(mk(Ln(pts,5.4)),YEL)],1.6)
def lab(a,b=None):
    def f(g):
        if b is None: text(g,a,4,17,28,20,3.8 if len(a)<3 else 3.2,4 if len(a)<3 else 3.2)
        else:
            text(g,a,5,7,26,15,3.2,3.5); g.line([(5,28),(31,28)],2.8); text(g,b,13 if len(b)==1 else 5,34,10 if len(b)==1 else 26,14,3.2,3.5)
    return paint([(mk(f),FACE)],1.0)
cells[0x24]=lab('MAX')
for c,a in ((0x0F,'FT'),(0x14,'ROL'),(0x15,'PIT'),(0x7D,'KM'),(0x7E,'MI'),(0x7F,'ALT'),(0x89,'LAT'),(0x98,'LON')): cells[c]=lab(a)
for c,a,b in ((0x07,'MA','H'),(0x99,'FT','S'),(0x9B,'ON','MIN'),(0x9C,'FLY','MIN'),(0x9D,'MP','H'),(0x9E,'KM','H'),(0x9F,'M','S')): cells[c]=lab(a,b)
for code,c in zip((0x18,0x19,0x1A,0x1B),'NSEW'):
    cells[code]=paint([(mk(ticks),SILV),(mk(lambda g,c=c:text(g,c,8,20,20,27,5,0)),RED if c=='N' else FACE)],1.0)
# ---- battery: six segments, one less a level, gloss on each
WINDOW=(24,30,44); EMPTY=(62,70,88)
def cell(n,col):
    p=[(mk(R(12.5,3.5,23.5,10,2)),SILV),(mk(R(4.5,7.5,31.5,49.5,6)),SILV),(mk(R(8,11,28,46,3)),WINDOW)]
    canvas=Image.new('RGB',T); sil=Image.new('L',T,0)
    for m,c in p: layer(canvas,m,c,1.4); sil=ImageChops.lighter(sil,m)
    d=ImageDraw.Draw(canvas)
    for i in range(6):
        y1=44.6-i*5.45; y0=y1-4.4; c=col if i<n else EMPTY
        if n==0: break
        d.rounded_rectangle([10*S,int(y0*S),26*S,int(y1*S)],radius=int(1.1*S),fill=c)
        if i<n:
            d.rounded_rectangle([int(11.2*S),int((y0+.6)*S),int(16*S),int((y0+1.9)*S)],radius=int(.6*S),fill=shade(c,.65))
            d.rectangle([int(10.6*S),int((y1-1.1)*S),int(25.4*S),int((y1-.2)*S)],fill=shade(c,-.3))
    if n==0:
        for m in (mk(Ln([(18,18),(18,32)],6)),mk(D(18,40,3.6))): layer(canvas,m,RED,1.3)
    return finish(canvas,sil)
for i,(n,c) in enumerate(((6,GREEN),(5,GREEN),(4,GREEN),(3,YEL),(2,ORG),(1,(255,92,80)),(0,RED))): cells[0x90+i]=cell(n,c)
# flight pack: wrapped cells, end cap, two leads into a plug
cells[0x97]=paint([(mk(Ln([(9,20),(9,11),(14,8),(18,8)],2.8)),RED),(mk(Ln([(18,20),(18,15),(21,11),(23,10)],2.8)),(75,78,90)),
                   (mk(R(22,4,32,13,1.8)),YEL),(mk(R(2,18,34,48,4.5)),(58,66,86)),(mk(R(2,23,34,43,1)),YEL),
                   (mk(Po([(21,24),(11,35),(17,35),(15,42),(26,30),(19.5,30),(23,24)])),(34,38,52))],1.4)
# ---- the white signs, with smooth edges like the rest
for c,drawn in white.items():
    m=drawn.resize((W,H),Image.LANCZOS).point(lambda v:255 if v>215 or 150<=v else 0)
    big=m.resize(T,Image.BICUBIC).filter(ImageFilter.GaussianBlur(.45*S)).point(lambda v:255 if v>=128 else 0)
    cells[c]=paint([(big,FACE)],1.0)
# ---- the sheet: 8 bits a dot
def palette(bgra):
    """256 colours for the whole sheet (k-means, on each colour as it is seen: times how solid it is). Colour 0 is clear.
    Returns the table and the number of each dot's colour"""
    p=bgra.astype(np.float32); seen=np.concatenate([p[:,:3]*p[:,3:]/255,p[:,3:]],1)
    u,inv,n=np.unique(np.round(seen).astype(np.int16),axis=0,return_inverse=True,return_counts=True)
    u=u.astype(np.float32); w=np.sqrt(n)
    c=u[np.random.default_rng(1).choice(len(u),256,replace=False,p=w/w.sum())]
    def nearest(): return ((u**2).sum(1)[:,None]-2*u@c.T+(c**2).sum(1)[None]).argmin(1)
    for _ in range(60):
        c[0]=0; near=nearest(); total=np.bincount(near,w,256)
        for k in range(4): c[:,k]=np.where(total>0,np.bincount(near,w*u[:,k],256)/np.maximum(total,1e-9),c[:,k])
    c[0]=0; c=np.round(c); near=nearest(); solid=c[:,3:]
    table=np.concatenate([np.where(solid>0,c[:,:3]*255/np.maximum(solid,1),0).clip(0,255),solid],1)
    return np.round(table).astype(np.uint8),near[inv.ravel()].astype(np.uint8)
full=Image.new('RGBA',(16*W,32*H),(0,0,0,0))
for c,g in cells.items(): full.paste(g,((c%16)*W,(c//16)*H))
raw=full.transpose(Image.FLIP_TOP_BOTTOM).tobytes('raw','BGRA')
table,dots=palette(np.frombuffer(raw,np.uint8).reshape(-1,4))
def rle8(rows):
    """BMP's run-length coding: (count, colour) for a run, (0, count, colours) for dots as they are"""
    out=bytearray()
    for row in rows:
        lit=[]
        def flush():
            while lit:
                m=lit[:255]; del lit[:255]
                if len(m)<3:                                   # 0, 1 and 2 after a 0 mean other things
                    for v in m: out.extend((1,v))
                else: out.extend([0,len(m)]+m+[0]*(len(m)&1))
        x=0
        while x<len(row):
            r=1
            while x+r<len(row) and r<255 and row[x+r]==row[x]: r+=1
            if r>=3: flush(); out.extend((r,row[x]))
            else: lit+=row[x:x+r]
            x+=r
        flush(); out.extend((0,0))                             # end of the line
    out.extend((0,1))                                          # end of the picture
    return bytes(out)
data=rle8(dots.reshape(32*H,16*W).tolist())
start=54+table.size
head=struct.pack('<IHHI',start+len(data),0,0,start)+struct.pack('<IiiHHIIiiII',40,16*W,32*H,1,8,1,len(data),2835,2835,256,0)
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','assets','osd.bmp'),'wb').write(b'BM'+head+table.tobytes()+data)
