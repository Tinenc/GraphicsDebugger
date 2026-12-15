import {spawn} from 'node:child_process';
const exe='C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0\\app\\resources\\cua_node\\bin\\node_modules\\@oai\\cua\\bin\\windows\\codex-computer-use.exe';
const p=spawn(exe,[],{stdio:['pipe','pipe','pipe'],env:{...process.env,CODEX_CLI_PATH:'C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0\\app\\resources\\codex.exe'}});
let buf='';
p.stdout.on('data',d=>{buf+=d.toString();let i;while((i=buf.indexOf('\n'))>=0){const l=buf.slice(0,i);buf=buf.slice(i+1);if(!l.trim()||!l.startsWith('{'))continue;try{const j=JSON.parse(l);if(j.result)for(const w of j.result)console.log(JSON.stringify(w));if(j.ok===false)console.log('ERR',JSON.stringify(j));}catch(e){}}});
p.stdin.write(JSON.stringify({window_protocol_version:1,id:1,method:'list_windows',params:{}})+'\n');
setTimeout(()=>p.kill(),5000);
