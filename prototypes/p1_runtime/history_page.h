#pragma once

#include <string_view>

namespace history_page {
inline constexpr std::string_view style = "browser://history/style.css";
inline constexpr std::string_view script = "browser://history/app.js";
inline constexpr std::string_view state = "browser://history/state.json";
inline constexpr std::string_view remove = "browser://history/remove";
inline constexpr std::string_view origin = "browser://history";

inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>방문 기록</title><link rel="stylesheet" href="/style.css">
<header class="page-header"><div class="header-grid">
  <h1 class="page-title"><span class="icon" aria-hidden="true">&#xe81c;</span>방문 기록</h1>
  <div class="history-tools">
    <div class="search-field" role="search"><span class="icon" aria-hidden="true">&#xe721;</span>
      <input id="search" type="search" aria-label="방문 기록 검색" placeholder="방문 기록 검색" autocomplete="off">
    </div>
    <div id="selection" hidden>
      <span id="count" role="status"></span>
      <button class="action" type="button" id="clear">선택 해제</button>
      <button class="action primary" type="button" id="delete">삭제</button>
    </div>
  </div>
</div></header>
<div class="page-grid"><main class="page-content">
  <p class="empty-state" id="status" role="status">방문 기록을 불러오는 중…</p>
  <div id="days"></div>
  <button class="action" type="button" id="more" hidden>더 보기</button>
</main></div>
<dialog id="confirm" class="card" aria-labelledby="confirm-title" aria-describedby="confirm-text">
  <h2 id="confirm-title">방문 기록을 삭제하시겠습니까?</h2>
  <p id="confirm-text"></p>
  <div class="confirm-actions">
    <button class="action" type="button" id="cancel" autofocus>취소</button>
    <button class="action primary" type="button" id="confirm-delete">삭제</button>
  </div>
</dialog><script defer src="/app.js"></script></html>)HTML";

inline constexpr char css[] = R"CSS(
:root { --column: 930px; }
.history-day { margin-bottom: 16px; padding: 16px 0 8px; }
.history-day h2 { font-size: 15px; font-weight: 600; margin: 2px 20px 12px; }
.history-day ul { list-style: none; margin: 0; padding: 0; }
.visit {
  display: grid;
  grid-template-columns: 20px 5.6rem 18px minmax(0,1fr) auto;
  align-items: center;
  gap: 10px;
  padding: 0 18px;
  min-height: 39px;
}
.visit:hover { background: var(--field); }
.visit:has(:checked) { background: var(--selected); }
.visit input { width: 16px; height: 16px; margin: 0; accent-color: var(--accent); cursor: pointer; }
.visit img { width: 16px; height: 16px; object-fit: contain; }
.visit a, .visit .domain { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.visit a { text-decoration: none; min-width: 0; }
.visit a:hover { text-decoration: underline; }
.visit time, .visit .domain { font-size: 12px; color: var(--muted); }
.domain { max-width: 13vw; }
#more { display: block; margin: 12px auto; }
#status:empty { display: none; }
.history-tools { min-inline-size: 0; block-size: 38px; }
.history-tools input { display: block; }
#selection { display: flex; align-items: center; gap: 8px; block-size: 100%; }
#count { flex: 1; }
#confirm { color: var(--ink); width: min(420px, calc(100% - 24px)); padding: 20px; }
#confirm h2 { font-size: 16px; margin: 0 0 12px; }
#confirm::backdrop { background: var(--scrim); }
.confirm-actions { display: flex; justify-content: flex-end; gap: 8px; margin-top: 20px; }
@media(max-width: 560px) {
  .visit { grid-template-columns: 18px 4.4rem 16px minmax(0,1fr); gap: 7px; padding-inline: 12px; }
  .domain { display: none; }
}
)CSS";

inline constexpr char js[] = R"JS(
'use strict';
const search = document.querySelector('#search');
const status = document.querySelector('#status');
const days = document.querySelector('#days');
const more = document.querySelector('#more');
const selection = document.querySelector('#selection');
const count = document.querySelector('#count');
const confirm = document.querySelector('#confirm');
const remove = document.querySelector('#delete');
const confirmDelete = document.querySelector('#confirm-delete');
const selected = new Set();
const dayFormat = new Intl.DateTimeFormat('ko-KR', {dateStyle:'full'});
const timeFormat = new Intl.DateTimeFormat('ko-KR', {timeStyle:'short'});
const today = new Date(), yesterday = new Date();
yesterday.setDate(yesterday.getDate() - 1);
const todayLabel = dayFormat.format(today), yesterdayLabel = dayFormat.format(yesterday);
const groups = new Map();
let request, debounce, offset = 0;
function updateSelection() {
  selection.hidden = !selected.size;
  search.parentElement.hidden = !selection.hidden;
  count.textContent = selected.size + '개 선택됨';
}
function clearSelection() {
  selected.clear();
  for (const checkbox of days.querySelectorAll('input:checked')) checkbox.checked = false;
  updateSelection();
}

function node(tag, text, className) {
  const element = document.createElement(tag);
  if (text) element.textContent = text;
  if (className) element.className = className;
  return element;
}
function append(entry) {
  const address = new URL(entry.url);
  if (address.protocol !== 'https:' && address.protocol !== 'http:') return;
  const visited = new Date(entry.visited);
  const day = dayFormat.format(visited);
  if (!groups.has(day)) {
    const section = node('section', '', 'card history-day');
    const title = node('h2', day === todayLabel ? '오늘 · ' + day :
                             day === yesterdayLabel ? '어제 · ' + day : day);
    const list = node('ul');
    section.append(title, list);
    days.append(section);
    groups.set(day, list);
  }
  const row = node('li', '', 'visit');
  const time = node('time', timeFormat.format(visited));
  time.dateTime = visited.toISOString();
  const icon = entry.icon ? node('img') : node('span', '\ue774', 'icon');
  if (entry.icon) {
    icon.src = entry.icon;
    icon.alt = '';
    icon.addEventListener('error', () => icon.replaceWith(node('span', '\ue774', 'icon')), {once:true});
  }
  icon.setAttribute('aria-hidden','true');
  const link = node('a', entry.title || address.href);
  link.href = address.href;
  link.title = entry.title || address.href;
  const checkbox = node('input');
  checkbox.type = 'checkbox';
  checkbox.setAttribute('aria-label', link.title + ' 선택');
  checkbox.addEventListener('change', () => {
    if (checkbox.checked && selected.size === 2048) {
      checkbox.checked = false;
      status.textContent = '한 번에 최대 2,048개를 선택할 수 있습니다.';
      return;
    }
    if (checkbox.checked) selected.add(entry.id);
    else selected.delete(entry.id);
    updateSelection();
    status.textContent = '';
  });
  row.append(checkbox, time, icon, link, node('span', address.hostname, 'domain'));
  groups.get(day).append(row);
}
async function load(reset) {
  request?.abort();
  const controller = new AbortController();
  request = controller;
  if (reset) {
    selected.clear();
    updateSelection();
    offset = 0;
    groups.clear();
    days.replaceChildren();
  }
  more.hidden = true;
  try {
    const reply = await fetch('/state.json', {
      method:'POST', headers:{'Content-Type':'application/json'}, signal:controller.signal,
      body:JSON.stringify({query:search.value.trim().slice(0, 200), offset})
    });
    if (!reply.ok) throw new Error(String(reply.status));
    const result = await reply.json();
    if (controller.signal.aborted) return;
    for (const entry of result.rows) append(entry);
    offset += result.rows.length;
    more.hidden = !result.more;
    status.textContent = offset ? '' : search.value.trim() ? '검색 결과가 없습니다.' : '방문 기록이 없습니다.';
  } catch (error) {
    if (!controller.signal.aborted) status.textContent = '방문 기록을 불러오지 못했습니다.';
  }
}
document.querySelector('#clear').addEventListener('click', () => {
  clearSelection();
  search.focus({preventScroll:true});
});
remove.addEventListener('click', () => {
  document.querySelector('#confirm-text').textContent = selected.size + '개의 방문 기록이 삭제됩니다.';
  confirm.showModal();
});
document.querySelector('#cancel').addEventListener('click', () => confirm.close());
confirm.addEventListener('cancel', event => {
  if (confirmDelete.disabled) event.preventDefault();
});
confirmDelete.addEventListener('click', async () => {
  const cancel = document.querySelector('#cancel');
  confirmDelete.disabled = cancel.disabled = true;
  try {
    const reply = await fetch('/remove', {
      method:'POST', headers:{'Content-Type':'application/json'},
      body:JSON.stringify({ids:[...selected]})
    });
    if (!reply.ok) throw new Error(String(reply.status));
    confirm.close();
    await load(true);
    search.focus({preventScroll:true});
  } catch (error) {
    confirm.close();
    status.textContent = '방문 기록을 삭제하지 못했습니다.';
  } finally {
    confirmDelete.disabled = cancel.disabled = false;
  }
});
search.addEventListener('input', () => {
  request?.abort();
  clearSelection();
  more.hidden = true;
  clearTimeout(debounce);
  debounce = setTimeout(() => load(true), 140);
});
more.addEventListener('click', () => load(false));
load(true);
)JS";
}  // namespace history_page
