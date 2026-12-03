#pragma once

#include <string_view>

// Geometry adapted from Chromium b859317 NTP/searchbox/most_visited, Copyright
// 2024,2026 The Chromium Authors. BSD: docs/governance/licenses/CHROMIUM-UI-LICENSE.txt.
namespace new_tab_page {
inline constexpr std::string_view origin = "browser://newtab";
inline constexpr std::string_view url = "browser://newtab/";
constexpr bool public_asset(std::string_view target) {
  return target == "browser://newtab/app.js" || target == "browser://newtab/style.css" ||
         target == "browser://newtab/search.svg" || target == "browser://newtab/globe.svg";
}
constexpr bool allowed(std::string_view method,
                       std::string_view target,
                       std::string_view request_origin,
                       bool main_frame,
                       bool owned,
                       std::string_view document) {
  if (!owned)
    return false;
  // Public files carry no profile data and may precede the main-frame commit.
  if (method == "GET" && public_asset(target))
    return true;
  if (!main_frame)
    return false;
  if (target == url)
    return method == "GET";
  if (document != url)
    return false;
  if (method == "GET")
    return target == "browser://newtab/state.json";
  return method == "POST" && request_origin == origin &&
         (target == "browser://newtab/focus" || target == "browser://newtab/save" ||
          target == "browser://newtab/suggest" || target == "browser://newtab/navigate" ||
          target == "browser://newtab/remove" || target == "browser://newtab/reorder");
}
inline constexpr char agent_html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="dark">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="color-scheme" content="dark">
<title>에이전트 탭</title>
<link rel="stylesheet" href="/style.css">
<main class="private-page">
  <header>
    <h1>에이전트 창</h1>
    <p>PROFILE_NOTE</p>
  </header>
</main></html>)HTML";
inline constexpr char private_html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="dark" data-cookies="COOKIE_MODE"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>새 시크릿 탭</title>
<link rel="stylesheet" href="/style.css">
<main class="private-page">
  <header>
    <div class="private-mark" aria-hidden="true"><span class="icon">&#xe72e;</span></div>
    <h1>시크릿 모드로 전환됨</h1>
  </header>
  <p>이 기기를 사용하는 다른 사용자가 내 활동을 볼 수 없으므로 비공개로 탐색할 수 있습니다.
  방문하는 웹사이트와 해당 웹사이트에서 사용하는 서비스에서 데이터를 수집하는 방식은 변경되지 않습니다.
  다운로드한 파일은 기기에 남습니다.</p>
  <div class="privacy-details">
    <section>
      <h2>Cytochrome에 저장되지 않는 항목</h2>
      <ul>
        <li>방문 기록</li>
        <li>쿠키 및 사이트 데이터</li>
        <li>양식에 입력된 정보</li>
      </ul>
    </section>
    <section>
      <h2>내 활동 내역을 확인할 수도 있는 주체</h2>
      <ul>
        <li>방문한 웹사이트</li>
        <li>고용주 또는 학교</li>
        <li>인터넷 서비스 제공업체</li>
      </ul>
    </section>
  </div>
  <section class="cookie-note cookies-blocked">
    <h2><span class="icon" aria-hidden="true">&#xe946;</span>서드 파티 쿠키가 차단되었습니다</h2>
    <p>시크릿 모드에서는 사이트가 서드 파티 쿠키를 사용할 수 없습니다. 사이트가 제대로 작동하지 않으면 Cytochrome 메뉴에서 이 시크릿 세션의 차단을 해제할 수 있습니다.</p>
  </section>
  <section class="cookie-note cookies-allowed">
    <h2><span class="icon" aria-hidden="true">&#xe946;</span>서드 파티 쿠키가 허용되었습니다</h2>
    <p>이 시크릿 세션에서는 사이트가 서드 파티 쿠키를 사용할 수 있습니다. Cytochrome 메뉴에서 다시 차단할 수 있습니다.</p>
  </section>
  <section class="cookie-note cookies-unavailable">
    <h2><span class="icon" aria-hidden="true">&#xe946;</span>서드 파티 쿠키</h2>
    <p>시크릿 모드에서도 사이트는 서드 파티 쿠키를 사용할 수 있습니다. 시크릿 창을 모두 닫으면 쿠키와 사이트 데이터가 삭제됩니다.</p>
  </section>
</main></html>)HTML";
inline constexpr char private_css[] = R"CSS(
.private-page {
  inline-size: min(calc(100% - 40px), 600px);
  margin-inline: auto;
  padding-block: clamp(24px, 8.8dvh, 66px) 32px;
  line-height: 1.42;
}
.private-page header { text-align: center; }
.private-mark {
  display: grid;
  place-items: center;
  inline-size: 120px;
  aspect-ratio: 1;
  margin-inline: auto;
  border-radius: 50%;
  background: var(--ink);
}
.private-mark .icon { font-size: 50px; color: var(--page); }
.private-page h1 { font-size: 22px; font-weight: 400; margin: 24px 0 26px; }
.private-page p { margin: 0; }
.privacy-details {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(100%, 240px), 1fr));
  gap: 16px 30px;
  margin-block: 26px 24px;
}
.private-page h2 { font-size: 1em; font-weight: 400; margin: 0 0 4px; }
.privacy-details ul { margin: 0; padding-inline-start: 16px; }
.cookie-note { display: none; border-radius: 4px; background: var(--panel); padding: 14px 20px; }
[data-cookies=blocked] .cookies-blocked,
[data-cookies=allowed] .cookies-allowed,
[data-cookies=unavailable] .cookies-unavailable { display: block; }
.cookie-note h2 { display: flex; align-items: center; gap: 12px; margin-block-end: 8px; }
@media (max-width: 720px), (max-height: 480px) {
  .private-mark { inline-size: 72px; }
  .private-mark .icon { font-size: 30px; }
}
)CSS";
inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>새 탭</title><link rel="stylesheet" href="/style.css">
<button type="button" id="apps-button" popovertarget="google-apps" aria-label="Google 앱" title="Google 앱"><span aria-hidden="true"></span></button>
<nav id="google-apps" popover="auto" aria-label="Google 앱">
<a href="https://mail.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/ui/v1/icons/mail/rfr/gmail.ico">Gmail</a>
<a href="https://drive.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/images/branding/product/1x/drive_2020q4_48dp.png">Drive</a>
<a href="https://www.youtube.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://www.youtube.com/s/desktop/c52980d1/img/favicon_48x48.png">YouTube</a>
<a href="https://gemini.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://www.gstatic.com/lamda/images/gemini_sparkle_4g_512_lt_f94943af3be039176192d.png">Gemini</a>
<a href="https://sheets.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/docs/spreadsheets/favicon3.ico">Sheets</a>
<a href="https://docs.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/docs/documents/images/kix-favicon-2023q4.ico">Docs</a>
<a href="https://slides.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/docs/presentations/images/favicon-2023q4.ico">Slides</a>
<a href="https://forms.google.com/" target="_blank" rel="noopener noreferrer"><img alt="" referrerpolicy="no-referrer" data-src="https://ssl.gstatic.com/docs/spreadsheets/forms/favicon_qp2.png">Forms</a>
</nav>
<main aria-label="새 탭"><section class="content" aria-label="검색 및 바로가기">
<div id="realbox"><form id="search" role="search"><span class="symbol search-icon" aria-hidden="true"></span><input id="query" type="text" role="combobox" aria-label="검색어 또는 주소 입력" placeholder="검색어 또는 주소 입력" autocomplete="off" spellcheck="false" maxlength="4096" aria-autocomplete="list" aria-controls="suggestions" aria-expanded="false"></form><div id="suggestions" role="listbox" aria-label="추천 검색어" hidden></div><p id="search-status" role="status" aria-live="polite"></p></div>
<div id="shortcuts" aria-label="사이트 바로가기"></div><p id="status" role="status" aria-live="polite"></p>
<p id="shortcut-order-status" role="status"></p>
</section></main>
<div id="shortcut-menu" popover="auto" role="menu" aria-label="바로가기 옵션">
  <button type="button" role="menuitem" id="menu-edit">바로가기 수정</button>
  <button type="button" role="menuitem" id="menu-remove">삭제</button>
</div>
<dialog id="editor" aria-labelledby="dialog-title"><form id="edit-form">
<h2 id="dialog-title">바로가기 추가</h2><label for="name">이름</label><input id="name" required maxlength="128" autocomplete="off">
<label for="url">URL</label><input id="url" required maxlength="16384" inputmode="url" autocomplete="off" spellcheck="false">
<p id="error" role="alert"></p><div class="actions"><button type="button" id="remove" hidden>삭제</button><span></span><button type="button" id="cancel">취소</button><button id="done" type="submit" class="primary">완료</button></div>
</form></dialog><script src="/app.js" defer></script></html>)HTML";
inline constexpr char css[] = R"CSS(
*{box-sizing:border-box}html,body{margin:0;min-width:0;overflow-x:clip}
html{font:13px var(--font);background:var(--background);color:var(--ink)}body{min-height:100vh}
button,input{font:inherit;color:inherit}button{cursor:pointer}button:disabled{cursor:default;opacity:.55}
[hidden]{display:none!important}button:focus-visible,a:focus-visible,input:focus-visible{outline:2px solid var(--focus);outline-offset:2px}
#apps-button{position:absolute;inset-block-start:8px;inset-inline-end:12px;width:40px;height:40px;display:grid;place-items:center;border:0;border-radius:50%;background:transparent;z-index:2}
#apps-button:hover,body:has(#google-apps:popover-open) #apps-button{background:var(--hover)}
#apps-button span{width:18px;height:18px;background:radial-gradient(circle,currentColor 1.4px,transparent 1.7px) 0 0/6px 6px}
#google-apps{inset:56px 12px auto auto;margin:0;width:min(292px,calc(100vw - 24px));max-height:calc(100dvh - 68px);padding:12px;overflow:auto;border:1px solid var(--border);border-radius:20px;background:var(--popup);color:var(--ink);box-shadow:0 4px 16px var(--shadow)}
#google-apps:popover-open{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:4px}
#google-apps a{display:grid;justify-items:center;align-content:center;gap:8px;min-height:72px;border-radius:12px;color:inherit;text-decoration:none}
#google-apps a:hover{background:var(--hover)}
#google-apps img{width:30px;height:30px;object-fit:contain}
@media(forced-colors:active){#apps-button span{forced-color-adjust:none;color:ButtonText}}
main{min-height:100vh;padding:clamp(72px,24vh,200px) 16px 32px;display:flex;justify-content:center}
.content{width:100%;max-width:768px;min-width:0}
#realbox{position:relative;width:100%;max-width:337px;margin:auto;border-radius:24px;background:var(--field);box-shadow:0 2px 6px var(--shadow);z-index:1}
#search{height:48px;display:flex;align-items:center;gap:16px;padding:0 20px;color:var(--muted);border-radius:24px}
#realbox:hover,#realbox:focus-within{background:var(--popup)}
#query{font-size:16px;color:var(--ink);height:48px;border:0;padding:0;background:transparent;border-radius:0;outline:none;flex:1}
#query::placeholder{color:var(--muted)}#query:focus-visible{outline:none}
#realbox:has(#query:focus-visible){outline:2px solid var(--focus);outline-offset:2px}
#suggestions{padding:0 0 12px;border-radius:0 0 24px 24px;max-height:min(360px,45vh);overflow-y:auto}
.suggestion{display:flex;align-items:center;gap:16px;padding:8px 20px;min-height:44px;cursor:pointer}
.suggestion[aria-selected=true]{background:var(--hover)}.suggestion .text{min-width:0;flex:1}.suggestion .primary,.suggestion .secondary{display:block;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.suggestion .secondary{color:var(--muted);font-size:12px;margin-top:2px}
#search-status{position:absolute;top:100%;margin:4px 0;color:var(--error)}#search-status:empty{display:none}
.symbol{display:block;width:24px;height:24px;background:currentColor;mask:url('/globe.svg') center/24px no-repeat;flex:none}
.search-icon{mask-image:url('/search.svg');width:20px;height:20px;mask-size:20px}
#shortcuts{display:flex;position:relative;justify-content:center;flex-wrap:wrap;margin:16px auto 0;max-width:100%;gap:0}
.tile{width:96px;height:112px;position:relative;border-radius:4px;flex:none}
.tile:hover,.tile:focus-within{background:var(--tile-hover)}
.tile.dragging{z-index:1;background:var(--tile-hover);pointer-events:none}
.tile[data-id]>a{user-select:none}
#shortcut-order-status{position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap}
.tile>a,.tile>.add{display:flex;flex-direction:column;align-items:center;width:100%;height:100%;border:0;border-radius:4px;background:transparent;color:var(--ink);text-decoration:none;padding:0}
.circle{width:48px;height:48px;border-radius:50%;background:var(--tile);display:flex;align-items:center;justify-content:center;margin-top:16px;flex:none;color:var(--muted)}
.circle img{width:24px;height:24px;object-fit:contain}.plus{font-size:27px;font-weight:400;line-height:1}
.label{height:32px;line-height:32px;margin-top:4px;padding:0 8px;max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.more{position:absolute;top:4px;right:4px;border:0;border-radius:50%;width:24px;height:24px;background:transparent;color:var(--muted);font-size:19px;line-height:20px;opacity:0}
.tile:hover .more,.tile:focus-within .more{opacity:1}.more:hover{background:var(--hover)}
#status{margin:8px 0 0;text-align:center;min-height:18px;color:var(--muted)}
#status:empty{display:none}
#shortcut-menu{position:fixed;margin:0;padding:8px 0;width:min(176px,calc(100vw - 16px));max-height:calc(100vh - 16px);overflow:auto;background:var(--popup);color:var(--ink);border:1px solid var(--border);border-radius:12px;box-shadow:0 2px 6px var(--shadow)}
#shortcut-menu button{display:block;width:100%;height:36px;text-align:start;padding:0 16px;white-space:nowrap;background:transparent;border:0}
#shortcut-menu button:hover{background:var(--hover)}
dialog{width:min(400px,calc(100vw - 32px));max-height:calc(100vh - 32px);overflow:auto;border:1px solid var(--border);border-radius:12px;background:var(--popup);color:var(--ink);padding:24px;box-shadow:0 8px 24px var(--shadow)}
dialog::backdrop{background:var(--scrim)}h2{font-size:16px;font-weight:500;margin:0 0 22px}label{display:block;color:var(--muted);font-size:12px;margin:16px 0 8px}
input{display:block;width:100%;min-width:0;background:var(--field);border:1px solid var(--border);border-radius:4px;height:36px;padding:0 10px}
.actions{display:flex;align-items:center;flex-wrap:wrap;gap:8px;margin-top:24px}.actions>span{flex:1}.actions button{white-space:nowrap;border:1px solid var(--border);background:transparent;border-radius:20px;padding:8px 16px}
.actions button:hover{background:var(--hover)}.actions .primary{background:var(--focus);border-color:var(--focus);color:var(--on-focus)}#error{color:var(--error);min-height:16px;margin:8px 0;font-size:12px}
@media(min-width:560px){#realbox{max-width:449px}}@media(min-width:672px){#realbox{max-width:561px}}
@media(max-height:480px){main{padding-top:48px}}
@media(forced-colors:active){button,input,.tile,dialog{border:1px solid ButtonText}.symbol{background:ButtonText}}
)CSS";
inline constexpr char js[] = R"JS(
'use strict';
const $=s=>document.querySelector(s),grid=$('#shortcuts'),status=$('#status'),dialog=$('#editor'),menu=$('#shortcut-menu');
const apps = $('#google-apps');
function loadAppIcons() {
  for (const icon of apps.querySelectorAll('img[data-src]')) {
    icon.src = icon.dataset.src;
    delete icon.dataset.src;
  }
}
apps.addEventListener('beforetoggle', event => {
  if (event.newState === 'open') loadAppIcons();
});
if (apps.matches(':popover-open')) loadAppIcons();
let state={items:[],revision:-1},editing=0,lastFocus=null,menuItem=null,busy=false,refreshing;
let drag=null,suppressClick=false,changeError='';
const reducedMotion=matchMedia('(prefers-reduced-motion: reduce)');
const shortcutTiles=()=>Array.from(grid.querySelectorAll('.tile[data-id]'));
async function api(path,data){const r=await fetch('/'+path,data===undefined?{}:{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)});if(!r.ok)throw Error(await r.text());return r.json();}
function message(e){status.textContent=e.message||'바로가기를 불러오지 못했습니다.';}
function edit(item,focus){editing=item?.id||0;lastFocus=focus;$('#dialog-title').textContent=editing?'바로가기 수정':'바로가기 추가';$('#name').value=item?.title||'';$('#url').value=item?.url||'';$('#remove').hidden=!editing;$('#error').textContent='';dialog.showModal();$('#name').focus();}
function finish(){if(dialog.open)dialog.close();if(menu.matches(':popover-open'))menu.hidePopover();if(lastFocus?.isConnected)lastFocus.focus();else $('#query').focus();}
function positionMenu(button){
 const anchor=button.getBoundingClientRect(),size=menu.getBoundingClientRect(),margin=8;
 const top=anchor.bottom+4+size.height<=innerHeight-margin?anchor.bottom+4:anchor.top-size.height-4;
 menu.style.left=Math.max(margin,Math.min(innerWidth-size.width-margin,anchor.right-size.width))+'px';
 menu.style.top=Math.max(margin,Math.min(innerHeight-size.height-margin,top))+'px';
}
function options(item,button){
 menuItem=item;lastFocus=button;
 menu.showPopover();positionMenu(button);$('#menu-edit').focus();
}
window.addEventListener('resize',()=>{if(lastFocus?.isConnected&&menu.matches(':popover-open'))positionMenu(lastFocus);});
function draw(){
 const previous=document.activeElement?.dataset.key;grid.replaceChildren();
 for(const item of state.items){
  const tile=document.createElement('div');tile.className='tile';tile.dataset.id=item.id;
  const a=document.createElement('a');a.href=item.url;a.draggable=false;a.dataset.key='site-'+item.id;a.title=item.title+'\n'+item.url;
  a.setAttribute('aria-keyshortcuts','Control+Shift+ArrowLeft Control+Shift+ArrowRight');
  const circle=document.createElement('span');circle.className='circle';const fallback=document.createElement('span');fallback.className='symbol';fallback.setAttribute('aria-hidden','true');circle.append(fallback);
  if(item.icon){const image=document.createElement('img');image.alt='';image.draggable=false;image.src=item.icon;image.addEventListener('error',()=>{image.remove();fallback.hidden=false;});fallback.hidden=true;circle.append(image);}
  const label=document.createElement('span');label.className='label';label.textContent=item.title;a.append(circle,label);
  const more=document.createElement('button');more.type='button';more.className='more';more.textContent='⋮';more.dataset.key='edit-'+item.id;more.setAttribute('aria-label',item.title+' 옵션');more.setAttribute('aria-haspopup','menu');more.addEventListener('click',()=>options(item,more));
  tile.append(a,more);grid.append(tile);
 }
 if(state.items.length<10){const tile=document.createElement('div');tile.className='tile';const add=document.createElement('button');add.type='button';add.className='add';add.dataset.key='add';
 const circle=document.createElement('span');circle.className='circle plus';circle.textContent='+';circle.setAttribute('aria-hidden','true');const label=document.createElement('span');label.className='label';label.textContent='바로가기 추가';add.append(circle,label);add.addEventListener('click',()=>edit(null,add));tile.append(add);grid.append(tile);}
 if(previous)Array.from(grid.querySelectorAll('[data-key]')).find(e=>e.dataset.key===previous)?.focus();
}
async function loadShortcuts(){
 try{
  const next=await api('state.json');
  document.documentElement.dataset.theme=next.dark?'dark':'light';
  status.textContent=next.error?'바로가기를 저장하지 못했습니다. Ctrl+S로 다시 시도하세요.':changeError;
  if(!drag&&next.revision!==state.revision){
   const nodes=shortcutTiles();
   const unchanged=nodes.length===next.items.length&&next.items.every((item,index)=>{
    const old=state.items.find(row=>row.id===item.id);
    return Number(nodes[index].dataset.id)===item.id&&old?.url===item.url&&
           old.title===item.title&&old.icon===item.icon;
   });
   state=next;
   if(!unchanged||!grid.childElementCount)draw();
  }
 }catch(e){message(e);}
}
function refresh(){
 if(!drag)refreshing??=loadShortcuts().finally(()=>{refreshing=null;});
 return refreshing;
}
function slotAt(event){
 const box=grid.getBoundingClientRect(),x=event.clientX-box.left,y=event.clientY-box.top;
 return shortcutTiles().find(tile=>x>=tile.offsetLeft&&x<tile.offsetLeft+tile.offsetWidth&&
                                  y>=tile.offsetTop&&y<tile.offsetTop+tile.offsetHeight);
}
function animateOrder(update,skip){
 const tiles=shortcutTiles().filter(tile=>tile!==skip);
 const before=tiles.map(tile=>tile.getBoundingClientRect());
 for(const tile of tiles)for(const animation of tile.getAnimations())animation.cancel();
 update();
 if(reducedMotion.matches)return;
 tiles.forEach((tile,index)=>{
  const next=tile.getBoundingClientRect(),x=before[index].x-next.x,y=before[index].y-next.y;
  if(x||y)tile.animate([{transform:`translate(${x}px,${y}px)`},{transform:'none'}],
                        {duration:150,easing:'cubic-bezier(.2,0,0,1)'});
 });
}
async function saveOrder(tile,index,original){
 const id=Number(tile.dataset.id),target=state.items[index]?.id;
 if(!target||target===id)return;
 if(await change('reorder',{id,target}))
  $('#shortcut-order-status').textContent=`${tile.querySelector('.label').textContent}, ${index+1}번째`;
 else if(tile.isConnected)animateOrder(()=>grid.moveBefore(tile,original));
}
function endDrag(commit){
 if(!drag)return;
 const {tile,pointer,original,started}=drag;
 drag=null;
 if(!started)return;
 if(grid.hasPointerCapture(pointer))grid.releasePointerCapture(pointer);
 const index=shortcutTiles().indexOf(tile);
 animateOrder(()=>{
  tile.style.transform='';
  tile.classList.remove('dragging');
  if(!commit)grid.moveBefore(tile,original);
 });
 if(commit)saveOrder(tile,index,original);
}
grid.addEventListener('pointerdown',event=>{
 suppressClick=false;
 const tile=event.target.closest('a[data-key]')?.parentElement;
 if(!tile||!event.isPrimary||event.button!==0||event.pointerType==='touch'||drag?.started||busy)return;
 const bounds=tile.getBoundingClientRect();
 drag={tile,pointer:event.pointerId,startX:event.clientX,startY:event.clientY,
       grabX:event.clientX-bounds.x,grabY:event.clientY-bounds.y,original:tile.nextElementSibling,
       started:false};
});
window.addEventListener('pointermove',event=>{
 if(!drag||drag.pointer!==event.pointerId)return;
 if(!(event.buttons&1)){endDrag(false);return;}
 const {tile,grabX,grabY}=drag;
 if(!drag.started){
  if(Math.hypot(event.clientX-drag.startX,event.clientY-drag.startY)<5)return;
  for(const animation of tile.getAnimations())animation.cancel();
  grid.setPointerCapture(event.pointerId);
  tile.classList.add('dragging');
  drag.started=suppressClick=true;
 }
 const target=slotAt(event);
 if(target&&target!==tile){
  const after=Boolean(tile.compareDocumentPosition(target)&Node.DOCUMENT_POSITION_FOLLOWING);
  animateOrder(()=>grid.moveBefore(tile,after?target.nextElementSibling:target),tile);
 }
 const box=grid.getBoundingClientRect();
 tile.style.transform=`translate(${event.clientX-box.left-tile.offsetLeft-grabX}px,
                                  ${event.clientY-box.top-tile.offsetTop-grabY}px)`;
});
window.addEventListener('pointerup',event=>{
 if(drag?.pointer===event.pointerId)endDrag(Boolean(slotAt(event)));
});
grid.addEventListener('lostpointercapture',()=>endDrag(false));
window.addEventListener('pointercancel',event=>{if(drag?.pointer===event.pointerId)endDrag(false);});
window.addEventListener('blur',()=>{if(drag?.started)endDrag(false);});
grid.addEventListener('click',event=>{
 if(suppressClick&&event.detail){event.preventDefault();event.stopPropagation();suppressClick=false;}
},true);
window.addEventListener('keydown',event=>{
 if(drag?.started&&event.key==='Escape'){event.preventDefault();endDrag(false);}
});
grid.addEventListener('keydown',event=>{
 const tile=event.target.closest('a[data-key]')?.parentElement;
 if(!tile||busy||drag||!event.ctrlKey||!event.shiftKey||event.altKey||event.metaKey||
    !['ArrowLeft','ArrowRight'].includes(event.key))return;
 event.preventDefault();
 const tiles=shortcutTiles(),right=event.key==='ArrowRight';
 const index=tiles.indexOf(tile)+(right?1:-1),target=tiles[index],original=tile.nextElementSibling;
 if(!target)return;
 animateOrder(()=>grid.moveBefore(tile,right?target.nextElementSibling:target));
 saveOrder(tile,index,original);
});
const query=$('#query'),list=$('#suggestions');let sequence=0,selection=-1,results=[],queryTimer,composing=false;
function closeSuggestions(){clearTimeout(queryTimer);sequence++;list.hidden=true;query.setAttribute('aria-expanded','false');query.removeAttribute('aria-activedescendant');selection=-1;results=[];}
function highlight(index){selection=index;Array.from(list.children).forEach((row,i)=>row.setAttribute('aria-selected',String(i===index)));if(index>=0){query.setAttribute('aria-activedescendant','result-'+index);list.children[index]?.scrollIntoView({block:'nearest'});}else query.removeAttribute('aria-activedescendant');}
async function search(text){try{const response=await api('navigate',{text});if(!response)throw Error('페이지로 이동하지 못했습니다.');closeSuggestions();}catch(e){$('#search-status').textContent=e.message;}}
async function suggest(token,text){try{const data=await api('suggest',{text});if(token!==sequence||query.value!==text||document.activeElement!==query||composing)return;
 if(data.pending){queryTimer=setTimeout(()=>suggest(token,text),60);return;}results=data.items;selection=-1;list.replaceChildren();
 for(const [index,item] of results.entries()){const row=document.createElement('div');row.className='suggestion';row.id='result-'+index;row.setAttribute('role','option');row.setAttribute('aria-selected','false');
 const icon=document.createElement('span');icon.className='symbol'+(item.search?' search-icon':'');icon.setAttribute('aria-hidden','true');const textNode=document.createElement('span');textNode.className='text';const title=document.createElement('span');title.className='primary';title.textContent=item.search?item.text:(item.title||item.text);textNode.append(title);
 if(!item.search&&item.title){const url=document.createElement('span');url.className='secondary';url.textContent=item.text;textNode.append(url);}row.append(icon,textNode);row.addEventListener('pointermove',()=>highlight(index));row.addEventListener('pointerdown',e=>e.preventDefault());row.addEventListener('click',()=>search(item.text));list.append(row);}
 list.hidden=!results.length;query.setAttribute('aria-expanded',String(!!results.length));query.removeAttribute('aria-activedescendant');
 }catch(e){if(token===sequence){closeSuggestions();$('#search-status').textContent=e.message;}}}
function requestSuggestions(){closeSuggestions();$('#search-status').textContent='';if(!query.value.trim()||composing)return;const token=sequence,text=query.value;queryTimer=setTimeout(()=>suggest(token,text),80);}
query.addEventListener('input',requestSuggestions);query.addEventListener('focus',requestSuggestions);query.addEventListener('blur',closeSuggestions);
query.addEventListener('compositionstart',()=>{composing=true;closeSuggestions();});query.addEventListener('compositionend',()=>{composing=false;requestSuggestions();});
query.addEventListener('keydown',e=>{if(e.isComposing||composing)return;if(e.key==='Escape'){e.preventDefault();closeSuggestions();}else if((e.key==='ArrowDown'||e.key==='ArrowUp')&&results.length){e.preventDefault();highlight(e.key==='ArrowDown'?(selection+1)%results.length:(selection<=0?results.length:selection)-1);}});
$('#search').addEventListener('submit',e=>{e.preventDefault();if(!composing&&query.value.trim())search(selection>=0?results[selection].text:query.value);});
$('#search').addEventListener('click',()=>query.focus());window.addEventListener('pagehide',closeSuggestions);
$('#cancel').addEventListener('click',finish);dialog.addEventListener('cancel',e=>{e.preventDefault();finish();});
async function change(path,data){
 if(busy)return;
 busy=true;changeError='';
 $('#done').disabled=$('#remove').disabled=true;
 try{
  await api(path,data);
  if(dialog.open||menu.matches(':popover-open'))finish();
  await refreshing;
  await refresh();
  return true;
 }catch(e){
  if(dialog.open)$('#error').textContent=e.message;
  else{
   if(menu.matches(':popover-open'))finish();
   changeError=e.message;
   message(e);
  }
  return false;
 }finally{busy=false;$('#done').disabled=$('#remove').disabled=false;}
}
$('#edit-form').addEventListener('submit',e=>{e.preventDefault();if(e.target.reportValidity())change('save',{id:editing,title:$('#name').value.trim(),url:$('#url').value.trim()});});
$('#remove').addEventListener('click',()=>change('remove',{id:editing}));
$('#menu-edit').addEventListener('click',()=>{menu.hidePopover();edit(menuItem,lastFocus);});$('#menu-remove').addEventListener('click',()=>change('remove',{id:menuItem.id}));
menu.addEventListener('keydown',e=>{
 if(e.key==='ArrowDown'||e.key==='ArrowUp'){
  e.preventDefault();
  const actions=Array.from(menu.querySelectorAll('button:enabled'));
  const next=actions.indexOf(document.activeElement)+(e.key==='ArrowDown'?1:-1);
  actions[(next+actions.length)%actions.length].focus();
 }
 if(e.key==='Escape'){e.preventDefault();finish();}
});
refresh();setInterval(()=>{if(!document.hidden)refresh();},750);document.addEventListener('visibilitychange',()=>{if(!document.hidden)refresh();});
)JS";
inline constexpr char search_icon[] =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><g fill="none" stroke="black" stroke-width="2"><circle cx="10.5" cy="10.5" r="6.5"/><path d="m16 16 5 5"/></g></svg>)SVG";
inline constexpr char globe_icon[] =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><g fill="none" stroke="black" stroke-width="1.5"><circle cx="12" cy="12" r="9"/><ellipse cx="12" cy="12" rx="4" ry="9"/><path d="M3 12h18M5 7h14M5 17h14"/></g></svg>)SVG";
}  // namespace new_tab_page
