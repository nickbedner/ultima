"""Summary-emission regression: link .obj files directly, never recompile .bc."""
from pathlib import Path
import subprocess
import sys
import tempfile

helper, clang = (Path(p).resolve() for p in sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='ultima thin serializer ') as directory:
    work=Path(directory)
    def run(*args, ok=True):
        p=subprocess.run([str(a) for a in args], cwd=work, capture_output=True, text=True, timeout=60)
        assert (p.returncode==0)==ok,(p.stdout,p.stderr)
        return p
    (work/'probe.c').write_text('int main(void){return 0;}\n')
    probe=subprocess.run([str(clang),'-O2','-flto=thin','-fuse-ld=lld','probe.c','-o','probe.exe'],cwd=work,capture_output=True,text=True)
    if probe.returncode:
        print('Clang/LLD unavailable:',probe.stderr);sys.exit(77)
    triple=run(clang,'-dumpmachine').stdout.strip()
    for name,ir in [('main','declare i32 @answer()\ndefine i32 @main() { %a = call i32 @answer()\n %b = sub i32 %a, 42\n ret i32 %b }\n'),('answer','define i32 @answer() { ret i32 42 }\n')]:
        (work/f'{name}.ll').write_text(f'source_filename = "{name}.ult"\ntarget triple = "{triple}"\n'+ir)
        run(clang,'-x','ir','-O2','-emit-llvm','-c',f'{name}.ll','-o',f'{name}.bc')
        run(helper,clang,triple,f'{name}.bc',f'{name}.obj')
        run(helper,clang,triple,f'{name}.bc',f'{name} second.obj')
        assert (work/f'{name}.obj').read_bytes()==(work/f'{name} second.obj').read_bytes()
    cache=work/'backend cache'
    if sys.platform=='win32': options=['-Xlinker',f'/lldltocache:{cache}']
    elif sys.platform=='darwin': options=['-Xlinker','-cache_path_lto','-Xlinker',str(cache)]
    else: options=['-Xlinker',f'--thinlto-cache-dir={cache}']
    run(clang,'-O2','-flto=thin','-fuse-ld=lld',*options,'main.obj','answer.obj','-o','test.exe')
    run(work/'test.exe')
    assert list(cache.glob('llvmcache-*')), 'ordinary bitcode was emitted instead of ThinLTO summaries'
    old=(work/'main.obj').read_bytes()
    (work/'bad.bc').write_bytes(b'not bitcode')
    run(helper,clang,triple,'bad.bc','main.obj',ok=False)
    assert (work/'main.obj').read_bytes()==old
    assert not list(work.glob('*.ultima-thin-*'))
    # Preserve finalized debug metadata when serializing IR from another
    # frontend. An observable noinline helper prevents total dead-code removal.
    (work/'debug_main.c').write_text('int debug_helper(int); volatile int seed=21; int main(void){return debug_helper(seed)!=42;}\n')
    (work/'debug_helper.c').write_text('__attribute__((noinline)) int debug_helper(int x){int doubled=x*2;return doubled;}\n')
    for name in ('debug_main','debug_helper'):
        run(clang,'-g','-O2','-emit-llvm','-c',f'{name}.c','-o',f'{name}.bc')
        run(helper,clang,triple,f'{name}.bc',f'{name}.obj')
        ir=run(clang,'-x','ir','-S','-emit-llvm',f'{name}.obj','-o','-').stdout
        assert 'DICompileUnit' in ir and f'{name}.c' in ir
        if name=='debug_helper': assert 'DILocalVariable' in ir
    debug_options = ['-Xlinker','/DEBUG:FULL','-Xlinker','/PDB:debug.pdb'] if sys.platform=='win32' else []
    run(clang,'-g','-O2','-flto=thin','-fuse-ld=lld',*options,*debug_options,'debug_main.obj','debug_helper.obj','-o','debug.exe')
    run(work/'debug.exe')
    if sys.platform=='win32': data=(work/'debug.pdb').read_bytes()
    elif sys.platform=='darwin':
        # Mach-O executable debug info is normally packaged externally; the
        # preceding IR inspection verifies metadata retention before linking.
        data=None
    else: data=(work/'debug.exe').read_bytes();assert b'.debug_line' in data
    if data is not None:
        assert b'debug_main.c' in data and b'debug_helper.c' in data
