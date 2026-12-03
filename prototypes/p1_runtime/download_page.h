#pragma once

#include <string_view>

namespace download_page {
inline constexpr std::string_view origin = "browser://downloads";
inline constexpr std::string_view url = "browser://downloads/";
// No subframes, foreign Browsers, cross-origin writes or arbitrary internal paths.
constexpr bool allowed(std::string_view method,
                       std::string_view target,
                       std::string_view request_origin,
                       bool main_frame,
                       bool owned,
                       std::string_view document) {
  if (!main_frame || !owned)
    return false;
  if (target == url)
    return method == "GET";
  if (document != url)
    return false;
  if (target == "browser://downloads/state.json" || target == "browser://downloads/app.js" ||
      target == "browser://downloads/style.css")
    return method == "GET";
  return method == "POST" && request_origin == origin &&
         target.starts_with("browser://downloads/cancel/") && target.size() > 27 &&
         target.size() < 200;
}

inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>다운로드 기록</title><link rel="stylesheet" href="/style.css">
<header class="page-header"><div class="header-grid">
<h1 class="page-title"><span class="icon" aria-hidden="true">&#xe896;</span>다운로드 기록</h1>
<div class="search-field" role="search"><span class="icon" aria-hidden="true">&#xe721;</span>
<input id="search" type="search" aria-label="다운로드 기록 검색" placeholder="다운로드 기록 검색" autocomplete="off"></div>
</div></header>
<div class="page-grid"><main class="page-content">
<p id="notice" class="empty-state" role="status">다운로드 목록을 불러오는 중…</p>
<div id="items" aria-label="다운로드 기록"></div></main></div>
<script src="/app.js" defer></script></html>)HTML";

inline constexpr char css[] = R"CSS(
.download-day { margin: 0 0 26px; }
.download-date { margin: 0 0 10px; font-size: 14px; font-weight: 500; color: var(--muted); }
.download-card {
  display: flex;
  align-items: center;
  gap: 17px;
  padding: 15px 18px;
  margin-bottom: 10px;
  min-height: 72px;
}
.file { flex: none; width: 28px; height: 28px; color: var(--accent); }
.detail { min-width: 0; flex: 1; }
.name { font-weight: 600; overflow-wrap: anywhere; }
.status { font-size: 12px; margin-top: 3px; color: var(--muted); overflow-wrap: anywhere; }
progress { display: block; width: 100%; height: 4px; margin-top: 9px; accent-color: var(--accent); }
#notice:empty { display: none; }
@media (max-width: 720px) {
  .download-card { gap: 10px; padding-inline: 12px; }
}
)CSS";

inline constexpr char js[] = R"JS(
'use strict';
let busy=false;
const notice=document.querySelector('#notice'),list=document.querySelector('#items'),search=document.querySelector('#search');
const rows=new Map(),days=new Map();
const dateLabel=new Intl.DateTimeFormat('ko-KR',{dateStyle:'long'});
function dateKey(started){return started ? new Date(started).setHours(0,0,0,0) : 0;}
function dayGroup(key){
  const section=document.createElement('section');section.className='download-day';
  const heading=document.createElement('h2');heading.className='download-date';
  const now=new Date(),today=now.setHours(0,0,0,0),yesterday=now.setDate(now.getDate()-1);
  heading.textContent=!key?'날짜 없음':key===today?'오늘':key===yesterday?'어제':dateLabel.format(key);
  const content=document.createElement('div');section.append(heading,content);
  return {section,content};
}
function filter(){
  const query=search.value.toLocaleLowerCase().trim();let visible=0;
  for(const view of rows.values()){
    view.row.hidden=!view.search.includes(query);if(!view.row.hidden)visible++;
  }
  for(const day of days.values())day.section.hidden=!day.content.querySelector('article:not([hidden])');
  notice.textContent=visible?'':query?'검색결과가 없습니다.':'다운로드한 파일이 여기에 표시됩니다.';
}
function createRow(item){
  const row=document.createElement('article');row.className='card download-card';row.tabIndex=-1;
  // Copyright 2026 The Chromium Authors. BSD: CHROMIUM-UI-LICENSE.txt; pinned draft.icon.
  const icon=document.createElementNS('http://www.w3.org/2000/svg','svg');
  icon.setAttribute('viewBox','0 0 24 24');icon.setAttribute('aria-hidden','true');icon.classList.add('file');
  const path=document.createElementNS('http://www.w3.org/2000/svg','path');path.setAttribute('fill','currentColor');
  path.setAttribute('d','M6 22c-.55 0-1.02-.19-1.41-.59A1.94 1.94 0 0 1 4 20V4c0-.55.2-1.02.59-1.41C4.98 2.2 5.45 2 6 2h7.18a1.96 1.96 0 0 1 1.4.57l4.85 4.85A1.96 1.96 0 0 1 20 8.82V20c0 .55-.19 1.02-.59 1.41-.39.39-.86.59-1.41.59ZM13 8V4H6v16h12V9h-4a.96.96 0 0 1-.71-.29A.96.96 0 0 1 13 8Z');
  icon.append(path);
  const detail=document.createElement('div');detail.className='detail';
  const name=document.createElement('div');name.className='name';
  const status=document.createElement('div');status.className='status';
  const progress=document.createElement('progress');progress.setAttribute('aria-label','다운로드 진행률');
  detail.append(name,status,progress);row.append(icon,detail);
  const cancel=document.createElement('button');cancel.className='action';cancel.textContent='취소';row.append(cancel);
  const view={row,name,status,progress,cancel,pending:false,search:''};
  cancel.addEventListener('click',async()=>{
    if(document.activeElement===cancel)row.focus();
    view.pending=true;cancel.disabled=true;
    try{const result=await fetch('/cancel/'+item.id,{method:'POST',credentials:'omit'});if(!result.ok)throw Error('cancel');}
    catch{notice.textContent='이 다운로드를 취소하지 못했습니다.';return;}
    finally{view.pending=false;cancel.disabled=false;}
    await refresh();
  });
  return view;
}
async function refresh(){
  if(busy||document.hidden)return;
  busy=true;
  try{
    const response=await fetch('/state.json',{cache:'no-store',credentials:'omit'});
    if(!response.ok)throw Error('unavailable');
    const appearance=response.headers.get('X-Cytochrome-Theme');
    if(appearance)document.documentElement.dataset.theme=appearance;
    const items=await response.json(),seen=new Set(),dayCounts=new Map();
    items.sort((a,b)=>b.started-a.started);
    for(const item of items){
      seen.add(item.id);let view=rows.get(item.id);
      if(!view){view=createRow(item);rows.set(item.id,view);}
      const key=dateKey(item.started);
      let day=days.get(key);
      if(!day){day=dayGroup(key);days.set(key,day);}
      if(!dayCounts.has(key)&&list.children[dayCounts.size]!==day.section)
        list.insertBefore(day.section,list.children[dayCounts.size]||null);
      const index=dayCounts.get(key)||0;
      dayCounts.set(key,index+1);
      if(view.name.textContent!==item.name)view.name.textContent=item.name;
      view.name.title=item.name;
      if(view.status.textContent!==item.status)view.status.textContent=item.status;
      view.row.setAttribute('aria-label',item.name);
      view.progress.hidden=!item.active;
      if(item.total>0){view.progress.max=item.total;view.progress.value=item.received;}
      else view.progress.removeAttribute('value');
      if(!item.cancel&&document.activeElement===view.cancel)view.row.focus();
      view.cancel.hidden=!item.cancel;view.cancel.disabled=view.pending;
      view.search=(item.name+' '+item.status).toLocaleLowerCase();
      if(day.content.children[index]!==view.row)day.content.insertBefore(view.row,day.content.children[index]||null);
    }
    for(const [id,view] of rows)if(!seen.has(id)){view.row.remove();rows.delete(id);}
    for(const [key,day] of days)if(!dayCounts.has(key)){day.section.remove();days.delete(key);}
    filter();
  }catch{notice.textContent='다운로드 정보를 불러오지 못했습니다.';}
  finally{busy=false;}
}
search.addEventListener('input',filter);
document.addEventListener('visibilitychange',refresh);refresh();setInterval(refresh,1000);
)JS";
}  // namespace download_page
