'use strict';
// Parse LLVM's human-readable object dump conservatively. No size inference from
// adjacent symbols: padding, aliases and split sections make that unreliable.
function number(hex) {
  const value=Number.parseInt(hex,16);
  if(!Number.isSafeInteger(value)||value<0)throw new Error('Object metric exceeds safe integer range.');
  return value;
}
function sum(values){let total=0;for(const v of values){total+=v;if(!Number.isSafeInteger(total))throw new Error('Object metric total exceeds safe integer range.');}return total;}
function parse_metrics(text, fileBytes) {
  if(!Number.isSafeInteger(fileBytes)||fileBytes<=0)throw new Error('Invalid object file size.');
  const format=text.match(/^.*:\s+file format (.+)\s*$/m)?.[1]?.trim();
  if(!format||!/^(?:elf(?:\d+)?-|coff(?:\d+)?-|mach-o\s)/i.test(format))throw new Error('Unsupported LLVM object format.');
  const elf=/^elf/i.test(format),sections=[],symbols=[],blocks=[];
  let state='',section='',block=null,decoded=0,other=0,seenSections=false,seenSymbols=false;
  for(const line of text.split(/\r?\n/)){
    if(line.trim()==='Sections:'){state='sections';seenSections=true;continue;}
    if(line.trim()==='SYMBOL TABLE:'){state='symbols';seenSymbols=true;continue;}
    const heading=line.match(/^Disassembly of section (.+):\s*$/);
    if(heading){state='disassembly';section=heading[1];block=null;continue;}
    if(!line.trim())continue;
    if(state==='sections'){
      if(/^\s*Idx\s+Name\s+Size\s+VMA\s+Type\s*$/.test(line))continue;
      const row=line.match(/^\s*(\d+)\s+(?:(\S+)\s+)?([0-9a-f]+)\s+([0-9a-f]+)(?:\s+([A-Z ]+))?\s*$/i);
      if(!row)throw new Error('Unrecognized LLVM section table row.');
      const index=Number(row[1]); if(!Number.isSafeInteger(index))throw new Error('Invalid section index.');
      sections.push({index,name:row[2]??'(null)',bytes:number(row[3]),type:(row[5]??'').trim()||'OTHER'});
    }else if(state==='symbols'&&elf){
      const row=line.match(/^\s*[0-9a-f]+\s+.*?\b([FO])\s+(\S+)\s+([0-9a-f]+)\s+(.+?)\s*$/i);
      if(row&&!row[2].startsWith('*'))symbols.push({name:row[4],section:row[2],kind:row[1].toUpperCase(),bytes:number(row[3])});
    }else if(state==='disassembly'){
      const label=line.match(/^\s*[0-9a-f]+\s+<(.+)>:\s*$/i);
      if(label){block={section,label:label[1],instructions:0,other:0};blocks.push(block);continue;}
      const ins=line.match(/^\s*[0-9a-f]+:\s*(\S+)(?:\s.*)?$/i);
      if(!ins)continue;
      if(!block){block={section,label:'(no label)',instructions:0,other:0};blocks.push(block);}
      // --no-show-raw-insn is mandatory. Data directives and unknown opcodes
      // do not count as decoded instructions. Padding instructions do count.
      if(/^[a-z][a-z0-9_.]*$/i.test(ins[1])&&!/^(?:unknown|invalid)$/i.test(ins[1])){block.instructions++;decoded++;}
      else{block.other++;other++;}
    }
  }
  if(!seenSections||!seenSymbols||!sections.length)throw new Error('LLVM object dump is missing a section or symbol table.');
  if(sections.some(s=>s.type.split(/\s+/).includes('TEXT')&&s.bytes>0)&&!blocks.length)throw new Error('LLVM object dump is missing disassembly for nonempty text.');
  return {format,fileBytes,sections,symbols,symbolSizes:elf,blocks,instructions:decoded,other,
    textBytes:sum(sections.filter(s=>s.type.split(/\s+/).includes('TEXT')).map(s=>s.bytes)),
    dataBytes:sum(sections.filter(s=>s.type.split(/\s+/).includes('DATA')).map(s=>s.bytes)),
    bssBytes:sum(sections.filter(s=>s.type.split(/\s+/).includes('BSS')).map(s=>s.bytes))};
}
const fields=[['Object file bytes','fileBytes'],['TEXT section bytes','textBytes'],['DATA section bytes','dataBytes'],['BSS section bytes','bssBytes'],['Decoded instruction rows','instructions'],['Other disassembly rows','other']];
function rows_for(m){
  const out=[`Object format: ${m.format}`,...fields.map(([label,key])=>`${label}: ${m[key]}`),'','Sections (reported logical sizes; BSS may occupy no file bytes):'];
  for(const s of m.sections)out.push(`  ${s.index}  ${s.name}  ${s.type}  ${s.bytes} B`);
  out.push('','Explicit function/object symbol sizes (aliases can overlap; do not sum):');
  if(!m.symbolSizes)out.push('  Unavailable in this format; no inferred sizes.');
  else if(!m.symbols.length)out.push('  No explicit function/object symbols reported.');
  else for(const s of [...m.symbols].sort((a,b)=>b.bytes-a.bytes))out.push(`  ${s.bytes} B  ${s.kind}  ${s.section}  ${s.name}${s.bytes===0?' (zero reported; size may be unspecified)':''}`);
  out.push('','Static disassembly counts by printed label (not necessarily function boundaries):');
  for(const b of m.blocks)out.push(`  ${b.instructions} decoded, ${b.other} other  ${b.section}  ${b.label}`);
  return out;
}
function delta(a,b){const d=b-a;return (d>0?'+':'')+String(d);}
function section_totals(m){const map=new Map();for(const s of m.sections){const k=s.name+' ['+s.type+']';map.set(k,sum([map.get(k)??0,s.bytes]));}return map;}
function render_metrics(results){
  if(!Array.isArray(results)||results.length<1||results.length>2)throw new Error('Expected one or two object metrics.');
  const out=['Ultima native object metrics','Standalone translation unit; not final linked code or runtime measurements.','Instruction counts are decoded static rows (including padding); data directives and unknown opcodes are excluded.',''];
  if(results.length===2){
    const [a,b]=results; if(a.metrics.format!==b.metrics.format)throw new Error('Cannot compare different object formats.');
    out.push(`Comparison: -${a.level} -> -${b.level} (delta = second minus first)`);
    for(const [label,k] of fields)out.push(`  ${label}: ${a.metrics[k]} -> ${b.metrics[k]} (${delta(a.metrics[k],b.metrics[k])})`);
    const left=section_totals(a.metrics),right=section_totals(b.metrics);
    out.push('','Section size changes (same names/types aggregated; absent = 0):');
    for(const k of new Set([...left.keys(),...right.keys()])){const x=left.get(k)??0,y=right.get(k)??0;if(x!==y)out.push(`  ${k}: ${x} -> ${y} (${delta(x,y)}) B`);}
    if(a.metrics.symbolSizes&&b.metrics.symbolSizes){
      const unique=m=>{const map=new Map();for(const s of m.symbols){const k=`${s.kind} ${s.section} ${s.name}`;map.set(k,map.has(k)?null:s.bytes);}return map;};
      const x=unique(a.metrics),y=unique(b.metrics);
      out.push('','Explicit symbol size changes (unique kind/section/name; missing or ambiguous excluded):');
      for(const [k,v] of x){const w=y.get(k);if(v!=null&&w!=null&&v!==0&&w!==0&&v!==w)out.push(`  ${k}: ${v} -> ${w} (${delta(v,w)}) B`);}
    }
    out.push('');
  }
  for(const r of results){out.push(`=== -${r.level} ===`);for(const line of rows_for(r.metrics))out.push(line);out.push('');}
  return out.join('\n');
}
module.exports={parse_metrics,render_metrics};
