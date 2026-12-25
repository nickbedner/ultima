'use strict';
const path = require('node:path');
const fs = require('node:fs');
const LIMIT = 128 * 1024;
function cases_for(config, root, file) {
  const key = path.relative(root,file).split(path.sep).join('/');
  const all = config.get('cases',{});
  if (!all || typeof all !== 'object' || Array.isArray(all)) throw new Error('testing.cases must be an object.');
  if (!Object.hasOwn(all,key)) return [{name:null}];
  const cases = all[key];
  if (!Array.isArray(cases) || !cases.length || cases.length > 32) throw new Error(`Expected 1–32 cases for ${key}.`);
  const seen = new Set();
  return cases.map(c => {
    if (!c || typeof c !== 'object' || Array.isArray(c) || typeof c.name !== 'string' || !c.name.trim() || c.name.length > 80 || /[\x00-\x1f\x7f]/.test(c.name) || seen.has(c.name)) throw new Error(`Invalid or duplicate case name for ${key}.`);
    seen.add(c.name);
    if (Object.keys(c).some(k=>!['name','args','stdin','stdout','stderr','exitCode'].includes(k))) throw new Error(`Unknown case property for ${key}.`);
    if (c.args !== undefined && (!Array.isArray(c.args) || c.args.length > 128 || c.args.some(a=>typeof a!=='string'||a.length>4096||/[\0\r\n]/.test(a)||a.includes('${')))) throw new Error(`Invalid case args for ${key}.`);
    for (const k of ['stdin','stdout','stderr']) if (c[k] !== undefined && (typeof c[k] !== 'string' || Buffer.byteLength(c[k]) > LIMIT)) throw new Error(`Invalid or oversized case ${k} for ${key}.`);
    if (c.exitCode !== undefined && (!Number.isInteger(c.exitCode) || c.exitCode<0 || c.exitCode>255)) throw new Error(`Invalid case exitCode for ${key}.`);
    return c;
  });
}
function check_result(result, c) {
  if (result.kind !== 'exit') return null;
  if (result.code !== (c.exitCode ?? 0)) return `Expected exit code ${c.exitCode ?? 0}; received ${result.code}.`;
  const normalize = s => s.replace(/\r\n/g,'\n');
  for (const k of ['stdout','stderr']) if (c[k] !== undefined) {
    if (result.truncated || typeof result[k] !== 'string') return `Cannot verify ${k}: output unavailable or truncated.`;
    if (normalize(result[k]) !== normalize(c[k])) return `Expected ${k} did not match (CRLF normalized; whitespace otherwise exact).`;
  }
  return '';
}
function ctest_plan(root, config) {
  const value = config.get('ctestBuildDirectory','');
  if (!value) return null;
  const command = config.get('ctestPath','ctest');
  const configuration = config.get('ctestConfiguration','');
  if ([value,command,configuration].some(v=>typeof v!=='string'||/[\0\r\n]/.test(v)||v.includes('${')) || !command.trim() || (configuration && !/^[A-Za-z0-9_.+-]{1,80}$/.test(configuration))) throw new Error('Invalid CTest settings.');
  const dir = fs.realpathSync(path.resolve(root,value));
  const rel = path.relative(fs.realpathSync(root),dir);
  if (path.isAbsolute(rel)||rel==='..'||rel.startsWith('..'+path.sep)||!fs.statSync(path.join(dir,'CTestTestfile.cmake')).isFile()) throw new Error('CTest requires a configured build directory inside the workspace.');
  const exe = command.includes('/')||command.includes('\\') ? path.resolve(root,command) : command;
  return {dir,exe,args:['--test-dir',dir,...(configuration?['-C',configuration]:[])]};
}
function ctest_names(result) {
  if (result.kind!=='exit'||result.code!==0||result.truncated) throw new Error('CTest discovery failed or exceeded the output limit.');
  const data=JSON.parse(result.stdout);
  if(data.kind!=='ctestInfo'||data.version?.major!==1||!Array.isArray(data.tests)) throw new Error('Unsupported CTest discovery response.');
  const seen=new Set(), names=[];
  for(const t of data.tests) {
    const n=t?.name;
    if(typeof n!=='string'||!n||n.length>512||/[\x00-\x1f\x7f]/.test(n)||seen.has(n)) throw new Error('Invalid or duplicate CTest test name.');
    seen.add(n); names.push(n);
  }
  return names;
}
function exact_regex(name) {return '^'+name.replace(/[.*+?^${}()|[\]\\]/g,'\\$&')+'$';}
function xml_decode(s) {return s.replace(/&(?:amp|lt|gt|quot|apos|#\d+|#x[\da-fA-F]+);/g,v=>{
  const named={amp:'&',lt:'<',gt:'>',quot:'"',apos:"'"}; const n=v.slice(1,-1);
  return n[0]==='#'?String.fromCodePoint(n[1]==='x'?parseInt(n.slice(2),16):Number(n.slice(1))):named[n];
});}
// Parse only CTest-generated testcase records, never arbitrary project XML or entities.
function ctest_status(xml,name) {
  if(typeof xml!=='string'||!/^<\?xml [^>]*\?>\s*<testsuite\b/.test(xml)||!/<\/testsuite>\s*$/.test(xml)) throw new Error('Missing or malformed CTest JUnit report.');
  const matches=[];
  for(const m of xml.matchAll(/<testcase\s+([^>]+)>([\s\S]*?)<\/testcase>/g)) {
    const a=Object.fromEntries([...m[1].matchAll(/([\w-]+)="([^"]*)"/g)].map(x=>[x[1],xml_decode(x[2])]));
    if(a.name!==name)continue;
    matches.push(/<(?:failure|error)\b/.test(m[2])?'failed':a.status==='disabled'||a.status==='notrun'||/<skipped\b/.test(m[2])?'skipped':a.status==='run'?'passed':'unknown');
  }
  if(matches.length!==1||matches[0]==='unknown')throw new Error('Missing or ambiguous CTest result for selected test.');
  return matches[0];
}
module.exports={cases_for,check_result,ctest_plan,ctest_names,exact_regex,ctest_status};
