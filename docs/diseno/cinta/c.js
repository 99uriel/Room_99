const I={mic:'<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5.5 11.5a6.5 6.5 0 0 0 13 0M12 18v3"/>',
coro:'<rect x="5" y="4" width="5" height="9" rx="2.5"/><rect x="14" y="4" width="5" height="9" rx="2.5"/><path d="M3 11.5c0 3 2 5 4.500 5s4.500-2 4.500-5c0 3 2 5 4.500 5s4.500-2 4.500-5M7.500 16.500V20M16.500 16.500V20"/>',
gtr:'<path d="M20 4l-7.600 7.600M18.300 2.800l2.900 2.900"/><path d="M12.600 11.400c-1.100-1.100-2.800-1-3.800-.1-.6.5-.8 1.200-1.500 1.500-.9.4-1.900.2-2.900 1.200-1.600 1.600-1.500 4.200.1 5.800s4.100 1.700 5.700.1c1-1 .8-2 1.200-2.900.3-.7 1-.9 1.500-1.500.9-1 .9-2.900-.3-4.100z"/><circle cx="9" cy="15.200" r="1.100"/>',
bass:'<path d="M20.500 3.500L12.500 11.500M17 3.800l1.200 1.200M19.200 6l1.200 1.200"/><path d="M13 11c-1.400-1.600-3.400-1.200-4.300 0-.7.900-.5 1.700-1.400 2.200-1 .5-2 .3-2.900 1.400-1.300 1.600-1 3.900.4 5.200s3.700 1.500 5.100.1c1-1 .8-2 1.300-2.900.5-1 1.500-.8 2.200-1.600 1-1.200.8-3.200-.4-4.400zM7.500 17l1.500-1.500"/>',
pno:'<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M9 11.500V19M15 11.500V19M7.800 5v6.500h2.400V5M13.800 5v6.500h2.400V5"/>',
drm:'<ellipse cx="12" cy="11" rx="8" ry="3.200"/><path d="M4 11v6c0 1.800 3.600 3.200 8 3.200s8-1.400 8-3.200v-6M8 8.200L3.500 3M16 8.200L20.500 3"/>',
disc:'<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="2.600"/><path d="M12 6a6 6 0 0 1 6 6"/>',
lyr:'<path d="M4 6h11M4 11h16M4 16h9"/><circle cx="17.500" cy="17.500" r="2"/><path d="M19.500 17.500V13"/>',
trk:'<path d="M4 6h10M4 12h16M8 18h9"/>',
fork:'<path d="M8 3v6.500a4 4 0 0 0 8 0V3M12 13.500V21"/>',
note:'<circle cx="7" cy="17.500" r="2.600"/><circle cx="17" cy="15.500" r="2.600"/><path d="M9.600 17.500V6l10-2v11.500"/>',
spk:'<path d="M11 4l1.700 5.300L18 11l-5.300 1.700L11 18l-1.700-5.300L4 11l5.300-1.700zM18.500 16l.8 2.200 2.200.8-2.200.8-.8 2.200-.8-2.200-2.200-.8 2.200-.8z"/>',
dial:'<path d="M5.600 18a9 9 0 1 1 12.800 0"/><path d="M12 12l4-4.500"/><circle cx="12" cy="12" r="1.400"/>',
gear:'<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
undo:'<path d="M9 14L4 9l5-5"/><path d="M4 9h10.500a5.500 5.500 0 0 1 0 11H11"/>',redo:'<path d="M15 14l5-5-5-5"/><path d="M20 9H9.500a5.500 5.500 0 0 0 0 11H13"/>',
start:'<path fill="currentColor" stroke="none" d="M5 5h2.600v14H5zM19 6v12l-9-6z"/>',play:'<path fill="currentColor" d="M8 5.500v13l11-6.500z"/>',pause:'<path fill="currentColor" d="M7 5.500h3v13H7zM14 5.500h3v13h-3z"/>',
loop:'<path d="M4 11.500V10a3.500 3.500 0 0 1 3.500-3.500H19M16 3.500l3 3-3 3M20 12.500V14a3.500 3.500 0 0 1-3.500 3.500H5M8 20.500l-3-3 3-3"/>',
metro:'<path d="M9 4h6l3.500 16h-13zM12 15l5-9M7 15h10"/>',plus:'<path d="M12 5v14M5 12h14"/>',up:'<path d="M6 14l6-6 6 6"/>',dn:'<path d="M6 10l6 6 6-6"/>',star:'<path fill="currentColor" d="M12 4l2.400 5 5.600.700-4.100 3.800 1.100 5.500-5-2.700-5 2.700 1.100-5.500L4 9.700 9.600 9z"/>',check:'<path d="M5 12.500l4.500 4.500L19 7.500"/>',head:'<path d="M4 15v-2a8 8 0 0 1 16 0v2"/><rect x="3" y="14" width="4" height="6" rx="1.500"/><rect x="17" y="14" width="4" height="6" rx="1.500"/>'};
const ic=(n,s='')=>`<svg class="ic" viewBox="0 0 24 24" style="${s}">${I[n]}</svg>`;
function rng(a){return()=>{a|=0;a=a+0x6D2B79F5|0;let t=Math.imul(a^a>>>15,1|a);t=t+Math.imul(t^t>>>7,61|t)^t;return((t^t>>>14)>>>0)/4294967296}}
function env(type,seed,n){const r=rng(seed*7919+13),o=[];let e=.6,hit=0,ph=0,on=1,len=0;
 for(let i=0;i<n;i++){let v;
  if(type==='voz'){if(len--<=0){on=!on||r()<.35?1:0;len=on?14+r()*34:4+r()*9;ph=0}ph++;e+=(r()-.5)*.35;e=Math.max(.3,Math.min(1,e));v=on?Math.min(1,ph/4)*Math.min(1,(len+2)/6)*e*(.6+r()*.4):.015}
  else if(type==='bat'){const b=i%8;hit=b===0?1:b===4?.85:b%2===0?Math.max(hit,.42+r()*.12):hit*.45;v=hit*(.85+r()*.15);hit*=.62}
  else if(type==='gtr'){if(i%13===0)hit=.65+r()*.35;v=hit*(.7+r()*.3);hit*=.93}
  else if(type==='baj'){if(i%16===0)hit=.6+r()*.25;v=hit*(.85+r()*.15);hit*=.975}
  else{e+=(r()-.5)*.2;e=Math.max(.5,Math.min(1,e));v=(.5+r()*.5)*e*(.65+.35*Math.sin(i/n*9+seed))}
  o.push(Math.max(.012,v))}return o}
function waves(){document.querySelectorAll('canvas[data-w]').forEach(c=>{const d=c.dataset,q=devicePixelRatio,w=c.clientWidth,h=c.clientHeight;if(!w)return;c.width=w*q;c.height=h*q;const x=c.getContext('2d');x.scale(q,q);x.fillStyle=d.c;x.globalAlpha=+(d.a||1);
 const st=+(d.st||3),n=Math.floor(w/st),o=env(d.w,+(d.s||3),n);
 o.forEach((v,i)=>{const b=Math.max(.7,v*h/2*.94);x.beginPath();x.roundRect(i*st,h/2-b,st-1,b*2,1);x.fill()})})}
const wv=(t,s,c,o='')=>`<canvas data-w="${t}" data-s="${s}" data-c="${c}" ${o}></canvas>`;
function arc(cx,cy,r,a,b){const p=t=>[cx+r*Math.sin(t*Math.PI/180),cy-r*Math.cos(t*Math.PI/180)];const[A,B]=[p(a),p(b)];return`M${A[0].toFixed(2)} ${A[1].toFixed(2)}A${r} ${r} 0 ${Math.abs(b-a)>180?1:0} ${b>a?1:0} ${B[0].toFixed(2)} ${B[1].toFixed(2)}`}
const pan=(v,s=48)=>{const a=v*135,t=v===0?'C':(v<0?'L':'R')+Math.round(Math.abs(v)*100);return`<svg viewBox="0 0 48 48" width="${s}" height="${s}" style="flex:none"><path d="${arc(24,21,17,-135,135)}" fill="none" stroke="#4a382c" stroke-width="3" stroke-linecap="round"/>${v?`<path d="${arc(24,21,17,0,a)}" fill="none" stroke="#BB7935" stroke-width="3" stroke-linecap="round"/>`:''}<circle cx="24" cy="21" r="12" fill="#3b2c23" stroke="#1a120e"/><path d="M24 12.500v6" stroke="#ecd8b8" stroke-width="2.200" stroke-linecap="round" transform="rotate(${a} 24 21)"/><text x="7" y="43" font-family="Rockwell" font-size="8.500" fill="#8d8478">L</text><text x="36" y="43" font-family="Rockwell" font-size="8.500" fill="#8d8478">R</text><text x="24" y="43.500" text-anchor="middle" font-family="Rockwell" font-weight="700" font-size="9.500" fill="#f1e2cb">${t}</text></svg>`};
const P={EQ:['#ecd8b8','#59150E',0,[-30,25]],Compresor:['#6A7568','#08080A',0,[50,-45,-80]],Chorus:['#BB7935','#59150E',0,[-100,-90]],Delay:['#59150E','#ecd8b8',1,[-70,-40,-85]],Reverb:['#4b382d','#ecd8b8',1,[-55,-75]]};
const ped=(n,st='',off=0,ex='')=>{const[b,f,d,k]=P[n];return`<div class="ped" style="background:linear-gradient(180deg,${b},color-mix(in srgb,${b} 86%,#000));color:${f};${st}"><div class="pn">${n}<i class="led ${off?'off':''}"></i></div><div class="ks">${k.map(a=>`<i class="kn ${d?'d':''}" style="--a:${a}deg"></i>`).join('')}</div>${ex}</div>`};
