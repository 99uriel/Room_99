function rng(a){return function(){a|=0;a=a+0x6D2B79F5|0;var t=Math.imul(a^a>>>15,1|a);t=t+Math.imul(t^t>>>7,61|t)^t;return((t^t>>>14)>>>0)/4294967296;};}
function drawWave(c){
  var d=c.dataset,dpr=window.devicePixelRatio||1,w=c.clientWidth,h=c.clientHeight;
  c.width=Math.round(w*dpr);c.height=Math.round(h*dpr);
  var x=c.getContext('2d');x.scale(dpr,dpr);
  var seed=+d.seed||7,r=rng(seed),step=+(d.step||3),bar=+(d.bar||2),amp=+(d.amp||0.9),ph=+(d.ph||9);
  var gaps=(d.gaps||'').split(';').filter(Boolean).map(function(s){return s.split(',').map(Number);});
  x.fillStyle=d.color||'#d89c5c';x.globalAlpha=+(d.alpha||1);
  var env=0.6;
  for(var i=0;i<w;i+=step){
    var p=i/w,g=gaps.some(function(q){return p>=q[0]&&p<=q[1];});
    env+=(r()-0.5)*0.3;env=Math.max(0.3,Math.min(1,env));
    var phrase=0.65+0.35*Math.sin(p*Math.PI*ph+seed);
    var v=g?0.015+r()*0.02:Math.max(0.05,(0.45+r()*0.55)*env*phrase*amp);
    var bh=Math.max(0.6,v*h/2);
    if(d.round&&x.roundRect){x.beginPath();x.roundRect(i,h/2-bh,bar,bh*2,bar/2);x.fill();}
    else x.fillRect(i,h/2-bh,bar,bh*2);
  }
}
document.querySelectorAll('canvas.wave').forEach(drawWave);
