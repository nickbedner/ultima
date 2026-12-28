'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {run_process}=require('./process-runner');
const { resolve_path, string_array } = require('./debugger');
const configurations = Object.freeze({Development:'RelWithDebInfo', Debug:'Debug', Release:'Release'});
const is_file = p => { try { return fs.statSync(p).isFile(); } catch { return false; } };
const literal = s => { if (typeof s !== 'string' || /[\0\r\n]/.test(s) || s.includes('${')) throw new Error('Unsupported CMake path or argument.'); return s; };
function same_path(a,b) {
  const norm = p => { try { p=fs.realpathSync(p); } catch { p=path.resolve(p); } return process.platform==='win32'?p.toLowerCase():p; };
  return norm(a)===norm(b);
}
function project(root, config) {
  const source = resolve_path(config.sourceDirectory || root, root);
  return is_file(path.join(source,'CMakeLists.txt')) ? source : undefined;
}
// Delegate preset parsing, inheritance, conditions and includes to CMake itself.
// The extension owns the binary directory and configuration for File API safety.
function preset_name(value) {
  if (typeof value !== 'string' || (value && !/^[A-Za-z0-9_][A-Za-z0-9_.+-]{0,79}$/.test(value)))
    throw new Error('Unsupported CMake configure preset name.');
  return value;
}
async function list_presets(builder, source, token) {
  literal(builder); literal(source);
  if (!is_file(path.join(source,'CMakePresets.json')) && !is_file(path.join(source,'CMakeUserPresets.json'))) return [];
  const result=await run_process(builder,['--list-presets=configure'],source,10000,token,undefined,{outputLimit:256*1024});
  if(result.kind!=='exit'||result.code!==0||result.truncated)throw Error('CMake preset discovery failed or was canceled.');
  const {stdout}=result;
  return [...new Set(stdout.split(/\r?\n/).map(line=>/^\s+"([A-Za-z0-9_][A-Za-z0-9_.+-]{0,79})"(?:\s|$)/.exec(line)?.[1]).filter(Boolean))];
}
// Explicit configureArgs win. Never combine an unrelated runtime with a compiler
// explicitly selected by the project. Only inspect a sibling runtime object.
function toolchain_args(extra, compiler) {
  if (extra.some(a=>/^-DULTIMA_COMPILER(?::|=)/.test(a))) return extra;
  if (!compiler || !is_file(compiler)) throw new Error('Cannot discover Ultima for CMake. Configure ultima.diagnostics.compilerPath or disable automatic toolchain injection.');
  const result=[...extra, '-DULTIMA_COMPILER:FILEPATH='+literal(compiler)];
  const object=extra.some(a=>/^-DULTIMA_RUNTIME_OBJECT(?::|=)/.test(a));
  const source=extra.some(a=>/^-DULTIMA_RUNTIME_SOURCE(?::|=)/.test(a));
  // Clear the other cache entries to avoid linking a previously discovered
  // runtime after the compiler changes. Explicit project assignments win.
  if (!source) result.push('-DULTIMA_RUNTIME_SOURCE:FILEPATH=');
  if (!object) {
    const runtime=path.join(path.dirname(compiler),'ultima-runtime.obj');
    result.push('-DULTIMA_RUNTIME_OBJECT:FILEPATH='+(!source && is_file(runtime)?literal(runtime):''));
  }
  return result;
}
function make_cmake_plan(config, root) {
  const source = project(root,config);
  if (!source) throw new Error('No CMakeLists.txt in the selected CMake source directory.');
  const profile=config.configuration ?? 'Development';
  if (!Object.hasOwn(configurations,profile)) throw new Error('Invalid CMake build configuration.');
  const configuration=configurations[profile];
  const preset=preset_name(config.preset ?? '');
  const binary=resolve_path(config.buildDirectory || (preset ? path.join('.ultima-build','cmake','preset',preset,configuration) : path.join('.ultima-build','cmake',configuration)),root);
  if (same_path(source,binary)) throw new Error('Use an out-of-source CMake build directory.');
  const builder=config.cmakePath ? resolve_path(config.cmakePath,root) : 'cmake';
  const jobs=config.jobs ?? 8;
  if (!Number.isInteger(jobs)||jobs<1||jobs>64) throw new Error('jobs must be an integer from 1 to 64.');
  const target=config.target ?? '';
  if (typeof target!=='string'||(target && (!/^[A-Za-z0-9_.+:-]+$/.test(target)||target.startsWith('-')))) throw new Error('Invalid CMake target name.');
  const generator=config.generator ?? '';
  literal(generator);
  if (preset && generator) throw new Error('Clear the CMake generator setting when using a configure preset.');
  const extra=string_array(config.configureArgs ?? [],'CMake configureArgs');
  // Only individual cache assignments: no alternative source/build directory,
  // preset, script execution mode or build-type override.
  for (const arg of extra) if (!/^-D[A-Za-z_][A-Za-z0-9_]*(?::[A-Za-z]+)?=/.test(arg)||/^-D(?:CMAKE_BUILD_TYPE|CMAKE_HOME_DIRECTORY|CMAKE_CACHEFILE_DIR|CMAKE_GENERATOR)(?::|=)/.test(arg)) throw new Error('CMake configureArgs must be individual -DNAME=value entries; build paths and configuration are managed separately.');
  const cwd=resolve_path(config.cwd || root,root), args=string_array(config.args ?? [],'args');
  const configureArgs=['-S',source,...(preset?['--preset',preset]:[]),'-B',binary,`-DCMAKE_BUILD_TYPE=${configuration}`, ...(generator?['-G',generator]:[]), ...extra];
  const driverArgs=['--build',binary,'--config',configuration,'--parallel',String(jobs), ...(target?['--target',target]:[])];
  [builder,source,binary,cwd,...args,...configureArgs,...driverArgs].forEach(literal);
  return {root,source,binary,builder,profile,configuration,preset,target,jobs,cwd,args,configureArgs,driverArgs,program:undefined};
}
function bounded_text(file, limit=4*1024*1024) {
  const stat=fs.statSync(file);
  if (!stat.isFile() || stat.size>limit) throw new Error('Invalid or oversized CMake metadata: '+file);
  return fs.readFileSync(file,'utf8');
}
function cache(plan) {
  const file=path.join(plan.binary,'CMakeCache.txt');
  if (!is_file(file)) return undefined;
  const entries=new Map();
  for (const line of bounded_text(file).split(/\r?\n/)) {
    const m=/^([^:#/][^:]*):[^=]+=(.*)$/.exec(line);
    if(m) entries.set(m[1],m[2]);
  }
  if (!entries.get('CMAKE_HOME_DIRECTORY') || !same_path(entries.get('CMAKE_HOME_DIRECTORY'),plan.source)) throw new Error('CMake build directory belongs to a different source project.');
  if (entries.get('CMAKE_CACHEFILE_DIR') && !same_path(entries.get('CMAKE_CACHEFILE_DIR'),plan.binary)) throw new Error('CMake cache belongs to a different build directory.');
  return entries;
}
function validate_configured(plan) {
  const entries=cache(plan);
  if (!entries) throw new Error('Configure the CMake project first.');
  const multi=entries.get('CMAKE_CONFIGURATION_TYPES');
  if (multi ? !multi.split(';').includes(plan.configuration) : entries.get('CMAKE_BUILD_TYPE')!==plan.configuration) throw new Error('CMake cache configuration differs from the selected configuration; configure again.');
}
function prepare_query(plan) {
  cache(plan); // refuse a foreign cache before writing anything
  const dir=path.join(plan.binary,'.cmake','api','v1','query','client-ultima');
  fs.mkdirSync(dir,{recursive:true});
  const file=path.join(dir,'codemodel-v2');
  try { fs.writeFileSync(file,'',{flag:'wx'}); } catch(e) { if(e.code!=='EEXIST') throw e; }
}
function read_reply(plan) {
  validate_configured(plan);
  const dir=path.join(plan.binary,'.cmake','api','v1','reply');
  const names=fs.readdirSync(dir).filter(n=>/^(?:index|error)-.*\.json$/.test(n)).sort((a,b)=>a.slice(a.indexOf('-')).localeCompare(b.slice(b.indexOf('-'))));
  const newest=names.at(-1);
  if(!newest||!newest.startsWith('index-')) throw new Error('No successful CMake File API reply; configure again.');
  let budget=32*1024*1024;
  const read = name => {
    if(typeof name!=='string'||! /^[A-Za-z0-9_.+-]+\.json$/.test(name)||name.includes('..')) throw new Error('Invalid CMake reply filename.');
    const file=path.join(dir,name), size=fs.statSync(file).size;
    if(size>budget) throw new Error('CMake metadata exceeds the 32 MiB target discovery budget.');
    budget-=size;
    return JSON.parse(bounded_text(file));
  };
  const index=read(newest);
  const descriptor=index.reply?.['client-ultima']?.['codemodel-v2'];
  if(descriptor?.kind!=='codemodel'||descriptor.version?.major!==2) throw new Error('No Ultima codemodel reply; configure again.');
  const model=read(descriptor.jsonFile);
  if(model.kind!=='codemodel'||model.version?.major!==2||!model.paths?.source||!model.paths?.build||!same_path(model.paths.source,plan.source)||!same_path(model.paths.build,plan.binary)) throw new Error('CMake codemodel does not match this project.');
  const cfg=model.configurations?.find(c=>c.name===plan.configuration);
  if(!cfg||!Array.isArray(cfg.targets)) throw new Error('CMake codemodel has no selected configuration.');
  if(cfg.targets.length>512) throw new Error('CMake target discovery exceeds the 512-target limit.');
  return cfg.targets.map(ref=>{
    const t=read(ref.jsonFile);
    if(t.name!==ref.name||t.id!==ref.id) throw new Error('CMake target metadata mismatch.');
    const artifacts=(t.artifacts??[]).map(a=>literal(path.resolve(plan.binary,a.path)));
    const sources=(t.sources??[]).filter(s=>/\.h?ult$/i.test(s.path)).map(s=>path.resolve(plan.source,s.path));
    return {name:t.name,type:t.type,artifacts,sources};
  });
}
function runnable(plan, targets) {
  const matches=targets.filter(t=>t.type==='EXECUTABLE'&&(!plan.target||t.name===plan.target));
  if(matches.length!==1) throw new Error('Select exactly one CMake executable target using Ultima: Select CMake Target.');
  const t=matches[0];
  // DLL import libs, debug symbols etc. must not be mistaken for executables.
  const program=t.artifacts.filter(p=>process.platform==='win32'?/\.exe$/i.test(p):! /\.(?:pdb|lib|a|so|dylib|dll)$/i.test(p));
  if(program.length!==1) throw new Error('CMake executable target has no unambiguous program artifact.');
  literal(t.name);
  if(!/^[A-Za-z0-9_.+:-]+$/.test(t.name)||t.name.startsWith('-')) throw new Error('Invalid CMake executable target name.');
  return {...plan,target:t.name,program:program[0],driverArgs:['--build',plan.binary,'--config',plan.configuration,'--parallel',String(plan.jobs),'--target',t.name]};
}
module.exports={configurations,project,make_cmake_plan,validate_configured,prepare_query,read_reply,runnable,list_presets,toolchain_args};
