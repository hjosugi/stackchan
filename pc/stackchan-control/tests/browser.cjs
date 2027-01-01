// All device APIs are mocked: this suite never moves or flashes hardware.
const {chromium} = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
const assert = require('node:assert/strict');
require('node:fs').mkdirSync('.local/stackchan-control/qa', {recursive:true});

async function checkTabLayout(page) {
  for (const width of [320, 800, 1200]) {
    await page.setViewportSize({width, height: 1000});
    for (const scale of [1, 2]) {
      await page.evaluate(s => { document.documentElement.style.fontSize = s * 100 + '%'; }, scale);
      let first;
      for (const pane of ['conversation', 'control', 'settings-panel', 'info', 'launcher']) {
        await page.click(`[data-panel=${pane}]`);
        if (pane === 'info') await page.locator('#listening-counts').waitFor({state:'visible'});
        const layout = await page.evaluate(() => {
          const nav = document.querySelector('.page-switch');
          const panel = document.querySelector('[data-pane]:not([hidden])');
          const bounds = element => {
            const {x, width} = element.getBoundingClientRect();
            return [x, width];
          };
          const buttons = [...nav.querySelectorAll('button')];
          return {
            frame: [document.querySelector('.monitor'), nav, panel, ...buttons].map(bounds),
            fits: document.documentElement.scrollWidth <= innerWidth &&
              buttons.every(el => el.scrollWidth <= el.clientWidth + 1 && el.getBoundingClientRect().height >= 36),
            widths: buttons.map(el => el.getBoundingClientRect().width),
          };
        });
        const context = `${width}px / ${scale * 100}% / ${pane}`;
        assert.ok(layout.fits, 'Content or tab label clipped at ' + context);
        if (first) assert.deepEqual(layout.frame, first, 'Tab switch shifted the layout at ' + context);
        first = layout.frame;
        assert.ok(Math.max(...layout.widths) - Math.min(...layout.widths) < 1, 'Unequal tab widths at ' + context);
        if (width !== 800) await page.screenshot({path: `.local/stackchan-control/qa/layout-${width}-${scale}-${pane}.png`, fullPage: true});
      }
    }
  }
}
async function checkAppearanceAndVideo(browser, mockApi) {
  const page = await browser.newPage();
  const url = process.env.STACKCHAN_UI_URL || 'http://127.0.0.1:8781';
  const icon = require('node:fs').readFileSync('pc/stackchan-control/static/stackchan-face.png');
  let receive = true;
  try {
    await page.route('**/api/**', route => {
      if (!new URL(route.request().url()).pathname.startsWith('/api/video/')) return mockApi(route);
      return receive ? route.fulfill({contentType:'image/png', body:icon})
        : route.fulfill({status:503,json:{error:'映像の応答待ち'}});
    });
    await page.goto(url + '/#settings-panel');
    const size = page.locator('#site-text-size');
    assert.equal(await size.evaluate(el => getComputedStyle(el).fontSize), '16px');
    await size.selectOption('large');
    await page.reload();
    assert.equal(await size.inputValue(), 'large');
    assert.equal(await size.evaluate(el => getComputedStyle(el).fontSize), '18px');
    await size.selectOption('small');
    assert.equal(await size.evaluate(el => getComputedStyle(el).fontSize), '15px');
    await size.selectOption('normal');
    const response = await page.request.get(await page.locator('link[rel=icon]').getAttribute('href')
      .then(path => new URL(path, url).href));
    assert.ok(response.ok() && (await response.body()).equals(icon), 'Face icon is served');

    const geometry = () => page.evaluate(() => {
      const top = document.querySelector('.monitor').getBoundingClientRect().top;
      return ['.video-frame','.monitor-footer','#face-home','.monitor'].map(selector => {
        const {x, y, width, height} = document.querySelector(selector).getBoundingClientRect();
        return [x, y - top, width, height];
      });
    });
    for (const width of [320, 800, 1200]) {
      await page.setViewportSize({width, height:950});
      for (const percent of [100, 200]) {
        await page.evaluate(p => { document.documentElement.style.fontSize = p + '%'; }, percent);
        await page.locator('#video-image').waitFor({state:'visible'});
        const baseline = await geometry();
        receive = false;
        await page.locator('[data-video=camera]').click();
        await page.locator('#video-placeholder').waitFor({state:'visible'});
        assert.deepEqual(await geometry(), baseline, 'Switching shrank the video panel');
        await page.waitForFunction(() => document.querySelector('#video-state').textContent==='未受信');
        assert.deepEqual(await geometry(), baseline, 'Video error shifted controls');
        assert.ok(await page.locator('#video-placeholder').evaluate(el => {
          const message = el.querySelector('#video-error').getBoundingClientRect();
          const bounds = el.getBoundingClientRect();
          return message.top >= bounds.top && message.bottom <= bounds.bottom + 1;
        }), 'Video error clipped at ' + width + 'px, ' + percent + '%');
        await page.click('#video-toggle');
        assert.deepEqual(await geometry(), baseline, 'Pausing shifted controls');
        receive = true;
        await page.locator('[data-video=face]').click();
        await page.click('#video-toggle');
        await page.locator('#video-image').waitFor({state:'visible'});
        assert.deepEqual(await geometry(), baseline, 'Resuming shifted controls');
      }
    }
  } finally { await page.close(); }
}

// Keep voice policy and the budget independent of the success or timing of passive reads.
async function checkVoiceAndBudget(browser, mockApi) {
  const page = await browser.newPage();
  const url = process.env.STACKCHAN_UI_URL || 'http://127.0.0.1:8781';
  const voice = {sleep_enabled:true, sleep_after_s:180, dim_percent:10, history_mode:2,
    autonomy_mode:0, autonomy_interval_s:60, sensor_actions:[1,0,0,1,0,0,0],
    voice_mode:3, wake_only:1, save_state:'saved'};
  const budget = {monthly_usd:0, limit_usd:10, week:1, week_limit:4000, week_used:3960,
    month_limit:16000, month_used:3960, next_reset:1799383680, reserve:40, reason:''};
  let offline=true, failBudget=true, hold=false, late, loseAck=false, posts=0;
  const tab = name => page.click('[data-panel='+name+']');
  const text = (selector, value) => page.waitForFunction(([id, part]) => {
    const node = document.querySelector(id);
    return !node.hidden && node.textContent.includes(part);
  }, [selector, value]);
  try {
    await page.route('**/api/**', route => {
      const req = route.request(), path = new URL(req.url()).pathname;
      if (path === '/api/status') {
        if (offline) return route.abort('failed');
        const json = {version:'0.8.0', plugins_mask:1535, active:false, servo_ready:true,
          hands_free:voice.voice_mode >= 2, wake_word:voice.wake_only ? 'trigger' : 'device', microphone_running:true};
        if (hold) { late = () => route.fulfill({json}); return; }
        return route.fulfill({json});
      }
      if (path === '/api/behavior') {
        if (req.method() === 'POST') {
          posts++;
          Object.assign(voice, req.postDataJSON());
          if (loseAck) { offline=true; return route.abort('failed'); }
        }
        if (offline) return route.abort('failed');
        return route.fulfill({json:voice});
      }
      if (path === '/api/budget') return failBudget ? route.fulfill({status:503,json:{error:'読取失敗'}})
        : route.fulfill({json:budget});
      return mockApi(route);
    });
    await page.goto(url);
    await text('#connection','未接続');
    assert.doesNotMatch(await page.innerText('#voice-help'), /未導入/);
    assert.equal(await page.inputValue('#voice-mode'), '');
    offline=false;
    await text('#chat-budget','読取失敗');
    assert.ok(await page.locator('#voice-guide').isHidden());
    failBudget=false;
    await page.evaluate(()=>panels.shown.conversation());
    await text('#chat-budget','残り 40 ');
    await text('#voice-guide','待機中の音声は送りません');
    await text('#voice-guide','タップするか');
    assert.match(await page.innerText('#voice-guide'),/頭をタッチ/);
    assert.doesNotMatch(await page.innerText('#voice-guide'),/ゆらす/);
    await tab('settings-panel');
    await page.waitForSelector('#wake-only');
    await page.selectOption('#voice-mode','1');
    assert.match(await page.innerText('#wake-hint'), /頭のタッチ/);
    await page.uncheck('#wake-only');
    assert.match(await page.innerText('#wake-hint'), /ゆれ/);
    await page.selectOption('#voice-mode','3');
    hold=true;
    await page.waitForRequest('**/api/status');
    await page.click('#voice-save');
    await text('#voice-state','保存済み');
    await tab('conversation');
    await text('#chat-budget','残り 40 ');
    assert.match(await page.innerText('#chat-budget'), /40未満で停止/);
    await text('#voice-guide','待機中も');
    hold=false;
    await late();
    await page.waitForFunction(()=>!polling);
    assert.match(await page.innerText('#voice-guide'), /待機中も/);
    for (const [week,month,period] of [[3960.01,3960.01,'第1週'],[0,15960.01,'請求期間']]) {
      Object.assign(budget,{week_used:week,month_used:month});
      await page.evaluate(()=>panels.shown.conversation());
      await text('#chat-budget',period);
      await text('#chat-budget','39.99');
      assert.match(await page.innerText('#chat-budget'), /送信を停止中/);
      assert.ok(await page.locator('#voice-guide').isHidden());
    }
    await tab('settings-panel');
    await text('#wake-hint','送信を停止中');
    // A failed read after a stop cannot be interpreted as a replenished balance.
    failBudget=true;
    await tab('conversation');
    await text('#chat-budget','読取失敗');
    assert.ok(await page.locator('#voice-guide').isHidden());
    await tab('settings-panel');
    await text('#wake-hint','利用枠を確認できません');
    failBudget=false;
    Object.assign(budget,{next_reset:0,reason:'時刻未同期'});
    await tab('conversation');
    await text('#chat-budget','時刻未同期');
    assert.doesNotMatch(await page.innerText('#chat-budget'),/39.99/);
    Object.assign(budget,{next_reset:1799383680,month_used:0,reason:''});
    await page.evaluate(()=>panels.shown.conversation());
    await text('#chat-budget','残り 4,000');
    assert.ok(await page.locator('#voice-guide').isVisible());

    // The device saved the change, but both the acknowledgement and status were lost.
    loseAck=true;
    await tab('settings-panel');
    await page.check('#wake-only');
    await page.click('#voice-save');
    await text('#connection','未接続');
    await tab('conversation');
    offline=false;
    await text('#connection','接続中');
    await text('#voice-guide','タップするか');
    await page.locator('#voice-draft').waitFor({state:'hidden'});
    assert.equal(posts,2,'A lost acknowledgement must not trigger another write');
    assert.equal(voice.wake_only,1);
  } finally { await page.close(); }
}

(async () => {
 const browser = await chromium.launch({headless:true,args:['--mute-audio'], ignoreDefaultArgs:['--hide-scrollbars'], executablePath:process.env.PLAYWRIGHT_CHROMIUM});
 try {
 const page = await browser.newPage({viewport:{width:1200,height:950}});
 const errors=[]; page.on('pageerror',error=>errors.push(error.message));
 let config={transport:'wifi',wifi_host:'192.168.1.42',ble_address:''};
 let status={ok:true,servo_ready:true,active:false,yaw:0,pitch:45,reason:'idle',wifi_connected:true,wifi_ip:'192.168.1.42'};
 let heldStatus, holdStatus=false, heldVideo, holdVideo=false, failStatus=false, holdStop=false, heldStop, chatPosts=0;
 let commands=[]; let chatId=0; let chatText=''; let packageAction=null; let packagePosts=0;
 let timer={state:'idle',revision:0,label:'',duration_ms:0,remaining_ms:0,lights:true};
 let microphone={gain:100,sensitivity:3,silence_ms:1000,wait_start_ms:4000,max_record_ms:8000,save_state:'saved'}; let microphonePosts=0;
 let listeningStats = null, statsRange;
 let budget = null, budgetReads = 0, failBudget=false, failUsage=false, failBehavior=false;
 let card = {}, failRemoval = false;
 let behavior={sleep_enabled:true,sleep_after_s:180,dim_percent:10,history_mode:2,voice_mode:0,autonomy_mode:0,autonomy_interval_s:60,save_state:'saved',asleep:false,autonomy_paused:true};
 let memories=[{entry_id:1,text:'画面検証用の記憶',kind:'preference',manual:false,updated:1796210000,mentions:1,strength:80,importance:40}], memoryPosts=0, organizeMode=0;
 let display={font_size:12,bubble_width:160,scroll_speed:38,save_state:'saved'};
 let sensors={head_ready:true,imu_ready:true,light_ready:false,head:[0,2,0],accel_g:1.01,proximity:0,lux:0,last_event:'',last_action:0,last_event_age_ms:0,event_counts:[0,0,0,0,0,0,0]};
 const catalog=require('node:fs').readFileSync('stackchan/voice/plugins.json','utf8');
 const plugins={catalog:JSON.parse(catalog),selected:JSON.parse(catalog).filter(p=>p.default!==false).map(p=>p.id),installed:JSON.parse(catalog).filter(p=>p.bit<9).map(p=>p.id)};
 await page.addInitScript(()=>{
   window.SpeechRecognition=class {
     start(){this.onstart?.();window.finishVoice=()=>{this.onresult?.({results:[[{transcript:'音声でこんにちは'}]]});this.onend?.()}}
     stop(){this.onend?.()}
   };
 });
 const mockApi=async route=>{
   const request=route.request(), path=new URL(request.url()).pathname;
   let body;
   if(path==='/api/assistant'){await route.fulfill({json:{name:'スタックちゃん',save_state:'saved'}});return;}
   if(path==='/api/people'){await route.fulfill({json:{local:true,enabled:false,names:[]}});return;}
   if(path==='/api/memory' && failRemoval && request.method()==='POST'){await route.abort('failed');return;}
   if(path==='/api/memory'){if(request.method()==='POST'){const action=request.postDataJSON();if(action.action==='config'){organizeMode=action.organize_mode;await route.fulfill({json:{ok:true}});return;}memoryPosts++;if(action.action==='delete')memories=[];await route.fulfill({json:{removed:0}});}else await route.fulfill({json:{available:true,count:memories.length,capacity:8192,percent:0,organize_mode:organizeMode?'ask':'auto',organize_needed:false,save_state:'saved',offset:0,page:20,entries:memories,self:{mood:30,energy:55,curiosity:62,expected_reward:12,learning_rate:17,rewards:4,salience:[35,25,25],kind_bias:[20,25,30,15,10]}}});return;}
   if(path==='/api/history') {await route.fulfill({json:{entries:[]}});return;}
   if(path==='/api/behavior') {
     if(failBehavior && request.method()==='POST'){await route.abort('failed');return;}
     if(request.method()==='POST')behavior={...behavior,...request.postDataJSON()};await route.fulfill({json:behavior});return;}
   if(path==='/api/hardware') {await route.fulfill({json:{version:'0.3.0',battery_percent:85,battery_mv:4050,charge_state:'charging',sd_mounted:false,age_ms:100,...card}});return;}
   if(path==='/api/usage') {if(failUsage){await route.abort('failed');return;}await route.fulfill({json:{time_ready:true,partial:true,input_tokens:100,cached_input_tokens:20,output_tokens:10,stt_ms:0,calls:1,listening_supported:!!listeningStats,budget_supported:!!budget}});return;}
   if(path==='/api/budget') {budgetReads++; if(failBudget){await route.abort('failed');return;} await route.fulfill({json:budget});return;}
   if(path==='/api/listening-stats'){
     statsRange=Object.fromEntries(new URL(request.url()).searchParams);
     await route.fulfill({json:listeningStats});return;
   }

   if(path==='/api/display') { if(request.method()==='POST')display={...display,...request.postDataJSON()}; await route.fulfill({json:display});return; }
   if(path==='/api/chat/reset') { await route.fulfill({json:{ok:true}});return; }
   if(path==='/api/microphone') {
     if(request.method()==='POST'){microphonePosts++;microphone={...microphone,...request.postDataJSON()};}
     await route.fulfill({json:microphone});return;
   }
   if(path==='/api/packages') {
     if(request.method()==='POST') {
       packagePosts++;
       packageAction=request.postDataJSON();
       if(packageAction.package==='stackchan-voice' && packageAction.action==='install') plugins.installed=packageAction.plugins;
     }
     const packages=[
       {id:'stackchan-voice',name:'AKFW ファームウェア',version:'0.4.0',device_version:'0.4.0',program_matches:true,actions:[{id:'build',label:'PCでビルドのみ'},{id:'install',label:'USBで本体に書き込む'}]},
       {id:'stackchan-docs',name:'説明書',installed:'生成済み',url:'/docs/',actions:[{id:'build',label:'説明書を更新する'}]}
     ];
     await route.fulfill({json:{plugins,packages,local_operator:true,job:packageAction?{...packageAction,state:'done',log:'確認完了'}:null}});
     return;
   }
   if(path==='/api/status' && holdStatus){holdStatus=false;heldStatus={route,body:{...status}};return;}
   if(path==='/api/status' && failStatus){await route.fulfill({status:502,json:{error:'接続断テスト'}});return;}
   if(path.startsWith('/api/video/') && holdVideo){heldVideo=route;return;}
   if(path.startsWith('/api/video/')) { await route.fulfill({status:503,json:{error:'映像の接続テスト'}}); return; }
   if(path==='/api/chat'){
     if(request.method()==='POST'){chatPosts++;chatId++;chatText=request.postDataJSON().text;body={chat_id:chatId,chat_state:'pending'};}
     else body={chat_id:chatId,chat_state:'done',answer:'こんにちは。いっしょにおはなししよう。',input_tokens:100,cached_input_tokens:20,output_tokens:10};
     await route.fulfill({json:body});return;
   }
   if(path==='/api/config'){
     if(request.method()==='POST') config=request.postDataJSON();
     body={config,connected:true,status};
   }else if(path==='/api/scan') body={devices:[{name:'Stackchan Remote',address:'00:11:22:33:44:55'}]};
   else if(path==='/api/command'){
     const command=request.postDataJSON(); commands.push(command);
     if(command.op==='timer'){
       if(command.action!=='status'){
         assert.equal(command.revision,timer.revision);
         timer.revision++;status.timer_rev=timer.revision;
         if(command.action==='start')timer={...timer,state:'running',duration_ms:command.seconds*1000,remaining_ms:command.seconds*1000,label:command.label};
         if(command.action==='pause')timer.state='paused';
         if(command.action==='resume')timer.state='running';
         if(command.action==='snooze')timer={...timer,state:'running',duration_ms:300000,remaining_ms:300000};
         if(command.action==='cancel')timer.state='idle';
       }
       await route.fulfill({json:timer});return;
     }
     if(command.op==='mic_calibrate'||command.op==='mic_cancel'){
       const trial=microphone.calibration;
       if(command.op==='mic_cancel'){
         if(command.trial_id!==trial.id)throw Error('Wrong microphone test cancelled');
         trial.state='cancelled';
       } else microphone.calibration={id:trial.id+1,name:trial.name,state:'preparing',level_only:command.level_only,room:0,peak:0};
       await route.fulfill({json:microphone});return;
     }
     if(['sleep','wake','autonomy_resume','autonomy_pause'].includes(command.op)) {behavior.asleep=command.op==='sleep';await route.fulfill({json:behavior});return;}
     if(command.op==='sensors'||command.op==='sensor_test'){
       if(command.op==='sensor_test'){
         const ix=['head_tap','head_stroke','head_hold','shake','hand_over','room_dark','room_bright'].indexOf(command.event);
         sensors={...sensors,last_event:command.event,last_action:behavior.sensor_actions[ix],last_event_age_ms:0,last_delay_ms:23};
         sensors.event_counts[ix]++;
       }
       await route.fulfill({json:sensors});return;
     }
     if(command.op==='stop' && holdStop){holdStop=false;heldStop=route;return;}
     if(command.op==='move'||command.op==='home') status={...status,active:true,reason:'moving'};
     if(command.op==='stop') status={...status,active:false,reason:'stopped'};
     body=status;
   } else body=status;
   await route.fulfill({json:body});
 };
 await page.route('**/api/**',mockApi);
 await page.goto((process.env.STACKCHAN_UI_URL || 'http://127.0.0.1:8781'));
 await page.waitForFunction(()=>!document.querySelector('#controls').disabled);
 assert.equal(await page.locator('#desk-timer').isVisible(),false);
 Object.assign(status,{timer_rev:0,hands_free:true,wake_word:'device',microphone_running:true});
 await page.waitForSelector('#timer-start');
 assert.equal(await page.textContent('#voice-activity'),'呼びかけ待ち');
 assert.match(await page.innerText('#voice-guide'),/待機中.*送る設定/);
 status.wake_word='trigger';
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='「ハイ、スタックチャン」の合図待ち');
 assert.match(await page.innerText('#voice-guide'),/どうぞ.*1回.*待機中の音声は送りません/);
 assert.match(await page.textContent('#name-hint'),/合図は.*スタックチャン/);
 status.wake_word='no_trigger';
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='合図を検出できません');
 assert.match(await page.innerText('#voice-guide'), /待機中の音声は送りません。タップ/);
 Object.assign(status,{wake_word:'trigger',loop_stage:'recording'});
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='マイクで録音中');
 status.loop_stage='chat';
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='返事を準備中');
 Object.assign(status,{wake_word:'device',loop_stage:'record'});
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='マイクで録音中');
 Object.assign(status,{loop_stage:'transcribe',loop_age_ms:6000});
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='音声認識中');
 status.loop_age_ms=13200;
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='録音済み・音声認識を約7秒待っています');
 status.loop_stage='reply';
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='返事を準備中');
 status.loop_age_ms=16700;
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='返事を準備中（約3秒）');
 status.loop_age_ms=800;
 await page.waitForFunction(()=>document.querySelector('#voice-activity').textContent==='返事を準備中');
 status.loop_stage='wake:listen';
 await page.fill('#timer-label','水を飲む');
 await page.fill('#timer-amount','3');
 await page.click('#timer-start');
 await page.waitForSelector('#timer-live');
 assert.equal(timer.duration_ms,180000);
 assert.ok((await page.textContent('#timer-detail')).includes('水を飲む'));
 await page.click('#timer-change');
 await page.waitForFunction(()=>document.querySelector('#timer-change').textContent==='再開する');
 await page.click('#timer-change');
 await page.waitForFunction(()=>document.querySelector('#timer-change').textContent==='一時停止');
 timer.state='done';timer.remaining_ms=0;status.timer_rev=++timer.revision;
 await page.waitForFunction(()=>document.querySelector('#timer-change').textContent==='5分後にもう一度');
 assert.equal(await page.textContent('#timer-clock'),'00:00');
 await page.click('#timer-change');
 await page.waitForFunction(()=>document.querySelector('#timer-change').textContent==='一時停止');
 assert.equal(timer.duration_ms,300000);
 await page.click('#timer-stop');await page.waitForSelector('#timer-setup');
 assert.equal(timer.state,'idle');
 await page.screenshot({path:'.local/stackchan-control/qa/desktop.png',fullPage:true});
 await page.click('[data-panel=control]');
 const stick=page.locator('#joystick'); const box=await stick.boundingBox();
 await page.mouse.move(box.x+box.width/2,box.y+box.height/2);
 await page.mouse.down(); await page.mouse.move(box.x+box.width*.75,box.y+box.height*.3);
 await page.waitForTimeout(350); await page.mouse.up(); await page.waitForTimeout(250);
 if(!commands.some(c=>c.op==='move')||commands.at(-1).op!=='stop') throw Error('Pointer release must stop: '+JSON.stringify({commands,errors}));
 await page.click('[data-panel=settings-panel]');
 await page.selectOption('#transport','ble');
 await page.click('#scan'); await page.waitForFunction(()=>document.querySelector('#ble-device').value!=='');
 await page.click('#connect'); await page.waitForFunction(()=>document.querySelector('#connection').textContent.includes('Bluetooth'));
 await page.click('[data-panel=control]');
 await page.locator('#joystick').focus(); await page.keyboard.down('ArrowRight'); await page.waitForTimeout(250); await page.keyboard.up('ArrowRight'); await page.waitForTimeout(200);
 if(commands.at(-1).op!=='stop') throw Error('Key release must stop');
 await page.click('[data-panel=settings-panel]');
 await page.selectOption('#transport','wifi'); await page.click('#connect');
 await page.waitForFunction(()=>document.querySelector('#connection').textContent.includes('Wi-Fi'));
 await page.click('[data-panel=conversation]');
 await page.click('[data-panel=settings-panel]');
 await page.waitForFunction(()=>!document.querySelector('#microphone-fields').disabled);
 await page.locator('#mic-gain').fill('150'); await page.selectOption('#mic-sensitivity','4'); await page.selectOption('#mic-silence','1500');
 await page.click('#mic-save');
 await page.waitForFunction(()=>document.querySelector('#mic-state').textContent.startsWith('本体に保存'));
 if(microphone.gain!==150||microphone.sensitivity!==4||microphone.silence_ms!==1500||microphonePosts!==1)throw Error('Microphone save');
 microphone={...microphone,gain:125,sensitivity:2}; // A setting changed on the robot.
 await page.waitForFunction(()=>document.querySelector('#mic-gain').value==='125');
 await page.locator('#mic-gain').fill('200'); microphone={...microphone,gain:175};
 await page.waitForTimeout(2300);
 if(await page.locator('#mic-gain').inputValue()!=='200')throw Error('Microphone draft overwritten');
 await page.click('#mic-reload'); await page.waitForFunction(()=>document.querySelector('#mic-gain').value==='175');
 await page.click('#mic-defaults');
 if(microphone.gain!==175)throw Error('Microphone defaults saved without review');
 await page.click('#mic-save'); await page.waitForFunction(()=>!document.querySelector('#mic-save').disabled);
 if(microphone.gain!==100||microphone.sensitivity!==3||microphone.silence_ms!==1000)throw Error('Microphone defaults');
 if(await page.locator('#mic-trial').isVisible())throw Error('Calibration shown on old firmware');
 assert.ok(await page.isHidden('#mic-source-row') && !('source' in microphone));
 assert.ok(await page.isHidden('#mic-live-level') && await page.isHidden('#mic-last-call'));
 microphone.source='internal';
 microphone.calibration={id:0,name:'すたっくちゃん',state:'idle'};
 await page.waitForSelector('#mic-trial');
 if(!await page.locator('#trial-start').isDisabled())throw Error('Mic test with voice disabled');
 await page.waitForFunction(()=>!document.querySelector('#display-fields').disabled);
 await page.selectOption('#display-font','24');await page.selectOption('#display-width','280');await page.selectOption('#display-speed','20');
 await page.click('#display-save');await page.waitForFunction(()=>document.querySelector('#display-state').textContent==='本体に保存済み。');
 if(display.font_size!==24||display.bubble_width!==280||display.scroll_speed!==20)throw Error('Display settings');
 await page.waitForFunction(()=>!document.querySelector('#behavior-fields').disabled);
 assert.equal(await page.locator('#wake-only').isVisible(),false);
 assert.equal(await page.locator('#voice-lights').isVisible(),false);
 await page.selectOption('#history-mode','0');await page.selectOption('#sleep-after','60');await page.selectOption('#sleep-dim','5');
 await page.getByRole('button',{name:'動作設定を保存する',exact:true}).click();
 await page.waitForFunction(()=>!document.querySelector('#behavior-fields').disabled);
 if(behavior.history_mode!==0 || behavior.sleep_after_s!==60 || behavior.dim_percent!==5 || behavior.voice_mode!==0)throw Error('Behavior settings');
 // 旧版の未対応項目は送らず、対応機種でも呼びかけを有効にするまで隠す。
 assert.ok(!('follow_mode' in behavior) && !('follow_minutes' in behavior));
 Object.assign(behavior,{follow_mode:1,follow_minutes:3});
 if(!await page.locator('#follow-mode').isDisabled())throw Error('Follow mode enabled without calls');
 status={...status,plugins_mask:511|1024};
 await page.waitForFunction(()=>!document.querySelector('#voice-mode option[value="3"]').disabled);
 await page.selectOption('#voice-mode','3');
 await page.waitForFunction(()=>!document.querySelector('#follow-mode').disabled && !document.querySelector('#follow-minutes').disabled);
 await page.selectOption('#follow-mode','2');
 if(!await page.locator('#follow-minutes').isDisabled())throw Error('Follow wait enabled for absolute follow');
 await page.selectOption('#follow-mode','1');await page.selectOption('#follow-minutes','5');
 await page.locator('#voice-save').click();
 await page.waitForFunction(()=>!document.querySelector('#voice-fields').disabled);
 if(behavior.voice_mode!==3 || behavior.follow_mode!==1 || behavior.follow_minutes!==5)throw Error('Follow settings');
 assert.ok(!('wake_only' in behavior) && !('voice_lights' in behavior));
 Object.assign(behavior,{wake_only:0,voice_lights:1});
 await page.waitForSelector('#wake-only');
 assert.ok(await page.isChecked('#voice-lights'));
 await page.check('#wake-only');await page.uncheck('#voice-lights');
 for (const id of ['wake-only','voice-mode']) {
   const style=await page.locator('#'+id).evaluate(el=>[getComputedStyle(el).appearance,getComputedStyle(el).backgroundImage]);
   assert.deepEqual(style,['auto','none'],'Use native marks under the management page CSP');
 }
 assert.ok(await page.isDisabled('#follow-mode') && await page.isDisabled('#follow-minutes'));
 assert.ok((await page.textContent('#wake-hint')).includes('どうぞ'));
 assert.ok(await page.locator('#follow-fields').isHidden());
 assert.match(await page.innerText('#voice-state'),/未保存.*毎回/);
 assert.match(await page.innerText('#wake-hint'),/保存後/);
 failBehavior=true;
 await page.click('#voice-save');
 await page.waitForFunction(()=>document.querySelector('#voice-state').textContent.includes('保存を確認できません'));
 await page.waitForFunction(()=>document.querySelector('#voice-state').textContent.includes('毎回'));
 assert.equal(behavior.wake_only,0);
 await page.click('[data-panel=conversation]');
 assert.match(await page.innerText('#voice-draft'),/保存を確認できません/);
 await page.click('[data-panel=settings-panel]');
 failBehavior=false;
 // A sleep change must not accidentally submit a draft voice setting.
 await page.selectOption('#sleep-after','180');
 await page.click('#behavior-form button[type=submit]');
 await page.waitForFunction(()=>!document.querySelector('#behavior-fields').disabled);
 assert.equal(behavior.wake_only,0);
 assert.ok(await page.isChecked('#wake-only'));
 assert.match(await page.innerText('#voice-state'),/毎回/);
 await page.locator('#voice-save').click();
 await page.waitForFunction(()=>!document.querySelector('#voice-fields').disabled);
 assert.equal(behavior.wake_only,1);assert.equal(behavior.voice_lights,0);
 assert.match(await page.innerText('#voice-state'),/保存済み.*合図限定/);
 assert.ok(await page.locator('#voice-draft').isHidden());
 assert.equal(behavior.follow_minutes,5);
 await page.waitForSelector('#sensor-trigger-hint');
 await page.uncheck('#wake-only');await page.check('#voice-lights');
 assert.ok(await page.isEnabled('#follow-mode') && await page.isEnabled('#follow-minutes'));
 await page.locator('#voice-save').click();
 await page.waitForFunction(()=>!document.querySelector('#voice-fields').disabled);
 assert.equal(behavior.wake_only,0);assert.equal(behavior.voice_lights,1);
 microphone.listening={peak:620,threshold:350,result:'short',age_s:2,voiced_ms:96,stt_ms:0};
 const waitCall=text=>page.waitForFunction(t=>document.querySelector('#mic-last-call').textContent.includes(t),text);
 await waitCall('96ミリ秒');
 assert.match(await page.textContent('#mic-live-level'),/620.*350/);
 assert.match(await page.textContent('#mic-last-call'),/合計 96ミリ秒.*間が空いた.*送信しませんでした/);
 assert.match(await page.textContent('#mic-sensitivity-help'),/周囲の音.*1段下げて/);
 microphone.listening.result='noise';
 await page.click('#mic-reload');
 await waitCall('一定の音');
 assert.doesNotMatch(await page.textContent('#mic-last-call'),/音声認識/);
 for(const [result,text] of [['empty','言葉を聞き取れません'],['no_name','呼び名から'],['error','失敗'],['called','呼び名を聞き取りました'],['follow','続きの言葉']]){
   Object.assign(microphone.listening,{result,stt_ms:7782});
   await page.click('#mic-reload');
   await waitCall(text);
   assert.match(await page.textContent('#mic-last-call'),/7\.8秒/);
 }
 delete microphone.listening;
 await page.click('#mic-reload');
 await page.waitForSelector('#mic-last-call',{state:'hidden'});
 assert.ok(await page.isHidden('#mic-live-level'));
 const waitTrial=text=>page.waitForFunction(text=>document.querySelector('#trial-status').textContent.includes(text),text);
 await page.click('#trial-level');await waitTrial('周囲の音');
 assert.match(await page.innerText('#trial-instruction'),/送信しません/);
 assert.ok(await page.locator('#trial-phrase').isHidden());
 if(!microphone.calibration.level_only || !await page.locator('#mic-save').isDisabled())throw Error('Local microphone mode');
 await page.click('#trial-cancel');await waitTrial('中止しました');
 await page.click('#trial-start');await waitTrial('周囲の音');
 assert.match(await page.innerText('#trial-instruction'),/音声認識に送ります/);
 if(microphone.calibration.level_only || !await page.locator('#trial-phrase').textContent().then(t=>t.includes('すたっくちゃん、おはよう')))throw Error('Calibration phrase');
 Object.assign(microphone.calibration,{state:'recording',room:54,peak:620});
 await waitTrial('話してください');
 microphone.calibration.state='recognizing';await waitTrial('照合');
 if(await page.locator('#trial-cancel').isVisible())throw Error('Promised cancellation after sending');
 Object.assign(microphone.calibration,{state:'mismatch',suggested:4});
 await waitTrial('一致しません');
 if(await page.locator('#trial-apply').isVisible()||microphonePosts!==2)throw Error('Unverified microphone result accepted');
 await page.click('#trial-start');await waitTrial('周囲の音');
 Object.assign(microphone.calibration,{state:'matched',suggested:4,room:52,peak:390,levels:24,stt_ms:7782});
 await waitTrial('推奨感度');
 if(!(await page.locator('#trial-readings').textContent()).includes('7.8秒'))throw Error('STT duration missing');
 await page.click('#trial-apply');
 if(await page.locator('#mic-sensitivity').inputValue()!=='4'||microphonePosts!==2||!await page.locator('#trial-start').isDisabled())throw Error('Mic suggestion must be a draft');
 await page.click('#mic-save');await page.waitForFunction(()=>!document.querySelector('#microphone-fields').disabled);
 if(microphone.sensitivity!==4||microphonePosts!==3||microphone.gain!==100)throw Error('Mic recommendation save');
 await page.locator('#mic-gain').fill('125');
 await page.click('#mic-undo');
 if(await page.locator('#mic-sensitivity').inputValue()!=='3'||await page.locator('#mic-gain').inputValue()!=='125'||microphonePosts!==3)throw Error('Undo must only update the sensitivity draft');
 await page.click('#mic-reload');
 await page.waitForFunction(()=>document.querySelector('#mic-sensitivity').value==='4');
 await page.selectOption('#mic-source','pdm_b');
 assert.equal(microphone.source,'internal');
 assert.ok(await page.isDisabled('#trial-level'));
 await page.click('#mic-save');
 await page.waitForFunction(()=>!document.querySelector('#microphone-fields').disabled);
 assert.equal(microphone.source,'pdm_b');
 assert.equal(microphone.sensitivity,4);
 await page.click('#mic-defaults');
 assert.equal(await page.inputValue('#mic-source'),'pdm_b');
 await page.click('#mic-reload');
 await page.waitForFunction(()=>document.querySelector('#mic-sensitivity').value==='4');
 await page.selectOption('#mic-source','internal');
 await page.click('#mic-save');
 await page.waitForFunction(()=>!document.querySelector('#microphone-fields').disabled);
 assert.equal(microphone.source,'internal');
 await page.click('#mic-reload');
 await page.waitForFunction(()=>document.querySelector('#mic-sensitivity').value==='4');
 // 0.7.5 までの本体はセンサーの動作を返さない。更新を促し、選べない。
 if(!await page.locator('#sensor-save').isDisabled())throw Error('Sensor actions enabled on old firmware');
 behavior={...behavior,sensor_actions:[1,3,3,4,2,0,0]};
 await page.waitForFunction(()=>!document.querySelector('#sensor-fields').disabled && document.querySelector('#sensor-action-0').value==='1');
 await page.waitForFunction(()=>document.querySelector('#sensor-head').textContent.includes('中 2') && document.querySelector('#sensor-light').textContent.includes('見つかりません'));
 assert.ok(await page.locator('[data-sensor-test=hand_over]').isDisabled());
 assert.ok(await page.locator('[data-sensor-test=shake]').isEnabled());
 sensors={...sensors,light_ready:true,proximity:37,lux:16,head_errors:2,imu_errors:0,light_errors:1};
 await page.waitForFunction(()=>!document.querySelector('[data-sensor-test=hand_over]').disabled);
 assert.match(await page.locator('#sensor-light').textContent(),/37.*16\.0 lux/);
 assert.match(await page.locator('#sensor-light').textContent(),/読み取り失敗 1回/);
 assert.match(await page.locator('#sensor-head').textContent(),/読み取り失敗 2回/);
 assert.doesNotMatch(await page.locator('#sensor-accel').textContent(),/読み取り失敗/);
 sensors={...sensors,light_ready:false};
 await page.waitForFunction(()=>document.querySelector('[data-sensor-test=hand_over]').disabled);
 await page.selectOption('#sensor-action-2','5');
 if(!await page.locator('[data-sensor-test=head_tap]').isDisabled())throw Error('Sensor test allowed with unsaved actions');
 await page.click('#sensor-save');
 await page.waitForFunction(()=>document.querySelector('#sensor-state').textContent==='本体に保存済み。');
 if(behavior.sensor_actions.join()!=='1,3,5,4,2,0,0' || behavior.history_mode!==0 || behavior.voice_mode!==3 || behavior.follow_minutes!==5)throw Error('Sensor actions: '+JSON.stringify(behavior));
 assert.equal(await page.innerText('[data-sensor-test=head_tap]'),'録音を試す');
 await page.click('[data-sensor-test=head_tap]');
 await page.waitForFunction(()=>document.querySelector('#sensor-note-0').textContent.includes('起きて聞く'));
 await page.waitForFunction(()=>document.querySelector('#sensor-last').textContent.startsWith('頭をタッチ → 起きて聞く'));
 if(!(await page.locator('#sensor-last').textContent()).includes('23ミリ秒'))throw Error('Sensor delay');
 if(!commands.some(c=>c.op==='sensor_test' && c.event==='head_tap'))throw Error('Sensor test command');
 status={...status};delete status.plugins_mask;behavior={...behavior,voice_mode:0};
 await page.waitForFunction(()=>document.querySelector('#voice-mode').value==='0');
 await page.waitForFunction(()=>document.querySelector('#memory-list').textContent.includes('画面検証用'));
 await page.waitForFunction(()=>document.querySelector('#self-state').textContent.includes('学習の速さ'));
 await page.selectOption('#memory-organize-mode','1');await page.waitForFunction(()=>document.querySelector('#memory-state').textContent.includes('整理のしかた'));
 if(organizeMode!==1)throw Error('Memory organize mode');
 await page.getByRole('button',{name:'削除を選ぶ',exact:true}).click();
 if(memoryPosts!==0)throw Error('Memory deleted before review');
 await page.click('[data-panel=conversation]');
 await page.click('[data-panel=settings-panel]');
 const chooseMemory=page.getByRole('button',{name:'削除を選ぶ',exact:true});
 await chooseMemory.click();
 await page.keyboard.press('Escape');
 await chooseMemory.click();
 failRemoval=true;
 await page.getByRole('button',{name:'この記憶を削除する',exact:true}).click();
 await page.waitForSelector('#memory-list .error');
 await page.waitForTimeout(700);
 assert.match(await page.innerText('#memory-list .error'), /削除を確認できません/);
 assert.equal(memoryPosts,0);
 failRemoval=false;
 await chooseMemory.click();
 await page.getByRole('button',{name:'この記憶を削除する',exact:true}).click();
 await page.waitForFunction(()=>document.querySelector('#memory-list').children.length===0);
 if(memoryPosts!==1)throw Error('Memory delete');
 await page.click('#sleep-now');await page.waitForTimeout(100);
 if(!behavior.asleep)throw Error('Sleep action');
 await page.click('#wake-now');await page.waitForTimeout(100);
 if(behavior.asleep)throw Error('Wake action');
 const beforeInfo=commands.length;
 await page.click('[data-panel=info]');
 await page.waitForFunction(()=>document.querySelector('#device-battery').textContent.includes('85%'));
 assert.equal(await page.locator('#device-version').textContent(), 'AKFW 0.3.0');
 if(!await page.locator('#device-storage').textContent().then(t=>t.includes('未認識')))throw Error('Unknown SD shown as empty');
 await page.waitForFunction(()=>document.querySelector('#listening-state').textContent.includes('0.7.15'));
 assert.equal(statsRange,undefined,'Unsupported firmware must not receive a new command');
 assert.equal(budgetReads,0);
 assert.ok(await page.locator('#budget-panel').isHidden());
 for (const [state, label, error] of [
   [{sd_present:false}, 'カードなし', false],
   [{sd_present:true}, 'FAT32', true],
   [{sd_present:true, sd_mounted:true, sd_total:4*2**30, sd_free:2**30, sd_used:3*2**30, sd_io_error:true}, '使用 3.0 GiB', true],
   [{sd_present:true, sd_mounted:true, sd_total:4*2**30, sd_free:2**30, sd_used:3*2**30}, '空き 1.0 GiB', false],
 ]) {
   card = state;
   await page.evaluate(() => panels.shown.info());
   await page.waitForFunction(([text, failed]) => document.querySelector('#device-storage').textContent.includes(text) &&
     document.querySelector('#info-state').classList.contains('error') === failed, [label, error]);
 }
 budget={monthly_usd:1.25,limit_usd:10,chat_model:'DeepSeek',stt_model:'Flash Lite',week:1,week_used:3970.12,week_limit:4000,week_held:40,
         month_used:3970.12,month_limit:16000,reserve:40,next_reset:Date.parse('2027-01-08T04:48:00Z')/1000,
         reason:'今週の残りが少ないので Abacus を休むね'};
 assert.ok(await page.locator('#listening-counts').isHidden());
 listeningStats={time_ready:true,partial:true,recorded_days:3,noise:1234,short:12,empty:5,stt_error:2,no_name:8,replied:4,reply_error:1};
 await page.selectOption('#usage-period','week');
 await page.locator('#listening-counts').waitFor({state:'visible'});
 assert.equal(await page.locator('#usage-input').textContent(),'100');
 assert.equal(await page.locator('#budget-week').textContent(),'残り 29.88 クレジット（使用 3,970.12 / 上限 4,000、仮確保を含む）');
 assert.equal(await page.locator('#budget-month').textContent(),'残り 12,029.88 クレジット（使用 3,970.12 / 上限 16,000、仮確保を含む）');
 assert.match(await page.locator('#budget-reset').textContent(),/1月8日.*13:48/);
 assert.match(await page.locator('#budget-note').textContent(),/仮確保分 40/);
 assert.ok(await page.locator('#budget-state.error').isVisible());
 assert.equal(await page.innerText('#budget-chat'),'DeepSeek');
 assert.equal(await page.innerText('#budget-stt'),'Flash Lite');
 await page.click('[data-panel=conversation]');
 assert.match(await page.innerText('#chat-budget'),/残り 29.88.*停止中/);
 budget={...budget,week_used:3960.004,month_used:3960.004};
 await page.click('[data-panel=info]');
 await page.waitForFunction(()=>document.querySelector('#budget-week').textContent.startsWith('残り 39.99'));
 failBudget=true;
 await page.evaluate(()=>panels.shown.info());
 await page.waitForFunction(()=>document.querySelector('#budget-state').textContent.includes('管理用PCと通信できません'));
 assert.ok(await page.locator('#budget-counts').isHidden());
 failBudget=false;
 budget={...budget,monthly_usd:0.0000066,week:2,week_used:0,week_held:0,reason:''};
 assert.deepEqual(await page.locator('#listening-counts dd').allTextContents(),['1,234 回','12 回','5 回','2 回','8 回','4 回','1 回']);
 assert.match(await page.locator('#listening-state').textContent(),/3日分/);
 listeningStats={...listeningStats,recorded_days:0};
 await page.selectOption('#usage-period','custom');
 await page.waitForFunction(()=>document.querySelector('#listening-state').textContent.includes('記録はありません'));
 assert.equal(await page.locator('#budget-week-label').textContent(),'Abacus 第2週');
 assert.equal(await page.locator('#budget-week').textContent(),'残り 4,000 クレジット（使用 0 / 上限 4,000）');
 assert.equal(await page.locator('#budget-usd').textContent(),'< $0.0001 / $10.00');
 assert.equal(await page.locator('#budget-state').textContent(),'本体の予算内です。');
 assert.ok(await page.locator('#listening-counts').isHidden());
 listeningStats={...listeningStats,recorded_days:1,partial:false,noise:0,save_error:true};
 await page.fill('#usage-from','2026-12-22');
 await page.fill('#usage-to','2026-12-22');
 const beforeApply=statsRange;
 await page.evaluate(()=>panels.shown.info());
 assert.ok(await page.locator('#usage-counts').isHidden());
 assert.deepEqual(statsRange,beforeApply);
 await page.click('#usage-form button');
 await page.waitForFunction(()=>document.querySelector('#listening-state').textContent.includes('保存に失敗'));
 assert.deepEqual(statsRange,{from:'2026-12-22',to:'2026-12-22'});
 assert.equal(await page.locator('#listening-noise').textContent(),'0 回');
 listeningStats={...listeningStats,save_error:false,noise:1234};
 failUsage=true;
 await page.evaluate(()=>panels.shown.info());
 await page.waitForFunction(()=>document.querySelector('#usage-state').classList.contains('error'));
 assert.ok(await page.locator('#budget-week').isVisible() && await page.locator('#usage-counts').isHidden());
 failUsage=false;
 failStatus=true;
 await page.waitForFunction(()=>document.querySelector('#connection').textContent==='未接続');
 assert.ok(await page.locator('#budget-counts').isHidden());
 assert.match(await page.innerText('#budget-state'),/接続/);
 failStatus=false;
 await page.waitForSelector('#budget-week');
 await page.selectOption('#usage-period','today');
 await page.locator('#listening-counts').waitFor({state:'visible'});
 if(commands.slice(beforeInfo).some(c=>['stop','wake','heartbeat'].includes(c.op)))throw Error('Info view wakes robot');
 await page.click('[data-panel=conversation]');
 await page.fill('#chat-input','テキストでこんにちは'); holdStop=true; await page.click('#chat-send');
 await page.evaluate(()=>document.querySelector('#chat-form').requestSubmit());
 for(let i=0;i<50&&!heldStop;i++) await page.waitForTimeout(20);
 if(!heldStop)throw Error('Stop not held'); await heldStop.fulfill({json:{...status,active:false}});
 await page.waitForFunction(()=>document.querySelector('#conversation').textContent.includes('いっしょに'));
 if((await page.locator('#conversation').textContent()).includes('トークン'))throw Error('Persistent token meter in chat');
 if(chatPosts!==1)throw Error('Duplicate chat submission');
 if(chatText!=='テキストでこんにちは') throw Error('Text submission');
 await page.click('#voice-input');
 if(!await page.locator('#connect').isDisabled()||!await page.locator('#transport').isDisabled())throw Error('Connection changes during speech');
 await page.evaluate(()=>window.finishVoice()); await page.waitForFunction(()=>document.querySelector('#chat-input').value==='音声でこんにちは');
 await page.click('#chat-send'); await page.waitForFunction(()=>document.querySelectorAll('.user-message').length===2);
 if(chatText!=='音声でこんにちは') throw Error('Voice review and submission');
 await page.waitForFunction(()=>!document.querySelector('#chat-send').disabled);
 await page.click('[data-video=camera]');
 assert.equal(await page.locator('#video-image').getAttribute('alt'),'本体のカメラ映像');
 await page.click('[data-video=face]');

 // A slow pre-home status response must not stop this page's home heartbeat.
 status={...status,active:false,reason:'idle'}; holdStatus=true;
 for(let i=0;i<100&&!heldStatus;i++)await page.waitForTimeout(20);
 if(!heldStatus)throw Error('Status not held');
 const beforeHome=commands.length;
 await page.click('#face-home');
 await page.waitForFunction(()=>document.querySelector('#motion-state').textContent==='動作中');
 await heldStatus.route.fulfill({json:heldStatus.body});
 await page.waitForTimeout(700);
 if(!commands.slice(beforeHome).some(c=>c.op==='heartbeat'))throw Error('Late status interrupted home');
 await page.click('#face-stop'); await page.waitForTimeout(100);
 // Viewing another pilot's motion must not generate a heartbeat.
 const observerStart=commands.length; status={...status,active:true,reason:'moving'};
 await page.waitForFunction(()=>document.querySelector('#motion-state').textContent==='動作中');
 await page.waitForTimeout(500);
 if(commands.slice(observerStart).some(c=>c.op==='heartbeat'))throw Error('Observer renewed motion');
 status={...status,active:false,reason:'stopped'};
 // Late images must never reappear after the connection is lost.
 holdVideo=true;
 for(let i=0;i<100&&!heldVideo;i++)await page.waitForTimeout(20);
 if(!heldVideo)throw Error('Video not held'); failStatus=true;
 await page.waitForFunction(()=>document.querySelector('#connection').textContent==='未接続');
 await heldVideo.fulfill({contentType:'image/jpeg',body:Buffer.from([255,216,255,217])}).catch(()=>{});
 await page.waitForTimeout(100);
 if(await page.locator('#video-image').isVisible())throw Error('Stale image displayed offline');
 holdVideo=false; failStatus=false;
 await page.waitForFunction(()=>document.querySelector('#connection').textContent.includes('接続中'));
 if(await page.locator('#message').evaluate(el=>el.classList.contains('error')))throw Error('Stale connection error after reconnect');

 await page.click('[data-panel=launcher]'); await page.waitForTimeout(150);
 await page.selectOption('#plugin-preset','voice');
 await page.waitForFunction(()=>document.querySelector('#plugin-list input[value=live_voice]').checked);
 await page.locator('#plugin-list input[value=microphone]').uncheck();
 if(await page.locator('#plugin-list input[value=live_voice]').isChecked())throw Error('Live voice dependency remained');
 await page.selectOption('#plugin-preset','text');
 await page.waitForFunction(()=>document.querySelector('#firmware-status').textContent.includes('書き込みで削除する機能'));
 assert.match(await page.innerText('#firmware-status'), /タップして音声入力/);
 const beforeBuild = [...plugins.installed];
 assert.equal(packagePosts, 0, 'Choosing features must not write to the device');
 await page.getByRole('button',{name:'PCでビルドのみ',exact:true}).click();
 await page.waitForFunction(()=>document.querySelector('#package-state').textContent==='PCでのビルドが完了しました。');
 assert.deepEqual(plugins.installed, beforeBuild);
 if(packageAction.plugins.includes('microphone')||packageAction.plugins.includes('live_voice')||packageAction.plugins.includes('autonomy'))throw Error('Audio enabled in text build');
 await page.getByRole('button',{name:'USBで本体に書き込む',exact:true}).click();
 await page.waitForFunction(()=>document.querySelector('#package-state').textContent==='本体への書き込みが完了しました。');
 assert.match(await page.locator('#firmware-status').textContent(), /反映済み/);
 const beforePackagePosts=packagePosts;
 holdStop=true; heldStop=null;
 const updateButton=page.getByRole('button',{name:'説明書を更新する',exact:true});
 await updateButton.click();
 for(let i=0;i<100&&!heldStop;i++)await page.waitForTimeout(20);
 if(!heldStop)throw Error('Launcher stop not held');
 await page.waitForTimeout(3200); // Polling must keep buttons disabled before the job starts.
 if(!await updateButton.isDisabled())throw Error('Launcher unlocked while stopping');
 await updateButton.dispatchEvent('click');
 await heldStop.fulfill({json:{...status,active:false}});
 await page.waitForFunction(()=>document.querySelector('#package-state').textContent==='PCの説明書の更新が完了しました。');
 if(packageAction?.action!=='build'||packagePosts!==beforePackagePosts+1) throw Error('Launcher duplicate update');
 microphone.listening={peak:620,threshold:350,result:'empty',age_s:143,voiced_ms:320,stt_ms:7782};
 await checkVoiceAndBudget(browser, mockApi);
 await checkTabLayout(page);
 await checkAppearanceAndVideo(browser, mockApi);
 if(errors.length) throw Error(errors.join('\n'));
 status={...status,menu_open:true};
 await page.click('[data-panel=conversation]');
 await page.waitForFunction(()=>document.querySelector('#chat-send').disabled && document.querySelector('#chat-state').textContent.includes('本体の設定メニュー'));
 status={...status,menu_open:false};
 await page.waitForFunction(()=>!document.querySelector('#chat-send').disabled);
 status={...status,plugins_mask:510};
 await page.click('[data-panel=conversation]');
 await page.waitForFunction(()=>document.querySelector('#voice-input').disabled);
 if(!await page.locator('#read-answer').isDisabled())throw Error('Audio output enabled without audio plugin');
 await page.click('#new-chat');
 await page.waitForFunction(()=>document.querySelector('#conversation').children.length===0);
 const mobile=await browser.newContext({viewport:{width:390,height:844},isMobile:true,hasTouch:true});
 const phone=await mobile.newPage();
 await phone.route('**/api/**',mockApi);
 await phone.goto(process.env.STACKCHAN_UI_URL || 'http://127.0.0.1:8781');
 await phone.waitForFunction(()=>!document.querySelector('#controls').disabled);
 assert.ok((await phone.locator('[data-panel=control]').boundingBox()).height >= 44, 'Touch tab is too small');
 await phone.locator('[data-panel=control]').tap();
 const button=phone.locator('[data-yaw="1"]'); await button.scrollIntoViewIfNeeded();
 const rect=await button.boundingBox(), cdp=await mobile.newCDPSession(phone), touchStart=commands.length;
 await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x:rect.x+rect.width/2,y:rect.y+rect.height/2}]});
 await phone.waitForTimeout(300);
 await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]});
 await phone.waitForTimeout(250);
 if(!commands.slice(touchStart).some(c=>c.op==='move')||commands.at(-1).op!=='stop')throw Error('Touch release must stop');
 await mobile.close();
 // URL の #launcher で開いたら、3秒ごとの更新を待たずにランチャーを読む（各タブのファイルが登録してから開く）。
 const linked=await browser.newPage();
 linked.on('pageerror',error=>errors.push(error.message));
 await linked.route('**/api/**',mockApi);
 await linked.goto((process.env.STACKCHAN_UI_URL || 'http://127.0.0.1:8781')+'/#launcher');
 await linked.locator('#firmware-package h3').waitFor({timeout:1500});
 assert.equal(await linked.locator('[data-panel=launcher]').getAttribute('aria-pressed'),'true');
 await linked.close();
 if(errors.length) throw Error(errors.join('\n'));
 console.log(JSON.stringify({browser:'passed',transport_switches:2,pointer_and_keyboard_stop:true,late_status_and_video:true,observer:true,speech_lock:true,duplicate_submit:true,launcher:true,launcher_link:true,stable_tab_widths:[320,800,1200],text_scale:[1,2],page_errors:errors}));
 } finally { await browser.close(); }
})().catch(error=>{console.error(error);process.exit(1)});
