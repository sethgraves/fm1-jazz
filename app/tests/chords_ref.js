// The sketch's chord logic, copied from Ambient Jazz Sketch (index.html), with ASCII accidentals; prints what
// chords_test.c prints.
const NOTE=['C','Db','D','Eb','E','F','Gb','G','Ab','A','Bb','B'],SHARP=['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'];
const OFF={dorian:2,lydian:5,mixo:7,aeolian:9,phryg:4};
const MODES={dorian:{s:[0,2,3,5,7,9,10]},lydian:{s:[0,2,4,6,7,9,11]},mixo:{s:[0,2,4,5,7,9,10]},aeolian:{s:[0,2,3,5,7,8,10]},phryg:{s:[0,1,3,5,7,8,10]}};
const st={mode:'dorian',key:2,color:1};
const nm=pc=>([7,2,9,4,11].includes((st.key-OFF[st.mode]+12)%12)?SHARP:NOTE)[pc%12];
const semi=d=>{const s=MODES[st.mode].s;return st.key+s[((d%7)+7)%7]+12*Math.floor(d/7)};
function chordFor(d){
  const r=semi(d),tones=[0,2,4,6].map(i=>semi(d+i)-r);
  const n=[0,1,3][st.color];
  for(const i of [8,10,12].slice(0,n)){const e=semi(d+i)-r;if(tones.some(t=>((e-t)%12+12)%12===1))continue;tones.push(e)}
  return{root:r%12,tones};
}
function chordName(c){
  const t=c.tones,p=t.map(x=>x%12),m3=p.includes(3),b5=p.includes(6)&&!p.includes(7),M7=p.includes(11);
  let q=m3?(b5?'m7b5':'m7'):(M7?'maj7':'7');
  if(t.includes(14)&&!b5)q=q.replace('7','9');
  const ex={17:'11',18:'#11',20:'b13',21:'13'};let add=t.filter(x=>ex[x]).map(x=>ex[x]);
  if(q==='m9'&&add[0]==='11'){q='m11';add=add.slice(1)}
  return nm(c.root)+q+(add.length?'('+add.join(',')+')':'');
}
let prev=null;
const avg=a=>a.reduce((x,y)=>x+y,0)/a.length;
function voiceChord(c){
  let pcs=c.tones.map(t=>(c.root+t)%12);
  if(st.color>0)pcs=pcs.filter(p=>p!==c.root);
  pcs=[...new Set(pcs)].sort((a,b)=>a-b);
  const n=pcs.length,cands=[];
  for(let r=0;r<n;r++){
    const o=[...pcs.slice(r),...pcs.slice(0,r)];
    for(let b=50;b<=64;b++){
      if(b%12!==o[0])continue;
      const v=[b];for(let i=1;i<n;i++){let x=v[i-1]+1;while(x%12!==o[i])x++;v.push(x)}
      cands.push(v);
      if(n>=4){const d=[...v];d[n-2]-=12;d.sort((a,b)=>a-b);if(d[0]>=45)cands.push(d)}
    }
  }
  let best=cands[0],bs=1e9;
  for(const v of cands){
    if(v[v.length-1]>80)continue;
    let s=Math.abs(avg(v)-62)*.2;
    if(prev)for(const x of v)s+=Math.min(...prev.map(p=>Math.abs(p-x)));
    else s+=Math.abs(avg(v)-62);
    if(s<bs){bs=s;best=v}
  }
  prev=best;return best;
}
const melNote=d=>72+semi(d)-(st.key>6?12:0);
const MK=['dorian','lydian','mixo','aeolian','phryg'],RUN=[0,3,4,1,6,5,2,0,0,4,2,6];
const out=[];
MK.forEach((m,mi)=>{for(let k=0;k<12;k++)for(let c=0;c<3;c++){
  st.mode=m;st.key=k;st.color=c;prev=null;
  for(const d of RUN){const ch=chordFor(d),v=voiceChord(ch);out.push(`${mi} ${k} ${c} ${d} ${chordName(ch)} ${v.join(' ')}`)}
  out.push('mel '+[...Array(15)].map((_,d)=>melNote(d)).join(' '));
}});
console.log(out.join('\n'));
