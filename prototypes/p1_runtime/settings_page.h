#pragma once

#include <string_view>

#include "core/navigation.h"

namespace settings_page {
inline constexpr std::string_view origin = "browser://settings";
inline constexpr std::string_view state = "browser://settings/state.json";
inline constexpr std::string_view set = "browser://settings/set";
inline constexpr std::string_view add = "browser://settings/login/add";
inline constexpr std::string_view remove = "browser://settings/login/remove";
inline constexpr std::string_view allow = "browser://settings/login/allow";
inline constexpr std::string_view script = "browser://settings/app.js";
inline constexpr std::string_view style = "browser://settings/style.css";
inline constexpr std::string_view site_request = "browser://settings/site-permissions/query";

constexpr bool allowed(std::string_view method,
                       std::string_view target,
                       std::string_view request_origin,
                       bool main_owned,
                       std::string_view document) {
  if (!main_owned)
    return false;
  if (method == "GET" && (browser::settings_document(target) || target == script || target == style))
    return true;
  if (!browser::settings_document(document))
    return false;
  if (method == "GET")
    return target == state;
  return method == "POST" && request_origin == origin &&
         (target == set || target == add || target == remove || target == allow);
}

inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>설정</title><link rel="stylesheet" href="/style.css">
<header class="page-header"><div class="header-grid">
<h1 class="page-title"><span class="icon" aria-hidden="true">&#xe713;</span>설정</h1>
<div class="search-field" role="search"><span class="icon" aria-hidden="true">&#xe721;</span>
<input id="search" type="search" aria-label="설정 검색" placeholder="설정 검색" autocomplete="off"></div>
</div></header>
<div class="page-grid"><nav aria-label="설정 범주">
<a href="#appearance" aria-current="location"><span class="icon" aria-hidden="true">&#xe790;</span>모양</a>
<a href="#tabs"><span class="icon" aria-hidden="true">&#xe7c4;</span>탭 및 창</a>
<a href="#search-tools"><span class="icon" aria-hidden="true">&#xe721;</span>검색과 찾기</a>
<a href="#logins"><span class="icon" aria-hidden="true">&#xe8d7;</span>자동 완성 및 비밀번호</a>
<a href="/site-permissions"><span class="icon" aria-hidden="true">&#xe72e;</span>사이트 설정</a>
<a href="#tools"><span class="icon" aria-hidden="true">&#xe756;</span>브라우저 도구</a>
</nav><main class="page-content">
<p id="status" role="status" aria-live="polite"></p><p id="empty" hidden>검색결과가 없습니다.</p>
<section id="appearance" aria-labelledby="appearance-title"><h2 id="appearance-title">모양</h2><div class="card">
<label class="row"><span>테마<small>브라우저와 설정 화면의 색상을 고릅니다.</small></span>
<select data-setting="theme"><option value="system">시스템 기본값</option><option value="light">라이트</option><option value="dark">다크</option></select></label>
<label class="row"><span>모션 줄이기<small>Windows에서 모션을 줄이도록 설정하면 자동으로 적용됩니다.</small></span><input data-setting="reduce-motion" type="checkbox"></label>
</div></section>
<section id="tabs" aria-labelledby="tabs-title" hidden><h2 id="tabs-title">탭 및 창</h2><div class="card">
<label class="row"><span>이 창의 탭 방향</span><select data-setting="tab-mode"><option value="horizontal">가로</option><option value="vertical">세로</option></select></label>
<label class="row"><span>세로 탭 목록 고정</span><input data-setting="pin-rail" type="checkbox"></label>
<label class="row"><span>분할 보기 버튼 고정</span><input data-setting="pin-split" type="checkbox"></label>
<label class="row" id="startup-row"><span>시작할 때</span><select data-setting="startup"><option value="launcher">런처 기본값</option><option value="restore">이전 창 복원</option><option value="manual">직접 복원</option></select></label>
</div></section>
<section id="search-tools" aria-labelledby="search-title" hidden><h2 id="search-title">검색과 찾기</h2><div class="card">
<label class="row"><span>주소창과 새 탭의 검색 엔진</span><select data-setting="search-engine"><option value="configured">기본 설정</option><option value="google">Google</option><option value="naver">네이버</option><option value="duckduckgo">DuckDuckGo</option></select></label>
<label class="row"><span>주소창 검색어 추천<small>검색어를 입력하는 동안 지원되는 검색엔진에 전송합니다.</small></span><input data-setting="search-suggestions" type="checkbox" role="switch"></label>
<label class="row"><span>페이지에서 찾을 때 대소문자 구분<small>새로 시작하는 찾기에 적용됩니다.</small></span><input data-setting="match-case" type="checkbox"></label>
</div></section>
<section id="logins" aria-labelledby="logins-title" hidden><h2 id="logins-title">자동 완성 및 비밀번호</h2><div class="card">
<label class="row"><span>비밀번호 저장 제안<small>로그인했다고 판단되면 저장 또는 업데이트를 제안합니다.</small></span><input data-setting="offer-login" type="checkbox"></label>
<label class="row"><span>저장한 로그인 채우기<small>웹사이트의 비밀번호 칸에서 계정을 선택할 수 있습니다.</small></span><input data-setting="fill" type="checkbox"></label>
<label class="row"><span>웹 양식 추천<small>이전에 입력한 값과 저장된 주소를 추천합니다. 로그인 칸에서는 저장된 계정 목록과 함께 표시될 수 있습니다.</small></span><input data-setting="form-suggestions" type="checkbox"></label>
<div class="row"><span>저장된 계정<small>이 프로필의 HTTPS 사이트별로 저장됩니다.</small></span><button id="add" type="button" class="action">로그인 추가</button></div>
<div id="logins-list" aria-label="저장한 로그인 목록"></div>
</div><div id="declined" hidden><h3>저장 여부를 묻지 않는 사이트</h3>
<div class="card" id="declined-list"></div></div></section>
<section id="tools" aria-labelledby="tools-title" hidden><h2 id="tools-title">브라우저 도구</h2><div class="card">
<a class="row jump" href="browser://downloads/" id="downloads-link"><span>다운로드<small>진행 중인 파일을 확인하거나 취소합니다.</small></span><span aria-hidden="true">›</span></a>
<a class="row jump" href="browser://newtab/"><span>새 탭 바로가기<small>자주 여는 사이트를 추가하고 관리합니다.</small></span><span aria-hidden="true">›</span></a>
</div></section>
<section id="site-permissions" aria-labelledby="site-title" hidden>
<h2 id="site-title">사이트 설정</h2>
<form id="site-form" aria-labelledby="site-title" class="card">
  <div class="row site-lookup"><div class="site-address"><label for="site-url">웹사이트 주소</label>
  <input id="site-url" type="url" placeholder="https://example.com" maxlength="2048" required></div>
  <button class="action" type="submit">열기</button></div>
</form>
<div id="site-details" class="card" hidden>
  <div class="row site-heading"><h3 id="site-name" tabindex="-1"></h3><div class="site-actions">
    <button class="action" id="choose-site" type="button" aria-controls="site-form">다른 사이트</button>
    <button class="action" id="reset-site" type="button">권한 재설정</button>
  </div></div>
  <div id="site-rows"></div>
</div>
</section>
</main></div>
<dialog id="editor" aria-labelledby="dialog-title"><form id="add-form">
<h2 id="dialog-title">로그인 추가</h2><label for="website">웹사이트</label>
<input id="website" type="url" inputmode="url" placeholder="https://example.com" maxlength="2048" required>
<small>다음 화면에서 사용자 이름과 비밀번호를 입력합니다.</small>
<div class="actions"><button type="button" id="cancel" class="action">취소</button><button type="submit" class="action primary">계속</button></div>
</form></dialog>
<dialog id="confirmation" aria-labelledby="confirm-title"><h2 id="confirm-title">저장된 로그인 삭제</h2>
<p id="confirm-detail"></p><div class="actions"><button id="keep" type="button" class="action">취소</button><button id="delete" type="button" class="action danger">삭제</button></div></dialog>
<script src="/app.js" defer></script></html>)HTML";

inline constexpr char css[] = R"CSS(
nav {
  align-self: start;
  position: sticky;
  top: calc(var(--header-height) + 10px);
  max-width: var(--rail);
  display: grid;
  gap: 3px;
  padding-block: 10px;
}
nav a, .jump { text-decoration: none; }
nav a {
  display: flex;
  align-items: center;
  gap: 16px;
  padding: 10px 14px;
  border-radius: 8px;
  white-space: nowrap;
}
nav a:hover, .jump:hover { background: var(--hover); }
nav a[aria-current] { color: var(--accent); background: var(--selected); }
nav a[aria-current] .icon { color: inherit; }
section { margin-block: 0 28px; }
h2 { margin: 0 0 12px; font-size: 16px; font-weight: 600; }
#declined h3 { margin: 22px 0 10px; font-size: 14px; font-weight: 600; }
.jump:last-child { border-radius: 0 0 var(--radius) var(--radius); }
small { display: block; margin-top: 3px; color: var(--muted); font-size: 12px; }
select, dialog input {
  background: var(--field);
  border: 1px solid var(--line);
  border-radius: 6px;
  padding: 5px 9px;
}
select { max-width: 51%; text-overflow: ellipsis; }
[data-private] nav a:not([href="/site-permissions"]) { display: none; }
[data-site-page] #appearance { display: none; }
.site-lookup { align-items: end; }
.site-address { display: grid; flex: 1; gap: 6px; min-width: 0; }
#site-url { width: 100%; background: var(--field); border: 1px solid var(--line);
  border-radius: 6px; padding: 8px 10px; }
#site-details { margin-top: 16px; }
#site-name { margin: 0; font-size: 15px; overflow-wrap: anywhere; }
.site-heading { flex-wrap: wrap; }
.site-actions { display: flex; flex-wrap: wrap; gap: 8px; }
#site-rows .row:first-child { border-top: 1px solid var(--line); }
#site-rows select { min-width: min(156px, 48%); }
input[type=checkbox] {
  appearance: none;
  display: grid;
  align-items: center;
  flex: none;
  width: 34px;
  height: 19px;
  margin: 0 3px;
  border: 1px solid var(--muted);
  border-radius: 14px;
  background: var(--field);
  cursor: pointer;
}
input[type=checkbox]::before {
  content: '';
  width: 11px;
  height: 11px;
  margin-inline: 3px;
  border-radius: 50%;
  background: var(--muted);
}
input[type=checkbox]:checked { border-color: var(--accent); background: var(--accent); }
input[type=checkbox]:checked::before { justify-self: end; background: var(--on-accent); }
#status:not([data-error]) {
  position: absolute;
  width: 1px;
  height: 1px;
  overflow: hidden;
  clip-path: inset(50%);
  white-space: nowrap;
}
#status[data-error] {
  color: var(--danger);
  margin: 0 0 14px;
}
.action.danger { color: var(--danger); }
.empty-list { color: var(--muted); margin: 0; padding: 10px 18px; }
dialog {
  width: min(420px, calc(100% - 28px));
  max-height: calc(100% - 28px);
  overflow-y: auto;
  border: 1px solid var(--line);
  border-radius: var(--radius);
  background: var(--panel);
  color: var(--ink);
  padding: 20px;
  box-shadow: 0 8px 32px var(--shadow);
}
dialog::backdrop { background: var(--scrim); }
dialog input { display: block; width: 100%; margin: 4px 0; }
dialog p { overflow-wrap: anywhere; }
.actions { display: flex; gap: 8px; justify-content: flex-end; margin-top: 16px; }
@media (max-width: 720px) {
  nav { position: static; max-width: none; display: flex; flex-wrap: wrap; }
  nav a { gap: 7px; padding: 6px 8px; }
  .page-content { padding-top: 12px; }
  .row { padding-inline: 12px; }
}
@media (max-width: 420px) {
  .row:has(> select) { align-items: stretch; flex-direction: column; gap: 6px; }
  .row > select { max-width: 100%; }
  .actions { flex-wrap: wrap; }
}
)CSS";

inline constexpr char js[] = R"JS(
'use strict';
const $=id=>document.getElementById(id);
const fields=[...document.querySelectorAll('[data-setting]')];
const sitePage=document.documentElement.hasAttribute('data-site-page');
const siteCategory='site-permissions';
const initialCategory=location.hash.slice(1);
let busy=false, data, removeId, category=sitePage ? siteCategory :
  document.querySelector('nav a[href="#'+CSS.escape(initialCategory)+'"]') ? initialCategory : 'appearance';
function notice(text,error=false){const el=$('status');el.textContent=text;el.toggleAttribute('data-error',error);}
async function api(path, body){
  const options={cache:'no-store',credentials:'omit'};
  if(body) Object.assign(options,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  const reply=await fetch(path,options);
  if(!reply.ok) throw Error((await reply.text())||'설정을 저장하지 못했습니다.');
  return reply.json();
}
function render(next){
  data=next;document.documentElement.dataset.theme=next.appearance;
  for(const field of fields){const v=next[field.dataset.setting];if(field.type==='checkbox')field.checked=v;else field.value=v;}
  $('startup-row').hidden=!next.launcher;$('downloads-link').hidden=!next.downloads;
  $('add').disabled=!next.vault;
  const list=$('logins-list');list.replaceChildren();
  for(const login of next.logins){
    const row=document.createElement('div');row.className='row';
    const details=document.createElement('span');details.textContent=login.site;
    const name=document.createElement('small');name.textContent=login.account;details.append(name);
    const remove=document.createElement('button');remove.type='button';remove.textContent='삭제';remove.className='action';
    remove.setAttribute('aria-label',login.site+' '+login.account+' 로그인 삭제');
    remove.addEventListener('click',()=>{removeId=login.id;$('confirm-detail').textContent=login.site+' · '+login.account;$('confirmation').showModal();});
    row.append(details,remove);list.append(row);
  }
  if(!list.childElementCount){const item=document.createElement('p');item.className='empty-list';item.textContent=next.vault?'저장한 로그인이 없습니다.':'이 프로필의 로그인 저장소를 열 수 없습니다.';list.append(item);}
  const declined=$('declined-list');declined.replaceChildren();
  $('declined').hidden=!next.declined.length;
  for(const site of next.declined){
    const row=document.createElement('div');row.className='row';
    const name=document.createElement('span');name.textContent=site;
    const allow=document.createElement('button');allow.className='action';allow.type='button';allow.textContent='다시 묻기';
    allow.setAttribute('aria-label',site+'에서 다시 묻기');
    allow.addEventListener('click',()=>change('/login/allow',{site}));
    row.append(name,allow);declined.append(row);
  }
  filter();
}
async function refresh(){if(!busy){try{render(await api('/state.json'));}catch{if(!data)notice('설정을 불러오지 못했습니다.',true);}}}
async function change(path,body){
  if(busy)return;busy=true;
  for(const field of fields)field.disabled=true;
  try{const response=await api(path,body);render(response);if(response.message)notice(response.message);}
  catch(error){if(data)render(data);notice(error.message,true);}
  finally{busy=false;for(const field of fields)field.disabled=false;}
}
for(const field of fields){field.disabled=true;field.addEventListener('change',()=>change('/set',{
  key:field.dataset.setting,value:field.type==='checkbox' ? field.checked : field.value
}));}
function filter(){
  const q=$('search').value.trim().toLocaleLowerCase();let shown=0;
  for(const link of document.querySelectorAll('nav a')){
    const linkCategory=link.hash ? link.hash.slice(1) : siteCategory;
    if(!q&&linkCategory===category)link.setAttribute('aria-current','location');
    else link.removeAttribute('aria-current');
  }
  for(const section of document.querySelectorAll('main section')){
    section.hidden=(sitePage!==(section.id===siteCategory)) ||
      (q ? !section.textContent.toLocaleLowerCase().includes(q) : section.id!==category);
    if(!section.hidden)shown++;
  }
  $('empty').hidden=shown>0;
}
$('search').addEventListener('input',filter);
for(const link of document.querySelectorAll('nav a[href^="#"]')){
  if(sitePage){link.setAttribute('href','/'+link.hash);continue;}
  link.addEventListener('click',event=>{
    event.preventDefault();$('search').value='';category=link.hash.slice(1);filter();
    window.scrollTo(0,0);
  });
}
$('add').addEventListener('click',()=>{$('website').value='';$('editor').showModal();$('website').focus();});
$('cancel').addEventListener('click',()=>$('editor').close());
$('keep').addEventListener('click',()=>$('confirmation').close());
$('delete').addEventListener('click',()=>{$('confirmation').close();change('/login/remove',{id:removeId});});
$('add-form').addEventListener('submit',event=>{event.preventDefault();const url=$('website').value;
  $('editor').close();change('/login/add',{site:url});});
if(sitePage){
  let site='', changing=false;
  const rows=$('site-rows');
  function renderPermissions(response){
    site=response.site;
    $('site-url').value=site;
    $('site-form').hidden=true;
    $('site-name').textContent=new URL(site).host;
    $('site-details').hidden=false;
    rows.replaceChildren();
    for(const permission of response.permissions){
      const row=document.createElement('div');row.className='row';
      const label=document.createElement('label');label.textContent=permission.title;
      const select=document.createElement('select');select.id='permission-'+permission.key;label.htmlFor=select.id;
      const defaultLabel={allow:'허용',block:'차단',ask:'요청'}[permission.defaultValue];
      select.add(new Option('기본값 ('+defaultLabel+')','default'));
      if(permission.defaultValue!=='allow')select.add(new Option('허용','allow'));
      if(permission.defaultValue!=='block')select.add(new Option('차단','block'));
      select.value=permission.value;
      select.addEventListener('change',()=>update('set',site,permission.key,select.value,select));
      row.append(label,select);rows.append(row);
    }
  }
  async function update(operation,address,permission,value,control){
    if(changing)return;
    changing=true;
    const focused=control?.id;
    const previous=control?.dataset.saved;
    const controls=[...$('site-form').elements,$('reset-site'),...rows.querySelectorAll('select')];
    for(const element of controls)element.disabled=true;
    try{
      const response=await api('/site-permissions/query',{operation,site:address,permission,value});
      if(operation==='set'){
        control.value=response.permissions.find(row=>row.key===permission).value;
        control.dataset.saved=control.value;
      }else{
        renderPermissions(response);
        if(operation==='read')history.replaceState(null,'','#site='+encodeURIComponent(site));
        for(const select of rows.querySelectorAll('select'))select.dataset.saved=select.value;
      }
      notice(operation==='reset'?'권한을 재설정했습니다.':'');
    }catch(error){
      if(control&&previous!==undefined)control.value=previous;
      notice(error.message,true);
    }finally{
      for(const element of controls)element.disabled=false;
      changing=false;
      if(focused&&document.hasFocus())$(focused)?.focus();
    }
  }
  $('site-form').addEventListener('submit',event=>{
    event.preventDefault();update('read',$('site-url').value).then(()=>{
      if($('site-form').hidden)$('site-name').focus();
    });
  });
  $('choose-site').addEventListener('click',()=>{
    $('site-form').hidden=false;
    $('site-url').focus();
    $('site-url').select();
  });
  $('reset-site').addEventListener('click',()=>update('reset',site));
  filter();
  const requested=new URLSearchParams(location.hash.slice(1)).get('site');
  if(requested){$('site-url').value=requested;update('read',requested);}
}else{
  document.addEventListener('visibilitychange',()=>{if(!document.hidden)refresh();});
  refresh().then(()=>{if(data)for(const field of fields)field.disabled=false;});
}
)JS";
}  // namespace settings_page
