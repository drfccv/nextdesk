const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const ts = require(process.argv[2]), root = process.argv[3];
const commands = [], events = [], toasts = [], timers = new Map(), intervals = new Map(); let timerId = 0, time = 100;
let preferences = new Map(), secrets = new Map(), records = new Map(), saves = [], platforms = [];
class Store {
  constructor(){this.directory='/private/mobile';}
  flag(k,f=false){return preferences.get(k)??f;} number(k,f){return preferences.get(k)??f;} text(k,f=''){return preferences.get(k)??f;}
  put(k,v){preferences.set(k,v);} static scope(s,p){return `${s.trim().toLowerCase().replace(/\.$/,'')}:${p}`;}
  async secret(k){return secrets.get(k)??'';} async saveSecret(k,v){secrets.set(k,v);} async removeSecret(k){secrets.delete(k);}
  async trustKey(){return 'fixture-device-key';}
  recent(s){return records.get(s)??[];} clearPreviews(){this.cleared=true;} clearWallpapers(){this.wallpapersCleared=true;}
  wallpapersEnabled(){return this.flag('consent')&&this.flag('showDeviceWallpaper',true);}
  async saveRecent(s,d,p){saves.push({scope:s,device:{...d},password:p});records.set(s,[d]);if(d.remember)secrets.set(`password:${s}:${d.id}`,p);}
  metadata(s,id,n,p){for(const d of this.recent(s))if(d.id===id){d.name=n;d.platform=p;}}
  async delete(s,id){records.set(s,this.recent(s).filter(d=>d.id!==id));secrets.delete(`password:${s}:${id}`);}
  async savePreview(){this.previewSaved=true;}
  async saveWallpaper(scope,id,encoded){this.savedWallpaper={scope,id,encoded};} discardRaw(){} discardOutgoing(){}
}
class Platform {
  constructor(c,end,release,feedback){this.context=c;this.end=end;this.release=release;platforms.push(this);this.choosing=false;}
  resume(){} async connected(){this.active=true;} async background(){this.release();}
  disconnect(){this.active=false;} dispose(){this.disconnect();} setMuted(){} orientation(){} videoSize(){} async surface(){}
  async choose(){return undefined;} save(){} openLink(){}
}
const modules={};
function load(name){
  if(modules[name])return modules[name];const exports={}; modules[name]=exports;
  vm.runInNewContext(ts.transpileModule(fs.readFileSync(path.join(root,name+'.ets'),'utf8'),{
    compilerOptions:{module:ts.ModuleKind.CommonJS,target:ts.ScriptTarget.ES2020,experimentalDecorators:true}
  }).outputText,{exports,console,Observed:c=>c,Date,Map,Set,Number,Math,JSON,Uint8Array,ArrayBuffer,
    setTimeout:fn=>{timers.set(++timerId,fn);return timerId;},clearTimeout:id=>timers.delete(id),
    setInterval:fn=>{intervals.set(++timerId,fn);return timerId;},clearInterval:id=>intervals.delete(id),
    require:name=>{
      if(name==='libcrossdesk.so')return {default:{mobileCommand:s=>commands.push(JSON.parse(s)),mobilePoll:()=>JSON.stringify(events.splice(0)),mobileDirectEndpoint:id=>id==='192.0.2.10:9099'?id:''}};
      if(name==='@kit.AbilityKit')return {bundleManager:{BundleFlag:{GET_BUNDLE_INFO_DEFAULT:0},getBundleInfoForSelfSync:()=>({versionName:'1.6.1'})}};
      if(name==='@kit.ArkUI')return {display:{getDefaultDisplaySync:()=>({width:1080,height:2400})},promptAction:{showToast({message}){toasts.push(message);}}};
      if(name==='@kit.ArkTS')return {util:{TextDecoder:{create:()=>({decodeWithStream:()=> 'Privacy policy'})},TextEncoder:class{encodeInto(s){return Buffer.from(s);}}}};
      if(name==='@kit.BasicServicesKit')return {systemDateTime:{TimeType:{STARTUP:0},getUptime:()=>time},pasteboard:{}};
      if(name==='./MobileStore')return {MobileStore:Store};
      if(name==='./MobilePlatform')return {MobilePlatform:Platform,MobileLifecycle:{}};
      if(name.startsWith('./'))return load(name.slice(2));throw Error(name);
    }});return exports;
}
const {MobileController}=load('MobileController');
const context={cacheDir:'/private/cache',filesDir:'/private',resourceManager:{getRawFileContentSync:()=>new Uint8Array([1])}};
const flush=async()=>{for(let i=0;i<8;i++)await Promise.resolve();};
function feed(c,event){events.push({session:c.session,...event});c.poll();}
(async()=>{
  const c=new MobileController(context);await flush();assert.equal(commands.length,0);
  assert.equal(c.state.modal, 'consent');
  c.showServerSetupHint();
  assert.equal(c.state.modal, 'consent', 'the hint must not cover the privacy policy');
  await c.consent();await flush();
  assert.equal(c.state.modal, 'serverSetup');
  c.dismissServerSetupHint();
  assert.equal(c.state.modal, '');
  assert.equal(c.serverEndpoint(), '');
  assert.equal(commands.length, 0, 'consent with a blank server must not start signaling');
  await c.requestConnection('987654321');
  assert.equal(c.state.modal, '');
  assert.equal(toasts.at(-1), '请先配置服务器');
  assert.equal(c.saveSettings('api.crossdesk.cn'), false);
  assert.equal(c.saveSettings('api.crossdesk.cn:65536'), false);
  assert.equal(c.serverEndpoint(), '');

  await c.requestConnection('192.0.2.10:9099');
  assert.equal(c.state.modal, 'password');
  c.begin('secret');await flush();
  const directStart = commands.find(command => command.op === 'start');
  assert.equal(directStart.server, '');
  assert.equal(directStart.port, 0);
  assert.equal(commands.find(command => command.op === 'connect').remote, '192.0.2.10:9099');
  c.end('');
  commands.length = 0;

  assert.equal(c.saveSettings(' api.crossdesk.cn:9099 '), true);await flush();
  const start=commands.find(command => command.op==='start');
  assert.equal(start.server, 'api.crossdesk.cn');
  assert.equal(start.port, 9099);
  assert.equal(start.identity,'');
  c.navigate('home');
  feed(c,{type:'identity',identity:'123456789@secret'});await flush();
  assert.equal(secrets.get('identity:api.crossdesk.cn:9099'),'123456789@secret');
  feed(c,{type:'identity',identity:'123456789'});await flush();
  assert.equal(secrets.get('identity:api.crossdesk.cn:9099'),'123456789@secret'); // Public reconnect report cannot erase the password.
  feed(c,{type:'signal',status:1,controller:false,generation:1,id:'123456789'});
  assert.equal(c.state.signal,1);assert(commands.some(c=>c.op==='signal'&&c.message.type==='announcements_list'));
  const recentId = '987654321';
  records.set(c.scope(), [{ id: recentId, name: 'Desktop', alias: '', groups: [], platform: 'windows', preview: '' }]);
  c.history();
  const presenceRequests = () => commands.filter(command => command.message?.type === 'recent_connections_presence');
  const onlineSnapshot = () => feed(c, { type: 'signalMessage', generation: 1,
    message: { type: 'presence', devices: [{ id: recentId, online: true }] } });
  onlineSnapshot();
  const initialRequestCount = presenceRequests().length;
  assert.deepEqual(presenceRequests().at(-1).message.devices, [recentId]);
  assert.equal(c.state.page, 'home');
  assert(!c.state.ready);
  const poll = [...intervals.values()][0];
  for (let refresh = 1; refresh <= 3; refresh++) {
    time += 30000;
    for (let tick = 0; tick < 20; tick++) poll();
    assert.equal(presenceRequests().length, initialRequestCount + refresh, 'home must refresh recent device presence every 30 seconds');
    assert(c.presence.online(recentId, time));
    onlineSnapshot();
  }
  assert.equal(c.state.networkTime, 0);
  assert.equal(c.state.previews,false);assert.equal(c.state.showDeviceWallpaper,true);
  await c.requestConnection('987654321');assert.equal(c.state.modal,'password');c.state.remember=true;c.begin('correct');
  const connect=commands.filter(c=>c.op==='connect').at(-1);assert.equal(connect.password,'correct');assert.equal(c.state.password,'');
  feed(c,{type:'data',connection:connect.connection,message:{type:3,host_info:{host_name:'Early desktop',platform:'windows',app_version:'1.6.1',supports_video_settings:true,supports_device_wallpaper:true,displays:[{name:'Early display'}]}}});
  assert(!commands.some(c=>c.op==='requestWallpaper'));
  assert.equal(c.state.displays.length,1);assert(!commands.some(c=>c.op==='videoSettings'));
  feed(c,{type:'connection',connection:connect.connection,status:1});await flush();assert(c.state.ready);assert.equal(saves.length,1);assert.equal(saves[0].password,'correct');
  assert(commands.some(c=>c.op==='videoSettings'));assert.equal(saves[0].device.name,'Early desktop');
  feed(c,{type:'connection',connection:connect.connection,status:1});await flush();assert.equal(saves.length,1);
  assert.equal(commands.filter(c=>c.op==='requestWallpaper').length,1);
  feed(c,{type:'wallpaper',connection:connect.connection-1,text:'stale'});
  assert.equal(c.store.savedWallpaper,undefined);
  feed(c,{type:'wallpaper',connection:connect.connection,text:'fixture'});
  feed(c,{type:'wallpaper',connection:connect.connection,text:'duplicate'});
  assert.equal(c.store.savedWallpaper.encoded,'fixture');
  c.setDeviceWallpaper(false);assert(!c.state.showDeviceWallpaper);assert(c.store.wallpapersCleared);
  feed(c,{type:'wallpaper',connection:connect.connection,text:'disabled'});
  assert.equal(c.store.savedWallpaper.encoded,'fixture');
  c.setDeviceWallpaper(true);
  assert.equal(commands.filter(c=>c.op==='requestWallpaper').length,2);
  feed(c,{type:'data',connection:connect.connection,message:{type:3,host_info:{host_name:'Desktop',platform:'windows',app_version:'1.6.1',supports_video_settings:true,displays:[{name:'Display1'}]}}});
  assert(c.video.supported);assert(commands.some(c=>c.op==='videoSettings'));assert.equal(c.state.displays.length,1);
  c.updateVideo(1,60);const settings=commands.filter(c=>c.op==='videoSettings').at(-1);
  feed(c,{type:'data',connection:connect.connection,message:{type:12,video_settings:{quality:settings.quality,frame_rate:60,preference:settings.preference,request_id:settings.request,accepted:false}}});
  assert.equal(c.state.videoRate,30);assert(c.video.failed);
  c.setBitrate(30000);
  feed(c,{type:'bitrate',connection:connect.connection,kbps:30000,accepted:true});
  assert.equal(c.state.bitrateKbps,30000);assert(!c.state.bitratePending);
  c.setBitrate(45000);
  feed(c,{type:'bitrate',connection:connect.connection,kbps:45000,accepted:false});
  assert.equal(c.state.bitrateKbps,30000);assert(!c.state.bitratePending);
  c.setBitrate(0);
  feed(c,{type:'bitrateFailed',connection:connect.connection});
  assert.equal(c.state.bitrateKbps,30000);assert(!c.state.bitratePending);
  c.background();await flush();assert(c.state.ready);assert(!commands.slice(-2).some(c=>c.op==='disconnect'));assert(commands.some(c=>c.op==='release'));
  c.resume();await flush();c.end('');await c.requestConnection('987654321');
  assert.equal(c.state.modal,'connecting'); // Encrypted remembered password, no prompt.
  const second=commands.filter(c=>c.op==='connect').at(-1);
  assert.equal(c.state.bitrateKbps,0);assert(!c.state.bitratePending);
  feed(c,{type:'connection',connection:connect.connection,status:1});assert(!c.state.ready); // Superseded session.
  feed(c,{type:'connection',connection:second.connection,status:6});assert.equal(c.state.modal,'password');assert.match(c.state.notice,/密码错误/);
  const previousSession=c.session;assert(c.saveSettings('private.example:9443'));await flush();
  assert.equal(c.scope(),'private.example:9443');assert.equal(c.state.recent.length,0);
  feed(c,{session:previousSession,type:'identity',identity:'000000000@stale'});assert.notEqual(c.state.identity,'000000000');
  c.setPreviews(true);assert(c.state.previews);c.revoke();await flush();assert(!c.state.consent);assert(c.store.cleared);assert(!c.store.wallpapersEnabled());
  const beforeResume=commands.length;c.resume();await flush();assert.equal(commands.length,beforeResume);
  c.destroy();assert.equal(intervals.size,0);

  preferences = new Map([['consent', true], ['server', 'api.crossdesk.cn'], ['port', '9099']]);
  commands.length = 0;
  const legacyDefault = new MobileController(context);await flush();
  assert.equal(legacyDefault.serverEndpoint(), '');
  assert.equal(commands.length, 0, 'the former default must not connect after upgrade');
  assert.equal(legacyDefault.state.modal, 'serverSetup', 'a previously authorized install can still see the hint');
  legacyDefault.dismissServerSetupHint();
  const stillUnconfigured = new MobileController(context);
  assert.equal(stillUnconfigured.state.modal, '', 'a dismissed hint must stay dismissed after relaunch');
  stillUnconfigured.destroy();
  commands.length = 0;
  assert(legacyDefault.saveSettings('api.crossdesk.cn:9099'));
  legacyDefault.destroy();

  preferences.delete('serverSetupHintDismissed');
  const explicitDefault = new MobileController(context);await flush();
  assert.equal(explicitDefault.serverEndpoint(), 'api.crossdesk.cn:9099');
  assert.equal(explicitDefault.state.modal, '', 'configured installs must not see the hint');
  assert(explicitDefault.saveSettings('   '));await flush();
  assert.equal(explicitDefault.serverEndpoint(), '');
  assert.equal(commands.at(-1).op, 'stop');
  explicitDefault.destroy();

  preferences.set('server', 'private.example');
  preferences.set('port', '9443');
  const cleared = new MobileController(context);
  assert.equal(cleared.serverEndpoint(), '', 'explicitly clearing must override any legacy configuration');
  cleared.destroy();
  preferences.delete('serverEndpoint');
  const legacyCustom = new MobileController(context);await flush();
  assert.equal(legacyCustom.serverEndpoint(), 'private.example:9443');
  assert.equal(commands.at(-1).server, 'private.example');
  legacyCustom.destroy();
  assert.equal(intervals.size,0);
  console.log('PASS: consent-before-network, encrypted identity/password use, duplicate/stale callbacks, controller-only lifecycle, ACK rollback, background retention, explicit signaling, server migration and isolation, direct IP and revocation');
})().catch(e=>{console.error(e);process.exitCode=1;});
