# Zeichnet den UI-Entwurf als SVG. Anordnung aus dem Gedaechtnis skizziert, NICHT aus der Firmware.
F={'0':'abcdef','1':'bc','2':'abdeg','3':'abcdg','4':'bcfg','5':'acdfg','6':'acdefg','7':'abc','8':'abcdefg','9':'abcdfg','-':'g'}
INK='#14241c'
def seg(x,y,t,h):
    w=h*.55; s=h*.12; o=[]
    for c in t:
        if c=='.': o.append(f'<rect x="{x-s*.9}" y="{y+h-s}" width="{s}" height="{s}" fill="{INK}"/>'); x+=s*.8; continue
        P={'a':(s*.6,0,w-s*1.2,s),'g':(s*.6,h/2-s/2,w-s*1.2,s),'d':(s*.6,h-s,w-s*1.2,s),'f':(0,s*.6,s,h/2-s),'b':(w-s,s*.6,s,h/2-s),'e':(0,h/2+s*.4,s,h/2-s),'c':(w-s,h/2+s*.4,s,h/2-s)}
        o+=[f'<rect x="{x+a:.1f}" y="{y+b:.1f}" width="{c_:.1f}" height="{d:.1f}" rx="{s/3:.1f}" fill="{INK}"/>' for a,b,c_,d in (P[k] for k in F[c])]
        x+=w+h*.16
    return ''.join(o)
def txt(x,y,t,sz=17,a='start',col=INK,b=700): return f'<text x="{x}" y="{y}" font-family="Helvetica" font-size="{sz}" font-weight="{b}" text-anchor="{a}" fill="{col}">{t}</text>'
def geraet(ox,titel,unter,port,stufe,temp,hum,vpd,extern):
    o=[txt(ox+260,46,titel,24,'middle','#fff'),txt(ox+260,72,unter,15,'middle','#9aa',400)]
    o.append(f'<rect x="{ox}" y="95" width="520" height="640" rx="44" fill="#1b1d1f"/><rect x="{ox+28}" y="125" width="464" height="470" rx="10" fill="#cfe3d2"/>')
    o+=[txt(ox+48,158,'12:34 PM'),txt(ox+470,158,'WiFi ✕   BT',15,'end')]
    o.append(f'<path d="M{ox+40} 172h440M{ox+260} 172v250M{ox+40} 422h440" stroke="{INK}" stroke-width="2" fill="none"/>')
    o+=[txt(ox+48,200,'PORT'),seg(ox+120,182,port,34),txt(ox+48,252,'ON'),seg(ox+90,240,stufe,120)]
    o+=[txt(ox+280,200,'TEMP'),seg(ox+300,210,temp,62),txt(ox+450,230,'°C'),txt(ox+280,305,'HUMIDITY'),seg(ox+300,315,hum,50),txt(ox+450,335,'%'),txt(ox+280,395,'VPD'),seg(ox+340,378,vpd,34),txt(ox+440,408,'kPa',15)]
    o+=[txt(ox+48,455,'AUTO',20),txt(ox+130,455,'ON · OFF · CYCLE · TIMER · SCHEDULE · VPD',12,b=400)]
    o+=[txt(ox+48,500,'PORTS')]
    for i,n in enumerate('12345678'):
        x=ox+52+i*54; aktiv=n==port
        if i>=4 and not extern: continue
        dash = 'stroke-dasharray="4 3"' if i>=4 and not aktiv else ''
        fill = INK if aktiv else 'none'
        o.append(f'<rect x="{x}" y="515" width="44" height="56" rx="6" fill="{fill}" stroke="{INK}" stroke-width="2" {dash}/>')
        o.append(txt(x+22,551,n,26,'middle','#cfe3d2' if aktiv else INK))
    for i,k in enumerate(['MODE','▲','▼','SETTING']):
        o.append(f'<circle cx="{ox+85+i*117}" cy="665" r="36" fill="#2c3033" stroke="#555"/>'+txt(ox+85+i*117,671,k,14,'middle','#eee'))
    return ''.join(o)
s='<svg xmlns="http://www.w3.org/2000/svg" width="1160" height="1160" viewBox="0 -160 1160 1160"><rect y="-160" width="1160" height="1160" fill="#0e0f10"/>'
s+=geraet(40,'Wie gewohnt','Ports 1–4: am Controller eingesteckt','1','7','24.6','58','1.28',False)
s+=geraet(600,'Mit eingebautem Cloudbuster','Ports 5–8: Funkgeräte, z. B. 5 = Mars-Hydro-Dimmer bei 65 %','5','65','24.6','58','1.28',True)
s+=txt(580,790,'ENTWURF – Anordnung frei skizziert, nicht vom echten Display. Noch nichts davon ist programmiert.',19,'middle','#ffb347')
open('ui-entwurf.svg','w').write(s+'</svg>')
