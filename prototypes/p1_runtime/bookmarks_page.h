#pragma once

#include <string_view>

namespace bookmarks_page {
inline constexpr std::string_view origin = "browser://bookmarks";
inline constexpr std::string_view style = "browser://bookmarks/style.css";
inline constexpr std::string_view script = "browser://bookmarks/app.js";
inline constexpr std::string_view state = "browser://bookmarks/state.json";
inline constexpr std::string_view save = "browser://bookmarks/save";
inline constexpr std::string_view remove = "browser://bookmarks/remove";

inline constexpr char html[] = R"HTML(<!doctype html>
<html lang="ko" data-theme="THEME"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>북마크</title><link rel="stylesheet" href="/style.css">
<header class="page-header"><div class="header-grid">
  <h1 class="page-title"><span class="icon" aria-hidden="true">&#xe734;</span>북마크</h1>
  <div class="search-field" role="search"><span class="icon" aria-hidden="true">&#xe721;</span>
    <input id="search" type="search" aria-label="북마크 검색" placeholder="북마크 검색" maxlength="200" autocomplete="off">
  </div>
</div></header>
<div class="page-grid"><main class="page-content">
  <div class="toolbar"><button class="action" type="button" id="add">북마크 추가</button></div>
  <p class="empty-state" id="status" role="status">북마크를 불러오는 중…</p>
  <ul id="bookmarks" class="card" aria-label="저장된 북마크" hidden></ul>
  <button class="action" id="more" type="button" hidden>더 보기</button>
</main></div>
<dialog id="editor" class="card" aria-labelledby="editor-title">
  <h1 id="editor-title">북마크 추가</h1>
  <form id="edit-form">
    <label for="name">이름</label><input id="name" required maxlength="256" autocomplete="off" autofocus>
    <label for="address">주소</label><input id="address" required maxlength="4096" inputmode="url" spellcheck="false">
    <p id="error" role="alert"></p>
    <div class="actions">
      <button type="button" class="action" id="remove" hidden>삭제</button>
      <button type="button" class="action" command="close" commandfor="editor">취소</button>
      <button type="submit" class="action primary">저장</button>
    </div>
  </form>
</dialog><script defer src="/app.js"></script></html>)HTML";

inline constexpr char css[] = R"CSS(
:root { --column: 880px; }
.toolbar { display: flex; justify-content: flex-end; margin-bottom: 12px; }
#bookmarks { list-style: none; margin: 0; padding: 0; }
#bookmarks .row { justify-content: flex-start; gap: 12px; }
.entry { flex: 1; min-width: 0; padding-block: 8px; text-decoration: none; }
.entry:hover .name { text-decoration: underline; }
.entry span { display: block; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; }
.address { color: var(--muted); font-size: 12px; }
.site-icon { width: 16px; height: 16px; flex: none; object-fit: contain; }
#more { display: block; margin: 14px auto; }
#status:empty { display: none; }
#editor { width: min(440px, calc(100% - 24px)); padding: 20px; color: var(--ink); }
#editor:modal { overscroll-behavior: contain; }
#editor::backdrop { background: var(--scrim); overflow: hidden; overscroll-behavior: contain; }
#editor h1 { font-size: 18px; font-weight: 500; margin: 0 0 16px; }
#editor label { display: block; margin-top: 12px; color: var(--muted); }
#editor input { width: 100%; height: 36px; border: 1px solid var(--line); border-radius: 6px;
                background: var(--field); padding: 0 10px; }
#error { min-height: 1.5em; color: var(--danger); }
.actions { display: flex; gap: 8px; justify-content: flex-end; }
#remove { margin-inline-end: auto; }
)CSS";

inline constexpr char js[] = R"JS(
'use strict';
const find = id => document.getElementById(id);
const search = find('search'), list = find('bookmarks'), status = find('status'), more = find('more');
const editor = find('editor'), form = find('edit-form'), nameField = find('name'),
      addressField = find('address'), remove = find('remove'), error = find('error');
let item, offset = 0, request, debounce, busy = false;

async function api(path, data, signal) {
  const reply = await fetch(path, {method:'POST', headers:{'Content-Type':'application/json'},
                                  body:JSON.stringify(data), signal});
  if (!reply.ok) throw new Error(await reply.text());
  return reply.json();
}
function edit(entry) {
  item = entry;
  find('editor-title').textContent = item ? '북마크 수정' : '북마크 추가';
  nameField.value = item?.title || '';
  addressField.value = item?.url || '';
  remove.hidden = !item;
  error.textContent = '';
  editor.showModal();
}
function append(entry) {
  const row = document.createElement('li');
  row.className = 'row';
  const icon = document.createElement(entry.icon ? 'img' : 'span');
  icon.className = 'site-icon icon';
  icon.setAttribute('aria-hidden','true');
  if (entry.icon) { icon.alt = ''; icon.src = entry.icon; }
  else icon.textContent = '\ue774';
  const link = document.createElement('a');
  link.className = 'entry';
  link.href = entry.url;
  const title = document.createElement('span');
  title.className = 'name';
  title.textContent = entry.title || entry.url;
  const url = document.createElement('span');
  url.className = 'address';
  url.textContent = entry.url;
  link.append(title,url);
  const editButton = document.createElement('button');
  editButton.type = 'button';
  editButton.className = 'action';
  editButton.textContent = '수정';
  editButton.setAttribute('aria-label', title.textContent + ' 수정');
  editButton.addEventListener('click', () => edit(entry));
  row.append(icon,link,editButton);
  list.append(row);
}
async function load(reset) {
  request?.abort();
  const controller = new AbortController();
  request = controller;
  if (reset) {
    offset = 0;
    list.replaceChildren();
    list.hidden = true;
  }
  more.hidden = true;
  try {
    const result = await api('/state.json',{query:search.value.trim(),offset},controller.signal);
    if (controller.signal.aborted) return;
    for (const entry of result.rows) append(entry);
    offset += result.rows.length;
    list.hidden = !offset;
    more.hidden = !result.more;
    status.textContent = offset ? '' : search.value.trim() ? '검색 결과가 없습니다.' : '저장된 북마크가 없습니다.';
  } catch (failure) {
    if (!controller.signal.aborted) status.textContent = '북마크를 불러오지 못했습니다.';
  }
}
async function update(path, payload) {
  if (busy) return;
  busy = true;
  for (const button of form.querySelectorAll('button')) button.disabled = true;
  error.textContent = '';
  try {
    await api(path,payload);
    editor.close();
    await load(true);
  } catch (failure) {
    error.textContent = failure.message;
  } finally {
    busy = false;
    for (const button of form.querySelectorAll('button')) button.disabled = false;
  }
}
find('add').addEventListener('click', () => edit(null));
remove.addEventListener('click', () => update('/remove',{id:item.id}));
form.addEventListener('submit', event => {
  event.preventDefault();
  update('/save',{id:item?.id || '0', title:nameField.value.trim(), url:addressField.value.trim()});
});
search.addEventListener('input', () => {
  request?.abort();
  more.hidden = true;
  clearTimeout(debounce);
  debounce = setTimeout(() => load(true),140);
});
more.addEventListener('click', () => load(false));
document.addEventListener('visibilitychange', () => {
  if (!document.hidden && !editor.open && !busy) load(true);
});
load(true);
)JS";
}  // namespace bookmarks_page
