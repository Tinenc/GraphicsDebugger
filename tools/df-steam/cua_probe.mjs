const root = 'file:///C:/Program%20Files/WindowsApps/OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0/app/resources/cua_node/bin/node_modules/@oai/cua/dist/project/cua/sky_js/src/sky.js';
const {sky} = await import(root);
try { const w = await sky.list_windows(); console.log('windows', JSON.stringify(w, null, 2).slice(0,6000)); } catch(e) { console.log('ERR', e.message); }
