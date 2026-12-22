// node tools/prueba-partes.mjs: canciones inventadas, con forma conocida, contra la detección de partes.
import assert from 'node:assert';
globalThis.window = { addEventListener() {} }; globalThis.location = { search: '' };
globalThis.document = { querySelector: () => null, addEventListener() {} }; globalThis.addEventListener ??= () => {};
const { sectionsFromSong } = await import('../ui/drumsong.js');
let seed=7; const R=()=>(seed=(seed*16807)%2147483647)/2147483647;
const mk=(form,noise,voz=true)=>{const T={};const tpl=(k,L)=>T[k]??=Array.from({length:L},()=>Array.from({length:24},()=>R()**3));const o={bars:0,energy:[],chroma:[],voice:[],voiceChroma:[],drumEnergy:null};
 for(const [t,L,key] of form){const h=tpl('h'+(key||t),L),v=tpl('v'+(key||t),L);for(let b=0;b<L;b++){const inst=t==='intro'||t==='final';o.bars++;o.energy.push(({coro:-9,verso:-12,precoro:-11,puente:-12,intro:-15,final:-16})[t]+R()*1.5);o.voice.push(inst?-45:({coro:-14}[t]??-17)+R()*2);
 o.chroma.push(...h[b].map(x=>x+noise*R()));o.voiceChroma.push(...v[b].map(x=>x+noise*R()));}} if(!voz){o.voice=o.voiceChroma=null} return o};

const got = (s, l) => sectionsFromSong(s, l).sections.map((x) => x.type + x.bars).join(' ');
const forms = [
  [['verso', 8], ['coro', 8], ['verso', 8], ['coro', 8]],
  [['intro', 8], ['verso', 12], ['coro', 12], ['verso', 12], ['coro', 12], ['coro', 12], ['final', 8]],
];
for (const f of forms) for (const noise of [0.3, 0.8]) assert.equal(got(mk(f, noise), ''), f.map((x) => x.join('')).join(' '));
// con letra: coros de 10 compases y estrofas distintas entre sí
const odd = [['intro', 4], ['verso', 8], ['coro', 10], ['verso', 8], ['coro', 10], ['verso', 16, 'otra'], ['coro', 10], ['final', 4]];
assert.equal(got(mk(odd, 0.5), '[Verse 1]\n[Chorus]\n[Verse 2]\n[Chorus]\n[Verse 3]\n[Chorus]'), odd.map((x) => x[0] + x[1]).join(' '));
console.log('bien');
process.exit(0);   // el motor simulado deja relojes andando
