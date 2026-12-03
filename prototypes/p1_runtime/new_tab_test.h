#pragma once

// Runs only through the existing explicit --split-v1-test diagnostic control.
namespace new_tab_test {
inline constexpr char metrics[] = R"JS((()=>{
 const b=document.querySelector('#search')?.getBoundingClientRect();
 const t=document.querySelector('.tile')?.getBoundingClientRect();
 const c=document.querySelector('.circle')?.getBoundingClientRect();
 console.log('P1_PROBE '+JSON.stringify({newtab:true,innerWidth,innerHeight,
 search_width:b?.width||0,search_height:b?.height||0,search_y:b?.y||0,
 tile_width:t?.width||0,tile_height:t?.height||0,circle_width:c?.width||0,
 items:document.querySelectorAll('.tile a').length,
 no_overflow:document.documentElement.scrollWidth<=innerWidth,
 center_ok:!!b&&Math.abs(b.x+b.width/2-innerWidth/2)<1,
 fallback:!!document.querySelector('.circle .symbol'),
 dialog_open:!!document.querySelector('dialog')?.open}));
})())JS";
inline constexpr char check[] = R"JS((async()=>{
 let checks=0;const assert=(v,m)=>{if(!v)throw Error(m);checks++;};
 const pause=ms=>new Promise(r=>setTimeout(r,ms));
 async function call(path,data){return fetch('/'+path,data===undefined?{}:{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)});}
 async function state(){const r=await call('state.json');assert(r.ok,'state');return r.json();}
 try{
  let s=await state();assert(s.items.length===0,'dedicated profile starts empty');
  const q=document.querySelector('#query');assert(q?.tagName==='INPUT','real editable input');q.focus();q.value='example';q.dispatchEvent(new Event('input',{bubbles:true}));
  let suggestions;for(let i=0;i<60;i++){const r=await call('suggest',{text:'example'});assert(r.ok,'local suggestions');suggestions=await r.json();if(!suggestions.pending)break;await pause(60);}
  assert(Array.isArray(suggestions.items)&&suggestions.items.length<=8,'bounded suggestions');
  let local;for(let i=0;i<60;i++){local=await(await call('suggest',{text:'127.0.0.1'})).json();if(!local.pending)break;await pause(60);}assert(local.items.some(r=>r.history),'same-profile history source');
  for(const text of ['javascript:alert(1)','file:///x','x'.repeat(4097)])assert((await call('suggest',{text})).status===400,'suggestion boundary');
  await pause(300);assert(document.activeElement===q&&q.value==='example','focus and input retained');
  if(!document.querySelector('#suggestions').hidden){q.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowDown',bubbles:true}));assert(!!q.getAttribute('aria-activedescendant'),'arrow selection');}
  q.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}));assert(document.querySelector('#suggestions').hidden&&document.activeElement===q,'escape retains caret');
  for(const url of ['javascript:alert(1)','file:///x','https://user:pass@example.com/','browser://downloads/'])assert((await call('save',{id:0,title:'Bad',url})).status===400,'scheme/credentials');
  assert((await call('save',{id:0,title:'',url:'https://example.com/'})).status===400,'empty name');
  const hostile='<img src=x onerror="window.ntpInjected=true">';
  assert((await call('save',{id:0,title:hostile,url:'https://example.com/'})).ok,'add');
  s=await state();const id=s.items[0].id;assert(id>0&&s.items.length===1,'one id');
  await pause(1000);assert(document.querySelector('.label').textContent===hostile&&!window.ntpInjected&&!document.querySelector('.label img'),'text only');
  assert((await call('save',{id,title:'Edited',url:'https://example.org/'})).ok,'edit');
  s=await state();assert(s.items.length===1&&s.items[0].id===id&&s.items[0].url==='https://example.org/','edit same id');
  assert((await call('remove',{id})).ok,'remove');assert((await state()).items.length===0,'removed');
  assert((await call('remove',{id})).status===404,'stale id');
  for(let i=0;i<10;i++)assert((await call('save',{id:0,title:'Site '+i,url:'https://example.com/'+i})).ok,'ten entries');
  assert((await call('save',{id:0,title:'Eleven',url:'https://example.com/11'})).status===409,'limit');
  await pause(900);assert(document.querySelectorAll('.tile a').length===10&&!document.querySelector('.add'),'ten tile grid');
  s=await state();for(const item of s.items)assert((await call('remove',{id:item.id})).ok,'clear synthetic entries');
  assert((await call('save',{id:0,title:'Persisted',url:'https://example.com/'})).ok,'restart fixture');
  for(let i=0;i<60;i++){s=await state();if(!s.saving)break;await pause(100);}
  assert(!s.saving&&!s.error,'disk queue drained');
  assert((await call('unknown')).status===403,'unknown path');
  let blocked=false;try{await fetch('https://example.com/');}catch(e){blocked=true;}assert(blocked,'CSP foreign connect');
  await pause(900);document.querySelector('.add').click();assert(document.querySelector('dialog').open,'add dialog');
  document.querySelector('#cancel').click();assert(!document.querySelector('dialog').open,'cancel');
  document.querySelector('.more').click();assert(document.querySelector('#shortcut-menu').matches(':popover-open'),'menu');
  document.querySelector('#menu-edit').click();assert(document.querySelector('#name').value==='Persisted','edit dialog');
  document.querySelector('#cancel').click();
  console.log('P1_PROBE '+JSON.stringify({newtab:true,checks,passed:true}));
 }catch(e){console.error('NTP_TEST '+e.message);console.log('P1_PROBE '+JSON.stringify({newtab:true,checks,passed:false}));}
})())JS";
inline constexpr char external[] = R"JS((async()=>{
 let blocked=0;for(const path of ['state.json','save'])try{
 const r=await fetch('browser://newtab/'+path,path==='save'?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id:0,title:'Foreign',url:'https://example.com/'})}:{});
 if(!r.ok)blocked++;
 }catch(e){blocked++;}
 console.log('P1_PROBE '+JSON.stringify({newtab:true,checks:blocked,passed:blocked===2}));
})())JS";
}  // namespace new_tab_test
