const path = require('path');
const cuaRoot = 'C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1209.5187.0_x64__2p2nqsd0c76g0\\app\\resources\\cua_node\\bin\\node_modules\\@oai\\cua';
const pkg = require(path.join(cuaRoot, 'package.json'));
console.log('pkg', pkg.name, pkg.version, JSON.stringify(pkg.exports || pkg.main));
try {
  const cua = require(cuaRoot);
  console.log('keys', Object.keys(cua).slice(0, 50));
} catch (e) { console.log('require error', e.message); }
