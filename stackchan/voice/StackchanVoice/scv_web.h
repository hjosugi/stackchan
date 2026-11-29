#pragma once

const char kRemoteWeb[] PROGMEM = R"web(<!doctype html>
<html lang="ja"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><meta name="referrer" content="no-referrer">
<title>StackChan 操作</title><style>
*{box-sizing:border-box}body{margin:auto;max-width:34rem;padding:1rem;background:#faf8f3;color:#233329;font:1.0625rem/1.65 system-ui,"Hiragino Sans","Yu Gothic UI","Meiryo",sans-serif}h1{margin:.4rem 0}section{margin:1rem 0;padding:1rem;background:white;border:1px solid #cbd3ca;border-radius:.65rem}h2{font-size:1.05rem;margin:0 0 .6rem}button,input,select{font:inherit;padding:.55rem;min-height:44px;margin:.2rem 0}button{background:#24553e;color:white;border:0;border-radius:.4rem;cursor:pointer}input[type=text],input[type=password]{width:100%}label{display:block}output{display:block;overflow-wrap:anywhere}img{max-width:100%}[hidden]{display:none}
select,input,button{max-width:100%}
</style><main><h1>StackChan</h1><section id="pair"><label>本体に表示された接続キー<input id="key" type="password" autocomplete="off"></label><button id="connect">接続</button></section>
<output id="msg" aria-live="polite"></output><div id="panel" hidden>
<section><h2>本体</h2><output id="state"></output><button data-action="status">状態を更新</button></section>
<section><h2>表情と声</h2><select aria-label="表情" id="face"><option value="happy">笑顔</option><option value="thinking">考え中</option><option value="sad">悲しい</option><option value="neutral">いつもの顔</option></select> <button data-action="set_face">表情を変える</button>
<label>メッセージ<input id="words" type="text" maxlength="100"></label><button data-action="notify">字幕を出す</button> <button data-action="speak">本体で読み上げる（AI 音声）</button></section>
<section id="robot"><h2>首とライト</h2><label>左右（度） <input id="yaw" type="number" min="-90" max="90" value="0"></label><label>上下（度） <input id="pitch" type="number" min="5" max="85" value="40"></label><button data-action="move_head">首を動かす</button>
<label>リングの色 <input id="color" type="color" value="#248050"></label><button data-action="set_led">色を変える</button></section>
<section><h2>リモート表示</h2><label>見るもの <select id="view"><option value="camera_frame">カメラ</option><option value="screen_frame">液晶</option></select></label>
<button id="once">1枚見る</button> <button id="watch" aria-pressed="false">連続表示</button><img id="photo" alt="本体から受信した画像" hidden></section>
<section><h2>直近の検索の出典</h2><button id="sources">出典を表示</button><ul id="links" hidden></ul></section>
</div></main><script>
const el=id=>document.getElementById(id);
let token=location.hash.slice(1);
history.replaceState(null,'',location.pathname);
function request(action,args={},signal){
  return fetch('/api/'+action,{method:'POST',headers:{'Content-Type':'application/json','Authorization':'Bearer '+token},body:JSON.stringify(args),cache:'no-store',redirect:'error',signal});
}
async function call(action,args={}){
  const r=await request(action,args);
  const data=await r.json();
  if(!r.ok)throw Error(data.error||String(r.status));
  return data;
}
function status(d){el('state').textContent='電池 '+d.battery_percent+'%　Wi-Fi '+d.wifi_rssi+' dBm　頭タッチ '+d.head_touches+' 回'+(Number.isFinite(d.temperature_c)?'　'+d.temperature_c.toFixed(1)+' °C / '+Math.round(d.humidity_percent)+' %':'');el('robot').hidden=!d.body;}
async function connect(){
  try{status(await call('status'));el('pair').hidden=true;el('panel').hidden=false;el('msg').textContent='接続しました';}
  catch(e){el('msg').textContent=e.message;el('pair').hidden=false;}
}
el('connect').onclick=()=>{token=el('key').value.trim();el('key').value='';connect();};
if(token)connect();
el('sources').onclick=async()=>{
  const list=el('links'), button=el('sources');
  button.disabled=true;list.replaceChildren();list.hidden=true;
  try{
    const data=await call('sources');
    for(const source of data.sources){
      let url;
      try{url=new URL(source.url);}catch{continue;}
      if(!['https:','http:'].includes(url.protocol)||url.username||url.password)continue;
      const link=document.createElement('a');
      link.href=url.href;link.target='_blank';link.rel='noopener noreferrer';
      link.textContent=source.title||url.hostname;
      const item=document.createElement('li');item.append(link);list.append(item);
    }
    list.hidden=!list.children.length;
    el('msg').textContent=list.hidden?'直近の回答に検索の出典はありません。':list.children.length+'件の出典';
  }catch(e){el('msg').textContent=e.message;}
  finally{button.disabled=false;}
};
for(const btn of document.querySelectorAll('[data-action]'))btn.onclick=async()=>{
 const name=btn.dataset.action;
 const args={move_head:{yaw:Number(el('yaw').value),pitch:Number(el('pitch').value)},set_face:{face:el('face').value},set_led:{rgb:el('color').value.slice(1)},notify:{text:el('words').value},speak:{text:el('words').value}};
 try{btn.disabled=true;el('msg').textContent='実行中…';const d=await call(name,args[name]||{});if(name==='status')status(d);el('msg').textContent='完了';}
 catch(e){el('msg').textContent=e.message;}
 finally{btn.disabled=false;}
};
let streaming=false, generation=0, timer, pending, imageUrl;
function stopView(clearImage=false){
  streaming=false;generation++;clearTimeout(timer);pending?.abort();pending=null;
  el('once').disabled=false;el('watch').textContent='連続表示';el('watch').setAttribute('aria-pressed','false');
  if(clearImage && imageUrl){el('photo').hidden=true;el('photo').removeAttribute('src');URL.revokeObjectURL(imageUrl);imageUrl=null;}
}
async function frame(){
  const turn=generation, view=el('view').value;
  pending=new AbortController();el('once').disabled=true;
  try{
    const r=await request(view,{},pending.signal);
    if(!r.ok)throw Error((await r.json()).error||String(r.status));
    const blob=await r.blob();
    if(generation!==turn)return;
    const previous=imageUrl;
    imageUrl=URL.createObjectURL(blob);el('photo').src=imageUrl;el('photo').hidden=false;
    if(previous)URL.revokeObjectURL(previous);
    el('msg').textContent=(view==='camera_frame'?'カメラ':'本体の液晶')+'　'+new Date().toLocaleTimeString();
    if(streaming)timer=setTimeout(frame,2000);
  }catch(e){if(generation===turn){stopView();el('msg').textContent=e.message;}}
  finally{if(generation===turn){pending=null;el('once').disabled=streaming;}}
}
el('once').onclick=()=>{stopView();frame();};
el('watch').onclick=()=>{if(streaming){stopView();return;}stopView();streaming=true;el('watch').textContent='停止';el('watch').setAttribute('aria-pressed','true');frame();};
el('view').onchange=()=>stopView(true);
document.addEventListener('visibilitychange',()=>{if(document.hidden)stopView(true);});
window.addEventListener('pagehide',()=>stopView(true));
</script></html>)web";
