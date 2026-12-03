#pragma once

#include "core/navigation.h"

namespace user_scripts_page {
inline constexpr std::string_view origin = "browser://userscripts";
inline constexpr std::string_view style = "browser://userscripts/style.css";
inline constexpr std::string_view script = "browser://userscripts/app.js";
inline constexpr std::string_view state = "browser://userscripts/state.json";
inline constexpr std::string_view save = "browser://userscripts/save";
inline constexpr std::string_view remove = "browser://userscripts/remove";

inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>사용자 스크립트</title><link rel="stylesheet" href="/style.css">
<header class="page-header"><div class="header-grid">
<h1 class="page-title"><span class="icon" aria-hidden="true">&#xe943;</span>사용자 스크립트</h1>
<div class="search-field" role="search"><span class="icon" aria-hidden="true">&#xe721;</span>
<input id="search" type="search" aria-label="스크립트 검색" placeholder="스크립트 검색" autocomplete="off" disabled></div>
</div></header>
<div class="page-grid"><main class="page-content">
<div class="section-heading"><h2 id="list-title">저장된 스크립트</h2><button class="action" id="new" type="button" disabled>스크립트 추가</button></div>
<ul id="list" class="card" aria-labelledby="list-title" hidden></ul>
<p id="notice" class="empty-state" role="status" hidden></p>
<p id="status" role="status"></p>
<form class="card" id="edit" action="/save" method="post" aria-labelledby="edit-title" hidden>
<h2 id="edit-title"></h2>
<label for="name">이름</label><input id="name" name="name" maxlength="80" required>
<label for="pattern">주소 패턴</label><input id="pattern" name="pattern" placeholder="https://example.com/*" aria-describedby="pattern-help" maxlength="2048" required>
<small id="pattern-help">정확한 주소를 입력하거나 끝에 *를 붙여 하위 경로에 적용하세요.</small>
<label for="timing">실행 시점</label><select id="timing" name="timing">
<option value="0">문서 시작</option><option value="1">문서 구성 완료</option><option value="2">로드 후 유휴 시점</option>
</select>
<label for="enabled" class="toggle"><input id="enabled" name="enabled" type="checkbox">사용</label>
<label for="code">JavaScript</label><textarea id="code" name="code" rows="12" maxlength="8192" spellcheck="false" autocomplete="off" wrap="off" required></textarea>
<div class="actions"><button id="remove" class="action danger" type="button">삭제</button><button id="cancel" class="action" type="button">취소</button><button class="action primary" type="submit">저장</button></div>
</form>
<small class="restart-note">변경사항은 브라우저를 다시 시작하면 적용됩니다.</small>
<dialog id="confirmation" aria-labelledby="title"><h2 id="title">스크립트를 삭제하시겠습니까?</h2><form method="dialog" class="actions"><button class="action" value="cancel" autofocus>취소</button><button class="action danger" value="remove">삭제</button></form></dialog>
</main></div><script src="/app.js" defer></script></html>)HTML";

inline constexpr char css[] = R"CSS(
.section-heading { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-bottom: 12px; }
h2 { margin: 0; font-size: 16px; font-weight: 600; }
dialog h2, #edit h2 { margin-bottom: 10px; }
#list { list-style: none; padding: 0; margin: 0 0 12px; }
#list li:not(:last-child) { border-bottom: 1px solid var(--line); }
#list button { width: 100%; border: 0; border-radius: var(--radius); background: none; text-align: start; }
#list button:hover { background: var(--hover); }
#list button:focus-visible { outline-offset: -2px; }
#list small, .restart-note, #pattern-help { display: block; margin-block-start: 3px; color: var(--muted); font-size: 12px; }
.restart-note { margin-block-start: 14px; }
#status:not([data-error]) {
  position: absolute;
  width: 1px;
  height: 1px;
  overflow: hidden;
  clip-path: inset(50%);
  white-space: nowrap;
}
#status[data-error], .danger { color: var(--danger); }
#edit { display: grid; gap: 8px; padding: 18px; }
#edit input:not([type=checkbox]), select, textarea { width: 100%; background: var(--field); color: var(--ink); border: 1px solid var(--line); border-radius: 6px; padding: 7px; }
textarea { font: 13px/1.5 Consolas, monospace; resize: vertical; }
.actions { display: flex; flex-wrap: wrap; justify-content: flex-end; gap: 8px; }
.toggle { display: flex; align-items: center; gap: 6px; }
dialog { width: min(420px, calc(100% - 28px)); padding: 20px; color: var(--ink); background: var(--panel); border: 1px solid var(--line); border-radius: var(--radius); box-shadow: 0 8px 32px var(--shadow); }
dialog:modal { overscroll-behavior: contain; }
dialog::backdrop { background: var(--scrim); overflow: hidden; overscroll-behavior: contain; }
)CSS";

inline constexpr char js[] = R"JS(
'use strict';
const $ = id => document.getElementById(id);
let selection = -1, source, version, documentKey, busy = false;
const form = $('edit'), status = $('status'), confirmation = $('confirmation');
const list = $('list'), search = $('search'), notice = $('notice');
async function request(path, body, retries = 0) {
  const reply = await fetch('/'+path, body ? {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)} : {cache:'no-store'});
  if (reply.status === 425 && retries > 0) {
    await new Promise(resolve => setTimeout(resolve, 100));
    return request(path, body, retries - 1);
  }
  if (!reply.ok) throw Error(await reply.text());
  return reply.json();
}
function show(index) {
  selection = index;
  const item = source[index] || {name:'',pattern:'',timing:1,enabled:false,code:''};
  $('edit-title').textContent = index < 0 ? '스크립트 추가' : '스크립트 수정';
  for (const key of ['name','pattern','timing','code']) $(key).value = item[key];
  $('enabled').checked = item.enabled;
  $('remove').hidden = index < 0;
  form.hidden = false;
  $('name').focus();
}
function filter() {
  const query = search.value.trim().toLocaleLowerCase();
  let visible = 0;
  for (const row of list.children) {
    row.hidden = !row.textContent.toLocaleLowerCase().includes(query);
    if (!row.hidden) ++visible;
  }
  list.hidden = visible === 0;
  notice.hidden = visible !== 0;
  notice.textContent = visible ? '' : query ? '검색 결과가 없습니다.' : '저장된 스크립트가 없습니다.';
}
function render(payload) {
  source = payload.items;
  version = payload.revision;
  documentKey = payload.document;
  list.replaceChildren();
  source.forEach((item,index) => {
    const row = document.createElement('li'), button = document.createElement('button');
    const detail = document.createElement('span'), path = document.createElement('small');
    const state = document.createElement('small'), arrow = document.createElement('span');
    button.type = 'button'; button.className = 'row';
    path.textContent = item.pattern;
    state.textContent = item.enabled ? '사용' : '사용 안 함';
    arrow.textContent = '›'; arrow.setAttribute('aria-hidden', 'true');
    detail.append(item.name, path, state); button.append(detail, arrow);
    button.addEventListener('click', () => show(index));
    row.append(button); list.append(row);
  });
  filter();
  $('new').disabled = search.disabled = false;
}
async function change(path, payload) {
  if (busy) return;
  busy = true;
  try {
    render(await request(path, {document:documentKey,revision:version,index:selection,...payload}));
    form.hidden = true;
    $('new').focus();
    delete status.dataset.error;
    status.textContent = path === 'remove' ? '스크립트를 삭제했습니다.' : '스크립트를 저장했습니다.';
  } catch(error) {
    status.dataset.error = '';
    status.textContent = error.message;
  } finally {
    busy = false;
  }
}
$('new').addEventListener('click', () => show(-1));
search.addEventListener('input', filter);
$('cancel').addEventListener('click', () => {form.hidden = true; $('new').focus();});
$('remove').addEventListener('click', () => {confirmation.returnValue = ''; confirmation.showModal();});
confirmation.addEventListener('close', () => {if (confirmation.returnValue === 'remove') change('remove', {});});
form.addEventListener('submit', event => {
  event.preventDefault();
  change('save', {name:$('name').value.trim(),pattern:$('pattern').value.trim(),timing:Number($('timing').value),enabled:$('enabled').checked,code:$('code').value});
});
request('state.json', undefined, 20).then(render, () => {
  status.dataset.error = '';
  status.textContent = '스크립트를 불러오지 못했습니다.';
});
)JS";
}  // namespace user_scripts_page
