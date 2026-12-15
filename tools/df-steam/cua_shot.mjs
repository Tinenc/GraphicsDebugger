import {spawn} from 'node:child_process';
import {writeFileSync} from 'node:fs';
const exe='C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0\\app\\resources\\cua_node\\bin\\node_modules\\@oai\\cua\\bin\\windows\\codex-computer-use.exe';
const p=spawn(exe,[],{stdio:['pipe','pipe','pipe'],env:{...process.env,CODEX_CLI_PATH:'C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0\\app\\resources\\codex.exe'}});
let buf='';
p.stdout.on('data',d=>{
  buf+=d.toString();
  let idx;
  while((idx=buf.indexOf('\n'))>=0){
    const line=buf.slice(0,idx); buf=buf.slice(idx+1);
    if(!line.trim()||!line.startsWith('{')) continue;
    try { const j=JSON.parse(line);
      if(j.result && j.result.screenshots) {
        for(const s of j.result.screenshots){
          const b=Buffer.from(s.url.split(',')[1],'base64');
          writeFileSync('C:\\Users\\yinqiangzhu\\AppData\\Local\\Temp\\cua_'+s.id+'.jpg',b);
          console.log('saved',s.id,s.originX,s.originY,s.width,s.height,b.length);
        }
      }
      if(j.ok===false) console.log('ERR',JSON.stringify(j).slice(0,500));
    } catch(e){}
  }
});
let id=0;
const req=(method,params={},meta={})=>p.stdin.write(JSON.stringify({window_protocol_version:1,id:++id,method,params,meta})+'\n');
const w={id:7082848,title:'三角洲行动',app:'process:C:\\Program Files (x86)\\Steam\\steamapps\\common\\Delta Force\\Launcher\\df_launcher.exe'};
req('get_window_state',{window:w,include_screenshot:true,include_text:true},{'x-oai-cua-approved-app':'df_launcher.exe'});
setTimeout(()=>p.kill(),12000);
