#include "login_fill.h"
#include "devtools_dock.h"
#include "user_scripts.h"

#include <windows.h>
#include <utility>

#include "include/cef_browser.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"

namespace {
class DevToolsHostMessages final : public CefV8Handler {
 public:
  explicit DevToolsHostMessages(CefRefPtr<CefFrame> frame) : frame_(frame) {}
  bool Execute(const CefString&, CefRefPtr<CefV8Value>, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>&, CefString&) override {
    if (!frame_->IsValid() || frame_->GetURL() != devtools_dock::url ||
        arguments.empty() || arguments.size() > 2)
      return false;
    auto message = CefProcessMessage::Create(devtools_dock::marker);
    const auto values = message->GetArgumentList();
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      if (!arguments[i]->IsString())
        return false;
      values->SetString(i, arguments[i]->GetStringValue());
    }
    frame_->SendProcessMessage(PID_BROWSER, message);
    return true;
  }

 private:
  CefRefPtr<CefFrame> frame_;
  IMPLEMENT_REFCOUNTING(DevToolsHostMessages);
};

constexpr char kDevToolsHost[] = R"JS((send => {
  Object.defineProperty(window, 'InspectorFrontendHost', {
    configurable: true,
    set(host) {
      Object.defineProperty(window, 'InspectorFrontendHost',
                            {value: host, writable: true, configurable: true});
      host.isHostedMode = () => false;
      host.sendMessageToBackend = message => send('protocol', message);
      // Cytochrome lays out the inspected WebContents beside the frontend.
      const fitInspector = async () => {
        const ui = await import('devtools://devtools/bundled/ui/legacy/legacy.js');
        const split = ui.InspectorView.InspectorView.instance().ownerSplit();
        if (split) split.hideMain();
      };
      host.setInspectedPageBounds = () => { void fitInspector(); };
      host.setIsDocked = (docked, done) => {
        const side = ['right', 'bottom', 'left'].find(value => document.body.classList.contains(value));
        send('dock', docked ? (side ?? 'right') : 'undocked');
        fitInspector().finally(done);
      };
      host.closeWindow = () => send('close');
      host.bringToFront = () => send('focus');
    }
  });
}))JS";

// Keep the function in the native renderer. The page never receives an API object.
constexpr char kFieldAction[] = R"JS(((notify) => {
  if(location.protocol!=='https:')return null;
  const doc=document, get=Object.getOwnPropertyDescriptor, apply=Reflect.apply;
  const el=Element.prototype, field=HTMLInputElement.prototype, formProto=HTMLFormElement.prototype;
  const action=get(formProto,'action').get, method=get(formProto,'method').get;
  const active=get(Document.prototype,'activeElement').get, belongs=get(Node.prototype,'ownerDocument').get;
  const connected=get(Node.prototype,'isConnected').get, address=get(Document.prototype,'URL').get;
  const type=get(field,'type').get, owner=get(field,'form').get, text=get(field,'value');
  const disabled=get(field,'disabled').get, readonly=get(field,'readOnly').get;
  const submitterOwner=get(HTMLButtonElement.prototype,'form').get;
  const attr=el.getAttribute, matches=el.matches, rects=el.getClientRects;
  const closest=el.closest, checkVisibility=el.checkVisibility;
  const within=el.querySelectorAll, parent=get(Node.prototype,'parentElement').get;
  const visibleOptions={opacityProperty:true,visibilityProperty:true};
  const content=get(Node.prototype,'textContent').get;
  const dispatch=EventTarget.prototype.dispatchEvent, inspect=Document.prototype.querySelectorAll;
  const URLType=URL, EventType=Event, origin=location.origin, originOf=get(URL.prototype,'origin').get;
  const href=get(URL.prototype,'href').get, hash=get(URL.prototype,'hash').set;
  const base=get(Node.prototype,'baseURI').get;
  const match=RegExp.prototype.exec;
  const add=EventTarget.prototype.addEventListener, target=get(Event.prototype,'target').get;
  const prevent=Event.prototype.preventDefault, submitter=get(SubmitEvent.prototype,'submitter').get;
  const rect=el.getBoundingClientRect, ready=get(Document.prototype,'readyState').get;
  const contains=WeakSet.prototype.has, remember=WeakSet.prototype.add;
  const edited=new WeakSet(), clock=performance, now=clock.now;
  const guarded=new WeakMap(), guardGet=WeakMap.prototype.get, guardSet=WeakMap.prototype.set;
  const fresh=/(?:^|\s)new-password(?:\s|$)/i, otp=/(?:^|\s)one-time-code(?:\s|$)/i;
  const username=/(?:^|\s)username(?:\s|$)/i;
  const signIn=/^\s*(?:(?:(?:아이디|계정)(?:로|으로)\s*)?로그인(?:하기)?|sign\s*in|log\s*in)\s*$/i;
  const nextStep=/^\s*(?:next|continue|다음|계속)\s*$/i;
  const signOut=/^\s*(?:로그아웃|sign\s*out|log\s*out)\s*$/i;
  const signInRoute=/(?:[/?#&=_-])(?:sign-?in|log-?in|identifier)(?:[/?#&=_.-]|$)/i;
  const loginButtons='button,input[type=button],input[type=submit],[role=button]:not([href])';
  const submitButtons='button:not([type=button i],[type=reset i]),input[type=submit i],input[type=image i]';
  const challengeRoute=/(?:[/?&=_-])(?:banned|blocked|locked|captcha|challenge|mfa|otp|verify|signup|sign-in|signin|login)(?:[/?&#=_-]|$)/i;
  const failure=/\b(?:incorrect password|invalid credentials|access denied|account (?:locked|blocked))\b|잘못된 비밀번호|로그인이 필요합니다|로그인이 제한|계정.{0,8}(?:잠겼|잠금|차단)/i;
  let selected, submitted, lastEditedPassword, alreadySignedIn=false;
  let gesture=-10000, tabKey=false, collect=false, watchAt=-10000, panel=false;
  function fieldType(node){try{return apply(type,node,[]);}catch{return '';}}
  function visible(node){return !apply(closest,node,['[aria-hidden=true],[inert]'])&&apply(rects,node,[]).length>0&&
      (!checkVisibility||apply(checkVisibility,node,[visibleOptions]));}
  function usable(node){return node && apply(belongs,node,[])===doc && apply(connected,node,[]) &&
      !apply(disabled,node,[]) && !apply(readonly,node,[]) && !apply(matches,node,[':disabled']) &&
      visible(node);}
  function targetOrigin(url){try{return apply(originOf,new URLType(url,apply(base,doc,[])),[]);}catch{return '';}}
  function inMainWindow(destination){
    return !destination||['_self','_top','_parent'].includes(destination.toLowerCase());
  }
  function overridesSafe(form,standard){
    if(!form)return true;
    const submits=apply(inspect,doc,['input[formaction],button[formaction],input[formmethod],button[formmethod],input[formtarget],button[formtarget]']);
    for(let i=0;i<submits.length;i++){
      const node=submits[i];
      if(boundForm(node)!==form)continue;
      const endpoint=apply(attr,node,['formaction']), verb=apply(attr,node,['formmethod']);
      const destination=apply(attr,node,['formtarget']);
      if(!standard||(endpoint!==null&&targetOrigin(endpoint)!==origin)||
         (verb!==null&&verb.toLowerCase()!=='post')||
         !inMainWindow(destination))return false;
    }
    return true;
  }
  function targets(form){
    if(!form||apply(method,form,[])!=='post'||targetOrigin(apply(action,form,[]))!==origin)return false;
    const destination=apply(attr,form,['target']);
    return inMainWindow(destination)&&overridesSafe(form,true);
  }
  function current(url){
    if(!selected||apply(address,doc,[])!==url||apply(active,doc,[])!==selected.focus)return false;
    if(!selected.pass)return identifierControl(selected.user)===selected.control;
    if(!usable(selected.pass)||apply(text.get,selected.pass,[])!=='')return false;
    const found=loginFields(selected.pass);
    return !!found&&found.scope===selected.scope&&found.pass===selected.pass&&found.user===selected.user&&
           found.identity===selected.identity&&fillControl(found)===selected.control;
  }
  function fieldsFor(scope,form){
      const fields=form?apply(inspect,doc,['input']):apply(within,scope,['input']);
      if(fields.length>2048)return null;
      let pass,user,marked,identity,users=0,markedCount=0,identities=0;
      for(let i=0;i<fields.length;i++){
        const node=fields[i];if(apply(owner,node,[])!==form)continue;
        const fieldKind=fieldType(node), tag=apply(attr,node,['autocomplete']);
        const explicitlyUser=apply(match,username,[tag]);
        if(!usable(node)){
          if(form&&explicitlyUser&&['hidden','text','email','tel'].includes(fieldKind)&&
             (!visible(node)||apply(readonly,node,[]))&&!apply(disabled,node,[])&&apply(text.get,node,[])){
            identity=node;identities++;
          }
          continue;
        }
        if(fieldKind==='password'){if(pass||apply(match,fresh,[tag]))return null;pass=node;}
        else if(apply(match,otp,[tag]))return null;
        else if(fieldKind==='text'||fieldKind==='email'||(fieldKind==='tel'&&explicitlyUser)){
          user=node;users++;
          if(explicitlyUser){marked=node;markedCount++;}
        }
      }
      if(markedCount>1||identities>1)return null;
      user=marked||(form&&users===1?user:undefined);
      return pass?{scope,form,pass,user,identity:user?undefined:identity}:null;
  }
  function loginFields(node){
    if(!fieldType(node))return null;
    const form=apply(owner,node,[]);
    if(form)return fieldsFor(form,form);
    let scope=apply(parent,node,[]);
    for(let depth=0;scope&&scope!==doc.body&&depth<8;depth++,scope=apply(parent,scope,[])){
      if(apply(within,scope,['form']).length)return null;
      const found=fieldsFor(scope,null);
      if(found?.user&&loginControl(found,false))return found;
    }
    return null;
  }
  function focused(node){
    if(apply(active,doc,[])!==node||!fieldType(node))return;
    if(!fieldSelection(node))return;
    const bounds=apply(rect,node,[]);
    panel=true;
    notify('focus',apply(address,doc,[]),bounds.left,bounds.top,bounds.right,bounds.bottom,innerWidth,innerHeight);
  }
  function buttonLabel(button){
    return apply(attr,button,['aria-label'])||apply(attr,button,['value'])||apply(content,button,[]);
  }
  function identifierControl(node){
    if(!usable(node)||!['text','email','tel'].includes(fieldType(node))||
       !apply(match,username,[apply(attr,node,['autocomplete'])])||
       !apply(match,signInRoute,[apply(address,doc,[])]))return null;
    let scope=apply(owner,node,[])||apply(parent,node,[]);
    for(let depth=0;scope&&scope!==doc.body&&depth<16;depth++,scope=apply(parent,scope,[])){
      const fields=apply(within,scope,['input']);
      for(let i=0;i<fields.length;i++){
        const field=fields[i];
        if(field===node||!usable(field))continue;
        if(['text','email','tel','password'].includes(fieldType(field))||
           apply(match,otp,[apply(attr,field,['autocomplete'])]))return null;
      }
      const buttons=apply(within,scope,[loginButtons]);
      let chosen;
      for(let i=0;i<buttons.length;i++){
        const button=buttons[i];
        if(!visible(button)||!apply(match,nextStep,[buttonLabel(button)]))continue;
        if(chosen)return null;
        chosen=button;
      }
      if(chosen)return chosen;
    }
    return null;
  }
  function fieldSelection(node){
    const found=loginFields(node);
    if(found){
      if((node!==found.user&&node!==found.pass)||apply(text.get,found.pass,[]))return null;
      const control=fillControl(found);
      return control?{...found,focus:node,control}:null;
    }
    const control=identifierControl(node);
    return control?{user:node,focus:node,control}:null;
  }
  function loginControl(group, requireEnabled=true, auxiliary=false){
    const {form}=group;
    let scope=group.scope;
    const depthLimit=form?4:1;
    for(let depth=0;scope&&scope!==doc.body&&depth<depthLimit;depth++,scope=apply(parent,scope,[])){
      if(depth&&apply(within,scope,['form']).length!==1)return null;
      const buttons=apply(within,scope,[loginButtons]);
      let chosen;
      for(let i=0;i<buttons.length;i++){
        const button=buttons[i];
        const bound=boundForm(button);
        const enclosing=apply(closest,button,['form']);
        if((bound&&bound!==form)||!visible(button)||(auxiliary&&apply(matches,button,[submitButtons]))||
           (!bound&&enclosing&&enclosing!==form)||
           (requireEnabled&&apply(matches,button,[':disabled,[aria-disabled=true]'])))continue;
        if(!apply(match,signIn,[buttonLabel(button)]))continue;
        if(chosen)return null;
        chosen=button;
      }
      if(chosen)return chosen;
    }
    return null;
  }
  function fillControl(group){
    const {form,user,identity}=group;
    if(!user&&!identity)return null;
    if(targets(form))return form;
    if(form&&(apply(attr,form,['action'])||apply(attr,form,['method'])||
              apply(attr,form,['target'])||!overridesSafe(form,false)))return null;
    return loginControl(group,false);
  }
  function boundForm(node){
    try{return apply(fieldType(node)?owner:submitterOwner,node,[]);}catch{return null;}
  }
)JS"
R"JS(
  function capture(found,endpoint,deferred=false){
    if(!collect||!found||!apply(contains,edited,[found.pass]))return;
    const identifier=found.user||found.identity;
    const user=identifier&&apply(text.get,identifier,[]), password=apply(text.get,found.pass,[]);
    if(!user||!password||user.length>512||password.length>256)return;
    submitted=found.pass;
    alreadySignedIn=!endpoint&&signedInIndicator();
    collect=false;
    watchAt=-10000;
    notify('attempt',apply(address,doc,[]),endpoint,user,password,deferred?1:0);
  }
  function captureAction(found,button){
    if(!found)return;
    const standard=targets(found.form);
    const control=standard?loginControl(found,true,true):fillControl(found);
    if(!control||(button&&button!==control)||
       apply(matches,control,[':disabled,[aria-disabled=true]']))return;
    if(standard){
      const native=apply(inspect,doc,[submitButtons]);
      for(let i=0;i<native.length;i++)if(boundForm(native[i])===found.form&&visible(native[i]))return;
      capture(found,endpointFor(found.form,control),true);
    }else{
      capture(found,'');
    }
  }
  function endpointFor(form,button){
    const explicit=button&&apply(attr,button,['formaction']);
    const endpoint=new URLType(explicit||apply(action,form,[]),apply(base,doc,[]));
    apply(hash,endpoint,['']);
    return apply(href,endpoint,[]);
  }
  function signedInIndicator(){
    const choices=apply(inspect,doc,['a[href],button,[role=button]']);
    for(let i=0;i<choices.length&&i<512;i++){
      const node=choices[i];
      if(visible(node)&&apply(match,signOut,[buttonLabel(node)]))return true;
    }
    return false;
  }
  function recent(){return apply(now,clock,[])-gesture<1400;}
  function dismiss(){if(panel){panel=false;notify('dismiss');}}
  apply(add,doc,['pointerdown',e=>{if(e.isTrusted){gesture=apply(now,clock,[]);tabKey=false;dismiss();}},true]);
  apply(add,doc,['click',e=>{
    if(!e.isTrusted||!recent())return;
    const node=apply(target,e,[]);
    focused(node);
    if(!collect||!node||node.nodeType!==1)return;
    const button=apply(closest,node,[loginButtons]);
    if(button)captureAction(loginFields(lastEditedPassword),button);
  },true]);
  apply(add,doc,['keydown',e=>{
    if(e.isTrusted&&(e.key==='Tab'||e.key==='Enter'||e.key===' ')){
      gesture=apply(now,clock,[]);tabKey=e.key==='Tab';
    }
    if(collect&&e.isTrusted&&e.key==='Enter'&&!e.isComposing&&!e.repeat){
      const node=apply(active,doc,[]), found=loginFields(node);
      if(found&&(found.user===node||found.pass===node))captureAction(found);
    }
  },true]);
  apply(add,doc,['focusin',e=>{if(e.isTrusted&&tabKey&&recent())focused(apply(target,e,[]));},true]);
  apply(add,doc,['input',e=>{
    const node=apply(target,e,[]);
    if(e.isTrusted&&fieldType(node)==='password'){
      lastEditedPassword=node;
      apply(remember,edited,[node]);
      const tick=apply(now,clock,[]);
      if(!collect&&tick-watchAt>1000){watchAt=tick;notify('watch',apply(address,doc,[]));}
    }
  },true]);
  apply(add,doc,['scroll',dismiss,true]);
  apply(add,doc,['submit',e=>{
    const form=apply(target,e,[]), filled=apply(guardGet,guarded,[form]);
    // An actionless scripted login must not fall back to a native GET.
    if(filled&&apply(owner,filled,[])===form&&apply(text.get,filled,[]))apply(prevent,e,[]);
    if(!collect||!e.isTrusted||!recent())return;
    const found=fieldsFor(form,form), button=apply(submitter,e,[]);
    if(targets(form)){
      capture(found,endpointFor(form,button));
    }else if(found&&fillControl(found)===button){
      capture(found,'');
    }
  },true]);
  return (op,url,account,password)=>{
    if(op==='monitor'){
      collect=apply(address,doc,[])===url&&account==='yes';
      return collect;
    }
    if(op==='result'){
      if(apply(address,doc,[])!==url||apply(ready,doc,[])!=='complete')return 0;
      const gates=apply(inspect,doc,['input[type=password],input[autocomplete~="one-time-code" i],input[name="otp" i],input[name="totp" i],iframe[title*="captcha" i]']);
      for(let i=0;i<gates.length;i++)if(visible(gates[i]))return 1;
      if(submitted&&apply(connected,submitted,[]))return 0;
      if(account==='script'||account==='script-stable'){
        if(account==='script-stable'){
          // Only a new authenticated control corroborates same-document success.
          if(!submitted||alreadySignedIn||!signedInIndicator())return 0;
        }else if(apply(match,challengeRoute,[url]))return 1;
        const notices=apply(inspect,doc,['h1,h2,[role=alert]']);
        for(let i=0;i<notices.length;i++)
          if(visible(notices[i])&&apply(match,failure,[apply(content,notices[i],[])]))return 1;
      }
      panel=true;
      return 2;
    }
    if(op==='prepare'){
      selected=undefined;
      if(apply(address,doc,[])!==url)return false;
      selected=fieldSelection(apply(active,doc,[]));
      if(!selected||!current(url))return false;
      const {user,pass,identity}=selected;
      if(!pass)return 1;
      const known=(identity||user)&&apply(text.get,identity||user,[]);
      return known&&known.length<=512?known:true;
    }
    if(!current(url))return false;
    const {user,pass,form,identity,control}=selected;
    if(identity&&apply(text.get,identity,[])!==account)return false;
    if(user){const old=apply(text.get,user,[]);if(old&&old!==account)return false;}
    if(op==='check')return true;
    function setValue(node,value){
      apply(text.set,node,[value]);
      apply(dispatch,node,[new EventType('input',{bubbles:true})]);
      apply(dispatch,node,[new EventType('change',{bubbles:true})]);
    }
    if(!pass){
      selected=undefined;
      setValue(user,account);
      return apply(text.get,user,[])===account;
    }
    // Controlled inputs can rerender their neighbors after each input event.
    if(user&&apply(text.get,user,[])!==account)setValue(user,account);
    const canFill=current(url)&&(!user||apply(text.get,user,[])===account)&&
        (!identity||apply(text.get,identity,[])===account);
    selected=undefined;
    if(!canFill)return false;
    if(form&&control!==form)apply(guardSet,guarded,[form,pass]);
    setValue(pass,password);
    return apply(text.get,pass,[])===password&&(!user||apply(text.get,user,[])===account);
  };
}))JS";

class LoginSignals final : public CefV8Handler {
 public:
  LoginSignals(CefRefPtr<CefFrame> frame, std::string token)
      : frame_(frame), token_(std::move(token)) {}
  bool Execute(const CefString&,
               CefRefPtr<CefV8Value>,
               const CefV8ValueList& args,
               CefRefPtr<CefV8Value>&,
               CefString&) override {
    if (args.empty() || !args[0]->IsString() || !frame_->IsValid())
      return true;
    const auto signal = args[0]->GetStringValue();
    if ((signal != "focus" || args.size() != 8) && (signal != "attempt" || args.size() != 6) &&
        (signal != "watch" || args.size() != 2) && (signal != "dismiss" || args.size() != 1))
      return true;
    auto message = CefProcessMessage::Create("feather.login." + signal.ToString());
    auto values = message->GetArgumentList();
    values->SetString(0, token_);
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i]->IsString())
        values->SetString(i, args[i]->GetStringValue());
      else if (args[i]->IsDouble() || args[i]->IsInt())
        values->SetDouble(i, args[i]->GetDoubleValue());
    }
    if (signal == "attempt")
      values->SetDouble(6, static_cast<double>(GetTickCount64()));
    frame_->SendProcessMessage(PID_BROWSER, message);
    return true;
  }

 private:
  CefRefPtr<CefFrame> frame_;
  const std::string token_;
  IMPLEMENT_REFCOUNTING(LoginSignals);
};
class RunUserScripts final : public CefV8Handler {
 public:
  RunUserScripts(std::vector<std::string> scripts, std::string address)
      : scripts_(std::move(scripts)), address_(std::move(address)) {}

  bool Execute(const CefString&, CefRefPtr<CefV8Value>, const CefV8ValueList&,
               CefRefPtr<CefV8Value>&, CefString&) override {
    auto context = CefV8Context::GetCurrentContext();
    auto frame = context ? context->GetFrame() : nullptr;
    auto scripts = std::exchange(scripts_, {});
    if (!frame || !frame->IsMain() || frame->GetURL() != address_)
      return true;
    for (const auto& source : scripts) {
      CefRefPtr<CefV8Value> result;
      CefRefPtr<CefV8Exception> error;
      context->Eval(source, "cytochrome-userscript.js", 1, result, error);
    }
    return true;
  }

 private:
  std::vector<std::string> scripts_;
  std::string address_;
  IMPLEMENT_REFCOUNTING(RunUserScripts);
};

void RunScriptsAtDocument(CefRefPtr<CefV8Context> context, CefRefPtr<CefListValue> scripts) {
  if (!scripts || !scripts->GetSize())
    return;
  CefRefPtr<CefV8Value> url;
  CefRefPtr<CefV8Exception> error;
  if (!context->Eval("location.href", "", 1, url, error) || !url || !url->IsString())
    return;
  const auto address = url->GetStringValue().ToString();
  CefURLParts document;
  if (!user_scripts::ParseAddress(address, document))
    return;
  std::vector<std::string> stages[3];
  for (std::size_t i = 0; i < scripts->GetSize(); ++i) {
    const auto script = scripts->GetDictionary(i);
    const auto timing = script ? script->GetInt("timing") : -1;
    if (timing >= 0 && timing < 3 && script->GetBool("enabled") &&
        user_scripts::Matches(script->GetString("pattern").ToString(), address))
      stages[timing].push_back(script->GetString("code").ToString());
  }
  if (!stages[1].empty() || !stages[2].empty()) {
    constexpr char schedule[] = R"JS((function(end,idle){
      if (end) document.addEventListener('DOMContentLoaded', event => {
        if (event.isTrusted) end();
      });
      if (idle) {
        const scheduleIdle = window.requestIdleCallback.bind(window);
        window.addEventListener('load', event => {
          if (event.isTrusted) scheduleIdle(idle, {timeout:1000});
        });
      }
    }))JS";
    CefRefPtr<CefV8Value> setup;
    if (context->Eval(schedule, "", 1, setup, error) && setup && setup->IsFunction() &&
        context->Enter()) {
      CefV8ValueList args;
      for (int timing : {1, 2})
        args.push_back(stages[timing].empty() ? CefV8Value::CreateNull()
            : CefV8Value::CreateFunction("run", new RunUserScripts(std::move(stages[timing]), address)));
      setup->ExecuteFunctionWithContext(context, nullptr, args);
      context->Exit();
    }
  }
  for (const auto& source : stages[0]) {
    CefRefPtr<CefV8Value> result;
    context->Eval(source, "cytochrome-userscript.js", 1, result, error);
  }
}
}  // namespace

void LoginFillRenderer::OnBrowserCreated(CefRefPtr<CefBrowser> browser,
                                         CefRefPtr<CefDictionaryValue> extra_info) {
  if (extra_info && extra_info->GetBool(devtools_dock::marker))
    devtools_frontends_.insert(browser->GetIdentifier());
  if (extra_info && extra_info->GetType(user_scripts::key) == VTYPE_LIST)
    user_scripts_[browser->GetIdentifier()] = extra_info->GetList(user_scripts::key)->Copy();
}

void LoginFillRenderer::OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) {
  user_scripts_.erase(browser->GetIdentifier());
  devtools_frontends_.erase(browser->GetIdentifier());
}

void LoginFillRenderer::OnContextCreated(CefRefPtr<CefBrowser> browser,
                                         CefRefPtr<CefFrame> frame,
                                         CefRefPtr<CefV8Context> context) {
  if (!frame->IsMain())
    return;
  const auto main = frame->GetV8Context();
  if (!main || !main->IsSame(context))
    return;
  const int id = browser->GetIdentifier();
  documents_.erase(id);
  CefRefPtr<CefV8Exception> error;
  if (devtools_frontends_.contains(id)) {
    CefRefPtr<CefV8Value> install;
    if (frame->GetURL() == devtools_dock::url &&
        context->Eval(kDevToolsHost, "", 1, install, error) && install && install->IsFunction() &&
        context->Enter()) {
      const auto send = CefV8Value::CreateFunction("send", new DevToolsHostMessages(frame));
      install->ExecuteFunctionWithContext(context, nullptr, {send});
      context->Exit();
    }
    return;
  }
  // CEF exposes the underlying HTTP(S) URL even for Blink's source document.
  // Source builds its own gutter and wrap control before its script context is needed.
  CefRefPtr<CefV8Value> source_view;
  if (context->Eval("Boolean(document.querySelector('body > .line-gutter-backdrop + form .line-wrap-control')"
                    " && document.querySelector('body > .source-container > table'))",
                    "", 1, source_view, error) && source_view && source_view->GetBoolValue())
    return;
  CefRefPtr<CefV8Value> initialize;
  if (context->Eval(kFieldAction, "browser://settings/", 1, initialize, error) && initialize &&
      initialize->IsFunction() && context->Enter()) {
    auto token = std::to_string(GetCurrentProcessId()) + "/" + std::to_string(++serial_);
    auto signals = CefV8Value::CreateFunction("featherLoginSignals", new LoginSignals(frame, token));
    auto function = initialize->ExecuteFunctionWithContext(context, nullptr, {signals});
    context->Exit();
    if (function && function->IsFunction())
      documents_.emplace(id, Document{context, function, std::move(token), {}, {}});
  }
  if (const auto scripts = user_scripts_.find(id); scripts != user_scripts_.end())
    RunScriptsAtDocument(context, scripts->second);
}
void LoginFillRenderer::OnContextReleased(CefRefPtr<CefBrowser> browser,
                                          CefRefPtr<CefFrame>,
                                          CefRefPtr<CefV8Context> context) {
  const auto it = documents_.find(browser->GetIdentifier());
  if (it != documents_.end() && it->second.context->IsSame(context))
    documents_.erase(it);
}
bool LoginFillRenderer::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                                 CefRefPtr<CefFrame> frame,
                                                 CefProcessId source,
                                                 CefRefPtr<CefProcessMessage> message) {
  const auto type = message->GetName();
  if (type == devtools_dock::response && source == PID_BROWSER && frame->IsMain() &&
      devtools_frontends_.contains(browser->GetIdentifier()) && frame->GetURL() == devtools_dock::url) {
    const auto context = frame->GetV8Context();
    if (context && context->Enter()) {
      const auto api = context->GetGlobal()->GetValue("InspectorFrontendAPI");
      const auto dispatch = api && api->IsObject() ? api->GetValue("dispatchMessage") : nullptr;
      if (dispatch && dispatch->IsFunction())
        dispatch->ExecuteFunctionWithContext(context, api,
            {CefV8Value::CreateString(message->GetArgumentList()->GetString(0))});
      context->Exit();
    }
    return true;
  }
  if (source != PID_BROWSER || !frame->IsMain() ||
      (type != "feather.login.prepare" && type != "feather.login.check" &&
       type != "feather.login.fill" && type != "feather.login.probe" &&
       type != "feather.login.monitor"))
    return false;
  const auto request = message->GetArgumentList();
  const auto id = request->GetString(0).ToString(), address = request->GetString(1).ToString();
  const bool preparing = type == "feather.login.prepare", checking = type == "feather.login.check";
  const auto current = documents_.find(browser->GetIdentifier());
  if (type == "feather.login.monitor") {
    if (current != documents_.end() && frame->GetURL() == address &&
        request->GetString(0) == current->second.token) {
      auto& doc = current->second;
      auto context = frame->GetV8Context();
      if (context && context->IsSame(doc.context) && context->Enter()) {
        doc.command->ExecuteFunctionWithContext(
            context, nullptr,
            {CefV8Value::CreateString("monitor"), CefV8Value::CreateString(address),
             CefV8Value::CreateString(request->GetBool(2) ? "yes" : "no")});
        context->Exit();
      }
    }
    return true;
  }
  if (type == "feather.login.probe") {
    if (current != documents_.end() && frame->GetURL() == address) {
      auto& doc = current->second;
      auto context = frame->GetV8Context();
      if (context && context->IsSame(doc.context) && context->Enter()) {
        const auto result = doc.command->ExecuteFunctionWithContext(
            context, nullptr,
            {CefV8Value::CreateString("result"), CefV8Value::CreateString(address),
             CefV8Value::CreateString(request->GetBool(3) ? "script-stable"
                                       : request->GetBool(2) ? "script" : "form")});
        auto reply = CefProcessMessage::Create("feather.login.result");
        auto values = reply->GetArgumentList();
        values->SetString(0, id);
        values->SetString(1, doc.token);
        values->SetInt(2, result && result->IsInt() ? result->GetIntValue() : 0);
        context->Exit();
        frame->SendProcessMessage(PID_BROWSER, reply);
      }
    }
    return true;
  }
  std::string token;
  CefString known_account;
  bool identifier_only = false;
  bool ok = false;
  if (current != documents_.end() && address.starts_with("https://") &&
      frame->GetURL() == address) {
    auto& doc = current->second;
    token = doc.token;
    const auto context = frame->GetV8Context();
    if (context && context->IsSame(doc.context) &&
        (preparing || (doc.request == id && doc.address == address &&
                       request->GetString(2) == token && (checking || doc.checked))) &&
        context->Enter()) {
      const auto action = preparing ? "prepare" : checking ? "check" : "fill";
      CefV8ValueList args{CefV8Value::CreateString(action), CefV8Value::CreateString(address)};
      if (!preparing)
        args.push_back(CefV8Value::CreateString(request->GetString(3)));
      if (!preparing && !checking)
        args.push_back(CefV8Value::CreateString(request->GetString(4)));
      const auto result = doc.command->ExecuteFunctionWithContext(context, nullptr, args);
      ok = result && result->IsBool() && result->GetBoolValue();
      if (preparing && result && result->IsInt() && result->GetIntValue() == 1)
        ok = identifier_only = true;
      if (preparing && result && result->IsString()) {
        known_account = result->GetStringValue();
        ok = !known_account.empty() && known_account.length() <= 512;
      }
      context->Exit();
      doc.checked = checking && ok;
      doc.request = ok && (preparing || checking) ? id : std::string{};
      doc.address = ok && (preparing || checking) ? address : std::string{};
    }
  }
  auto reply = CefProcessMessage::Create(preparing  ? "feather.login.prepared"
                                         : checking ? "feather.login.checked"
                                                    : "feather.login.done");
  reply->GetArgumentList()->SetString(0, id);
  reply->GetArgumentList()->SetString(1, token);
  reply->GetArgumentList()->SetBool(2, ok);
  if (preparing) {
    reply->GetArgumentList()->SetString(3, known_account);
    reply->GetArgumentList()->SetBool(4, identifier_only);
  }
  frame->SendProcessMessage(PID_BROWSER, reply);
  return true;
}
