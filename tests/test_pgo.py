"""PGO round trip with native driver, real Ultima or the IR helper."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

kind=sys.argv[1]
assert kind in ('serializer','worker','ultima')
clang=Path(sys.argv[2]).resolve()
program=Path(sys.argv[3]).resolve()
compiler=Path(sys.argv[4]).resolve() if kind!='serializer' else None
mode=sys.argv[5] if kind!='serializer' and len(sys.argv)>5 else sys.argv[4] if kind=='serializer' and len(sys.argv)>4 else 'native'
assert mode in ('native','full','thin')
lto=[] if mode=='native' else ['--lto=thin' if mode=='thin' else '--lto']
link_lto=[] if mode=='native' else ['-flto='+mode,'-fuse-ld=lld']
level='-O3' if mode=='thin' else '-O2'
profdata=clang.with_name('llvm-profdata'+clang.suffix)
if not profdata.is_file():
    found=shutil.which('llvm-profdata')
    if not found: print('llvm-profdata unavailable');sys.exit(77)
    profdata=Path(found)
with tempfile.TemporaryDirectory(prefix='ultima pgo ') as folder:
    work=Path(folder)
    env=dict(os.environ);env.pop('CCC_OVERRIDE_OPTIONS',None)
    def run(*args,ok=True,environment=None):
        p=subprocess.run([str(a) for a in args],cwd=work,env=environment or env,capture_output=True,text=True,timeout=120)
        assert (p.returncode==0)==ok,(args,p.returncode,p.stdout[-2500:],p.stderr[-2500:])
        return p
    (work/'probe.c').write_text('int main(void){return 0;}\n')
    probe=subprocess.run([str(clang),'-fprofile-generate',*link_lto,'probe.c','-o','probe.exe'],cwd=work,env=env,capture_output=True,text=True,timeout=60)
    if probe.returncode: print('Clang profile runtime unavailable:',probe.stderr);sys.exit(77)
    profile=work/'merged profile.profdata';raw=work/'training.profraw'
    train=dict(env,LLVM_PROFILE_FILE=str(raw))
    if kind=='serializer':
        triple=run(clang,'-dumpmachine').stdout.strip()
        (work/'input.c').write_text('__attribute__((noinline)) int answer(int x){return x>10?x*3:x+7;}\nint main(int argc,char**argv){return answer(argc)!=8;}\n')
        run(clang,'-O0','-Xclang','-disable-O0-optnone','-emit-llvm','-c','input.c','-o','input.bc')
        def emit(*extra,ok=True):return run(program,clang,triple,'input.bc','result.obj',level,'' if mode=='native' else '-flto='+mode,*extra,ok=ok)
        emit();run(clang,level,*link_lto,'-fprofile-generate','result.obj','-o','app.exe')
        run(work/'app.exe',environment=train)
    else:
        if kind=='ultima':
            (work/'shared.hult').write_text('u32 answer(u32 x);\n')
            (work/'main.ult').write_text('include "shared.hult";\ni64 main() { print(answer(1)); return 0; }\n')
            (work/'helper.ult').write_text('include "shared.hult";\nu32 answer(u32 x) @noinline { if (x > 10) { return x * 3; } return x + 7; }\n')
        else:
            (work/'main.ult').write_text('int answer(int); int main(int argc,char**argv){return answer(argc)!=(argc>10?argc*3:argc+7);}\n')
            (work/'helper.ult').write_text('__attribute__((noinline)) int answer(int x){return x>10?x*3:x+7;}\n')
        def build(*extra,ok=True,output='app.exe'):
            return run(program,'--compiler',compiler,'-j','2',level,*lto,*extra,'-o',output,'main.ult','helper.ult',ok=ok)
        build('--profile-generate');p=run(work/'app.exe',environment=train)
        if kind=='ultima':assert p.stdout.split()==['8'],p.stdout
        if kind=='worker':
            # Train the other branch using the very same instrumented binary.
            hot_raw=work/'alternate.profraw';hot_profile=work/'alternate.profdata'
            run(work/'app.exe',*(['arg']*12),environment=dict(env,LLVM_PROFILE_FILE=str(hot_raw)))
            run(profdata,'merge','-o',hot_profile,hot_raw)
    assert raw.stat().st_size>0
    run(profdata,'merge','-o',profile,raw)
    counts=run(profdata,'show','--all-functions','--counts',profile).stdout
    assert 'answer' in counts and 'main' in counts and 'Block counts:' in counts,counts
    if kind=='serializer':
        p=emit(profile);assert 'out of date' not in p.stderr and 'no profile data' not in p.stderr,p.stderr
        run(clang,level,*link_lto,'result.obj','-o','app.exe');raw.unlink();run(work/'app.exe',environment=train);assert not raw.exists()
        old=(work/'result.obj').read_bytes()
        (work/'bad.profdata').write_bytes(b'bad profile')
        emit('bad.profdata',ok=False);assert (work/'result.obj').read_bytes()==old
        emit('missing.profdata',ok=False);assert (work/'result.obj').read_bytes()==old
        assert not list(work.glob('*.ultima-thin-*'))
    else:
        p=build('--profile-use',profile);assert 'out of date' not in p.stderr and 'no profile data' not in p.stderr,p.stderr
        raw.unlink();p=run(work/'app.exe',environment=train);assert not raw.exists()
        if kind=='ultima':assert p.stdout.split()==['8'],p.stdout
        previous=(work/'app.exe').read_bytes();(work/'bad.profdata').write_bytes(b'bad profile')
        build('--profile-use','bad.profdata',ok=False);assert (work/'app.exe').read_bytes()==previous
        for options in [('--profile-use','missing.profdata'),('--profile-use',profile,'--profile-generate')]:
            build(*options,ok=False);assert (work/'app.exe').read_bytes()==previous
        before=profile.read_bytes();build('--profile-use',profile,output=profile,ok=False);assert profile.read_bytes()==before
        assert not list(work.glob('*.ultima-build-*'))
        if mode=='thin':
            # Linker-managed cache is keyed by summarized bitcode, including
            # its profile annotations. Exercise this cache independently.
            cache=work/'backend cache';cache.mkdir()
            build('--profile-use',profile,'--thinlto-cache',cache)
            entries={p.name:p.stat().st_mtime_ns for p in cache.glob('llvmcache-*') if p.is_file()}
            assert entries, list(cache.iterdir())
            build('--profile-use',profile,'--thinlto-cache',cache)
            assert entries=={p.name:p.stat().st_mtime_ns for p in cache.glob('llvmcache-*') if p.is_file()}
            assert run(work/'app.exe',environment=train).returncode==0 and not raw.exists()
            if kind=='worker':
                assert profile.read_bytes()!=hot_profile.read_bytes()
                build('--profile-use',hot_profile,'--thinlto-cache',cache)
                changed={p.name for p in cache.glob('llvmcache-*') if p.is_file()}
                assert changed-set(entries), 'new profile did not change backend cache keys'
                assert run(work/'app.exe',*(['arg']*12),environment=train).returncode==0
                assert not raw.exists()
        # Validate both profile modes with the actual link cache. Real Ultima
        # additionally exercises its own object cache; the C worker only
        # exercises native linking (it accepts but does not implement caching).
        (work/'stamp').write_text('toolchain version 1')
        cache_args=['--link-cache','link records','--link-cache-stamp','stamp']
        if kind=='ultima': cache_args+=['--object-cache','objects','--object-cache-stats']
        def cached_build(*extra,expect='miss'):
            p=build(*extra,*cache_args,output='cached.exe')
            assert 'Link cache: '+expect in p.stdout,(p.stdout,p.stderr)
            if kind=='ultima':
                assert p.stderr.count('Object cache: '+expect)==2,(p.stdout,p.stderr)
            return p
        cached_build('--profile-generate')
        stamp=(work/'cached.exe').stat().st_mtime_ns
        cached_build('--profile-generate',expect='hit')
        assert (work/'cached.exe').stat().st_mtime_ns==stamp
        run(work/'cached.exe',environment=train);assert raw.exists();raw.unlink()
        cached_build('--profile-use',profile)
        stamp=(work/'cached.exe').stat().st_mtime_ns
        cached_build('--profile-use',profile,expect='hit')
        assert (work/'cached.exe').stat().st_mtime_ns==stamp
        run(work/'cached.exe',environment=train);assert not raw.exists()
        # Replacing the indexed profile's contents while preserving its mtime
        # must invalidate the request even if generated object bytes match.
        if kind=='worker':
            original=profile.read_bytes(); metadata=profile.stat()
            profile.write_bytes(hot_profile.read_bytes());os.utime(profile,ns=(metadata.st_atime_ns,metadata.st_mtime_ns))
            cached_build('--profile-use',profile)
            cached_build('--profile-use',profile,expect='hit')
            profile.write_bytes(original);os.utime(profile,ns=(metadata.st_atime_ns,metadata.st_mtime_ns))
            # The original cached link record may hit if the binaries were
            # identical; executable integrity determines whether it relinks.
            p=build('--profile-use',profile,*cache_args,output='cached.exe')
            assert 'Link cache: hit' in p.stdout or 'Link cache: miss' in p.stdout
        before=(work/'cached.exe').read_bytes()
        if kind=='worker' and mode=='native':
            # Deliberately change the profile after a successful worker exits.
            # The driver must reject the mixed-input build before linking.
            wrapper=work/'changing-worker'
            wrapper.write_text('#!/usr/bin/env python3\nimport pathlib,subprocess,sys\n'
                +f'r=subprocess.call([{str(compiler)!r},*sys.argv[1:]])\n'
                +f'if r==0: pathlib.Path({str(profile)!r}).write_bytes(pathlib.Path({str(hot_profile)!r}).read_bytes())\n'
                +'sys.exit(r)\n')
            wrapper.chmod(0o755)
            original=profile.read_bytes()
            p=run(program,'--compiler',wrapper,'-j','1',level,'--profile-use',profile,*cache_args,
                '-o','cached.exe','main.ult','helper.ult',ok=False)
            assert 'PGO profile changed during compilation' in p.stderr,p.stderr
            assert (work/'cached.exe').read_bytes()==before
            profile.write_bytes(original)
        build('--profile-use','bad.profdata',*cache_args,output='cached.exe',ok=False)
        assert (work/'cached.exe').read_bytes()==before
        (work/'stamp').write_text('toolchain version 2')
        p=build('--profile-use',profile,*cache_args,output='cached.exe')
        assert 'Link cache: miss' in p.stdout,(p.stdout,p.stderr)
        if kind=='ultima':assert p.stderr.count('Object cache: hit')==2,p.stderr
        if kind=='ultima' and mode=='native':
            # Also exercise direct executable compilation and object-only use.
            (work/'single.ult').write_text('i64 main() { print(42); return 0; }\n')
            run(compiler,'-O2','--profile-generate','single.ult','-o','single.exe');run(work/'single.exe',environment=train)
            run(profdata,'merge','-o','single.profdata',raw)
            raw.unlink();run(compiler,'-O2','--profile-use','single.profdata','single.ult','-o','single.exe')
            assert run(work/'single.exe',environment=train).stdout.split()==['42'];assert not raw.exists()
            for args in [('--check','--profile-generate'),('--profile-generate','--lto'),('-c','-O0','--profile-generate'),('-c','--profile-use','single.profdata','-o','single.profdata')]:
                run(compiler,*args,'single.ult',ok=False)
print(kind,mode,'PGO generation, profile merging, profile use and failure protection passed')
