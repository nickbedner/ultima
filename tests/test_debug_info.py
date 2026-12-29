"""Line-table debug information, cache isolation, and native build integration."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

compiler, build = (Path(p).resolve() for p in sys.argv[1:3])
case = sys.argv[3]
linux = sys.platform.startswith('linux')
windows = os.name == 'nt'
section = b'.debug$S' if os.name == 'nt' else b'__debug_line' if sys.platform == 'darwin' else b'.debug_line'

with tempfile.TemporaryDirectory(prefix='ultima debug ') as directory:
    work = Path(directory)
    source = 'main with spaces.ult'
    (work / 'helper.hult').write_text('u32 twice(u32 x) {\n  u32 result = x * 2;\n  return result;\n}\n')
    (work / source).write_text('include "helper.hult";\ni64 main() {\n  u32 value = twice(21);\n  print(value);\n  return 0;\n}\n')
    obj = work / 'unit.obj'
    output = work / 'app.exe'

    def run(program, *args, ok=True):
        p = subprocess.run([str(program), *map(str, args)], cwd=work,
                           capture_output=True, text=True, timeout=120)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout[-3000:], p.stderr[-3000:])
        return p

    def unit(*args, src=source, ok=True):
        return run(compiler, '-c', '--no-token-dump', src, '-o', obj, *args, ok=ok)

    def check_debug(path, names):
        data = path.read_bytes()
        assert section in data, (path, section)
        for name in names:
            assert name.encode() in data, (path, name)
        if linux and shutil.which('readelf'):
            lines = run(shutil.which('readelf'), '--debug-dump=decodedline', path).stdout
            for name in names:
                assert name in lines, lines
            assert 'Starting address' in lines, lines
            return lines
        return None

    def check_pdb(path, names):
        pdb = path.with_suffix('.pdb')
        data = pdb.read_bytes()
        assert data.startswith(b'Microsoft C/C++ MSF 7.00')
        image = path.read_bytes()
        pos = image.index(b'RSDS') + 24
        assert image[pos:image.index(b'\0', pos)] == pdb.name.encode()
        for name in names: assert name.encode() in data, name

    if case == 'object':
        unit('-O0')
        assert section not in obj.read_bytes()
        unit('-O0', '-g')
        lines = check_debug(obj, [source, 'helper.hult'])
        if lines is not None:
            # Exact source lines from the definition in the included header.
            assert any('helper.hult' in line and line.split()[1] == '2' for line in lines.splitlines() if len(line.split()) >= 3), lines
    elif case == 'optimized':
        # Exercise inlinable calls in nested control flow, where LLVM requires
        # debug locations on calls in a function that has a DISubprogram.
        (work / 'helper.hult').write_text('u32 twice(u32 x) @inline {\n  return x * 2;\n}\n')
        (work / source).write_text('''include "helper.hult";
i64 main() {
  u32 value = 21;
  for (u32 i = 0; i < 1; i++) {
    if (twice(value) == 42) print(twice(value));
  }
  return 0;
}
''')
        for level in ('-Odev', '-O1', '-O2', '-O3', '-Os', '-Oz'):
            unit('-g', level)
            check_debug(obj, [source])
    elif case == 'cache':
        cache = ('--object-cache', 'cache', '--object-cache-stats')
        for flags in ((), ('-g',)):
            p = unit('-O0', *flags, *cache)
            assert 'Object cache: miss, stored' in p.stderr, p.stderr
            original = obj.read_bytes()
            assert (section in original) == bool(flags)
            obj.unlink()
            p = unit('-O0', *flags, *cache, '--depfile', 'restored.d')
            assert 'Object cache: hit' in p.stderr, p.stderr
            assert obj.read_bytes() == original
            assert 'helper.hult' in (work / 'restored.d').read_text()
        assert len(list((work / 'cache').glob('*.uoc'))) == 2
        (work / 'helper.hult').write_text('\n' + (work / 'helper.hult').read_text())
        assert 'Object cache: miss' in unit('-O0', '-g', *cache).stderr
        check_debug(obj, [source, 'helper.hult'])
    elif case == 'reject':
        for args in (('-g', '-g'), ('-g', '--lto', '-O0'), ('-g', '--lto=thin', '-Odev')):
            assert unit(*args, ok=False).returncode == 2
        assert run(compiler, '-g', '--check', source, ok=False).returncode == 2
        assert run(build, '-g', '--lto', '-O0', '-o', output, source, ok=False).returncode == 2
        if not linux and not windows:
            assert run(compiler, '-g', source, '-o', output, ok=False).returncode == 2
            assert run(build, '-g', '-o', output, source, ok=False).returncode == 2
        assert not obj.exists() and not output.exists()
    elif case == 'naked':
        # Naked bodies deliberately do not receive source metadata, but their
        # ordinary callers do. Check pre- and post-IPO emission paths.
        (work / source).write_text('''@comptime if (target.arch == ARCH_X64) {
  u32 answer() @naked { asm { mov eax, 42; ret; }; }
} else {
  @comptime if (target.arch == ARCH_ARM64) {
    u32 answer() @naked { asm { mov w0, #42; ret; }; }
  } else {
    u32 answer() { return 42; }
  }
}
i64 main() { print(answer()); return 0; }
''')
        for level in ('-O0', '-O2'):
            unit('-g', level)
            check_debug(obj, [source])
    elif case == 'scalars':
        declarations = [('i8','-8'), ('i16','-16'), ('i32','-32'), ('i64','-64'),
                        ('u8','8'), ('u16','16'), ('u32','32'), ('u64','64'),
                        ('f32','1.25'), ('f64','2.5'), ('bool','true'), ('char',"'A'")]
        body = '\n'.join(f'  {kind} debug_{kind} = {value}; print(debug_{kind});' for kind,value in declarations)
        (work / source).write_text('i64 main() {\n' + body + '\n  return 0;\n}\n')
        unit('-g', '-O0')
        check_debug(obj, [source])
        for kind,_ in declarations:
            assert ('debug_' + kind).encode() in obj.read_bytes(), kind
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert info.count('DW_TAG_variable') >= len(declarations), info
    elif case == 'scopes':
        (work / source).write_text('''i64 main() {
  u32 shadowed = 1;
  {
    u32 shadowed = 2;
    print(shadowed);
  }
  for (u32 loop_index = 0; loop_index < 1; loop_index++) {
    u32 shadowed = 3;
    print(shadowed + loop_index);
  }
  print(shadowed);
  return 0;
}
''')
        unit('-g', '-O0')
        check_debug(obj, [source])
        assert b'shadowed' in obj.read_bytes() and b'loop_index' in obj.read_bytes()
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert info.count('DW_TAG_lexical_block') >= 2 and info.count(': shadowed') == 3, info
    elif case == 'optimized_vars':
        (work / source).write_text('''u32 calculate(u32 incoming) @noinline {
  u32 temporary = incoming + 2;
  print(temporary);
  return temporary;
}
i64 main() { print(calculate(40)); return 0; }
''')
        for level in ('-O0', '-Odev', '-O2'):
            unit('-g', level)
            check_debug(obj, [source])
            if linux and shutil.which('readelf'):
                info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
                assert 'DW_TAG_formal_parameter' in info and 'incoming' in info, info
    elif case == 'mixed_signature':
        (work / source).write_text('''u32 calculate(u32* raw, u32 scalar_argument) {
  u32 scalar_local = *raw + scalar_argument;
  u32[2] supported_array = {1, 2};
  return scalar_local + supported_array[0];
}
i64 main() { u32 n = 20; print(calculate(&n, 21)); return 0; }
''')
        unit('-g', '-O0')
        check_debug(obj, [source])
        assert b'scalar_argument' in obj.read_bytes() and b'scalar_local' in obj.read_bytes()
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert 'DW_TAG_formal_parameter' in info and 'supported_array' in info and 'DW_TAG_array_type' in info and 'DW_TAG_pointer_type' in info, info
    elif case in ('pointers', 'fixed_arrays', 'borrowed_arrays', 'aggregate_shapes'):
        programs = {
            'pointers': '''u32** identity(u32** incoming) { return incoming; }
i64 main() {
  u32 n = 42;
  u32* raw_pointer = &n;
  u32** double_pointer = identity(&raw_pointer);
  void* opaque_pointer = (void*)raw_pointer;
  print(**double_pointer);
  return 0;
}
''',
            'fixed_arrays': '''u32[4] make(u32 n) { u32[4] a = n; return a; }
i64 main() {
  u32[4] fixed_array = make(42);
  bool[7] boolean_array = true;
  f64[3] double_array = {1.0, 2.0, 3.0};
  print(fixed_array[0]);
  print(boolean_array[6]);
  print(double_array[2]);
  return 0;
}
''',
            'borrowed_arrays': '''u32 read_buffer(u32[4] bounded_param, u32[] unsized_param) {
  return bounded_param[0] + unsized_param[1];
}
i64 main() {
  u32[4] data = {20, 22, 0, 0};
  print(read_buffer(data, data));
  return 0;
}
''',
            'aggregate_shapes': '''struct item alias item { u32 field; };
u32 read_item(item* aggregate_ptr, u32* supported_ptr) { return *supported_ptr; }
i64 main() {
  item value = {42};
  item[2] aggregate_items = {{1}, {2}};
  u32 n = 42;
  print(read_item(&value, &n));
  return 0;
}
''',
        }
        expected = {'pointers': ('raw_pointer', 'double_pointer', 'opaque_pointer', 'incoming'),
                    'fixed_arrays': ('fixed_array', 'boolean_array', 'double_array'),
                    'borrowed_arrays': ('bounded_param', 'unsized_param'),
                    'aggregate_shapes': ('supported_ptr', 'aggregate_ptr', 'aggregate_items')}
        (work / source).write_text(programs[case])
        unit('-g', '-O0')
        check_debug(obj, [source])
        data = obj.read_bytes()
        for name in expected[case]:
            assert name.encode() in data, name
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            for name in expected[case]:
                assert name in info, info
            if case in ('pointers', 'borrowed_arrays', 'aggregate_shapes'):
                assert 'DW_TAG_pointer_type' in info, info
            if case in ('fixed_arrays', 'borrowed_arrays'):
                assert 'DW_TAG_array_type' in info and 'DW_TAG_subrange_type' in info, info
            if case == 'pointers':
                assert info.count('DW_TAG_pointer_type') >= 3, info
            if case == 'fixed_arrays':
                assert info.count('DW_TAG_array_type') >= 3, info
            if case == 'borrowed_arrays':
                # Both formal parameter slots describe pointer storage. The
                # local inline array still has its own array type.
                import re
                refs = []
                for name in expected[case]:
                    record = next(part for part in re.split(r'(?=\n\s*<\d+><[0-9a-f]+>:\s*Abbrev Number:)', info)
                                  if 'DW_TAG_formal_parameter' in part and re.search(r': ' + name + r'\s*$', part, re.M))
                    refs.append(re.search(r'DW_AT_type\s*: <0x([0-9a-f]+)>', record).group(1))
                assert refs[0] == refs[1], info
                assert re.search(r'<'+ refs[0] + r'>:.*DW_TAG_pointer_type', info), info
            if case == 'aggregate_shapes':
                assert 'DW_TAG_structure_type' in info and 'DW_TAG_array_type' in info, info
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.splitlines()[0] == '42'
    elif case in ('composite_layout', 'recursive_composite', 'union_composite', 'wide_composite', 'partial_composite'):
        import re
        programs = {
            'composite_layout': """struct debug_inner_tag alias debug_inner { u8 field_tag; u64 field_id; };
struct debug_outer_tag alias debug_outer { u8 field_flag; debug_inner field_inner; u16 field_end; };
debug_outer create(debug_inner input_value) {
  debug_outer result_value = {1, input_value, 2};
  return result_value;
}
u64 read_array(debug_outer[2] borrowed_objects) { return borrowed_objects[0].field_inner.field_id; }
i64 main() {
  debug_inner incoming = {3, 42};
  debug_outer object_value = create(incoming);
  debug_outer[2] object_array = object_value;
  print(read_array(object_array));
  return 0;
}
""",
            'recursive_composite': """struct debug_node alias debug_node { u32 field_value; struct debug_edge* field_edge; debug_node* field_next; };
struct debug_edge alias debug_edge { struct debug_node* field_owner; };
i64 main() {
  debug_node node_value = {42, null, null};
  debug_edge edge_value = {&node_value};
  node_value.field_edge = &edge_value;
  node_value.field_next = &node_value;
  debug_node* node_pointer = &node_value;
  debug_node** node_indirect = &node_pointer;
  print(node_value.field_value);
  return 0;
}
""",
            'union_composite': """struct debug_pair alias debug_pair { u8 field_small; u64 field_large; };
union debug_payload alias debug_payload { u8 field_first; u64 field_wide; debug_pair[2] field_array; };
struct debug_envelope alias debug_envelope { u8 field_kind; debug_payload field_payload; u8 field_tail; };
i64 main() {
  debug_envelope envelope_value = {1, {0}, 2};
  envelope_value.field_payload.field_array[1].field_large = 42;
  print(envelope_value.field_payload.field_array[1].field_large);
  return 0;
}
""",
            'partial_composite': """struct debug_partial alias debug_partial { u32 field_before; simd u32[4] hidden_vector; u32 field_after; };
i64 main() {
  debug_partial partial_value = {1, {0, 0, 0, 0}, 42};
  print(partial_value.field_after);
  return 0;
}
""",
        }
        if case == 'wide_composite':
            fields = ' '.join(f'u32 member_{i};' for i in range(80))
            values = ', '.join(str(i) for i in range(80))
            programs[case] = (f'struct debug_wide alias debug_wide {{ {fields} }};\n'
                              f'i64 main() {{ debug_wide wide_value = {{ {values} }}; print(wide_value.member_42); return 0; }}\n')
        names = {
            'composite_layout': ('debug_inner_tag', 'debug_outer_tag', 'field_inner', 'object_value', 'object_array', 'input_value', 'borrowed_objects'),
            'recursive_composite': ('debug_node', 'debug_edge', 'field_edge', 'field_next', 'field_owner', 'node_indirect'),
            'union_composite': ('debug_pair', 'debug_payload', 'debug_envelope', 'field_array', 'envelope_value'),
            'wide_composite': ('debug_wide', 'member_0', 'member_79', 'wide_value'),
            'partial_composite': ('debug_partial', 'field_before', 'hidden_vector', 'field_after', 'partial_value'),
        }[case]
        (work / source).write_text(programs[case])
        unit('-g', '-O0')
        check_debug(obj, [source])
        for name in names:
            assert name.encode() in obj.read_bytes(), name
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            records = re.split(r'(?=\n\s*<\d+><[0-9a-f]+>:\s*Abbrev Number:)', info)
            def record(tag, name):
                matches = [part for part in records if len(part.splitlines()) > 1 and tag in part.splitlines()[1] and
                           re.search(r'DW_AT_name[^\n]*: ' + re.escape(name) + r'\s*$', part, re.M)]
                assert len(matches) == 1, (tag, name, info)
                return matches[0]
            def member_offset(name, offset):
                item = record('DW_TAG_member', name)
                assert re.search(r'DW_AT_data_member_location\s*:\s*' + str(offset) + r'\s*$', item, re.M), item
            def type_size(tag, name, size):
                item = record(tag, name)
                assert re.search(r'DW_AT_byte_size\s*:\s*' + str(size) + r'\s*$', item, re.M), item
            assert 'DW_TAG_structure_type' in info, info
            assert 'DW_AT_declaration' not in info, info
            if case == 'composite_layout':
                type_size('DW_TAG_structure_type', 'debug_inner_tag', 16)
                type_size('DW_TAG_structure_type', 'debug_outer_tag', 32)
                member_offset('field_id', 8)
                member_offset('field_inner', 8)
                member_offset('field_end', 24)
                assert 'DW_TAG_formal_parameter' in info and 'DW_TAG_array_type' in info, info
            elif case == 'recursive_composite':
                type_size('DW_TAG_structure_type', 'debug_node', 24)
                type_size('DW_TAG_structure_type', 'debug_edge', 8)
                member_offset('field_edge', 8)
                member_offset('field_next', 16)
                assert 'DW_TAG_pointer_type' in info, info
            elif case == 'union_composite':
                type_size('DW_TAG_union_type', 'debug_payload', 32)
                type_size('DW_TAG_structure_type', 'debug_envelope', 48)
                for name in ('field_first', 'field_wide', 'field_array'):
                    member_offset(name, 0)
                member_offset('field_payload', 8)
                assert 'DW_TAG_array_type' in info, info
            elif case == 'wide_composite':
                type_size('DW_TAG_structure_type', 'debug_wide', 320)
                member_offset('member_79', 316)
            elif case == 'partial_composite':
                member_offset('field_before', 0)
                member_offset('field_after', 32)
                member_offset('hidden_vector', 16)
                assert 'DW_AT_GNU_vector' in info, info
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.strip() == '42'
        # Ensure optimization does not leave unresolved type nodes or invalid IR.
        if case in ('composite_layout', 'recursive_composite'):
            unit('-g', '-O2')
            check_debug(obj, [source])
    elif case in ('enum_types', 'enum_shapes', 'callback_types', 'callback_cycle', 'wide_callback'):
        import re
        programs = {
            'enum_types': """enum debug_signed : i8 { NEGATIVE = -1, LOWEST = -128, POSITIVE = 42, ALIAS = 42 }
enum debug_unsigned : u64 { HIGHEST = 18446744073709551615, HIGH_BIT = 9223372036854775808 }
enum debug_i16 : i16 { MIN16 = -32768 }
enum debug_u16 : u16 { MAX16 = 65535 }
enum debug_i32 : i32 { MIN32 = -2147483648 }
enum debug_u32 : u32 { MAX32 = 4294967295 }
enum debug_i64 : i64 { MIN64 = -9223372036854775808 }
enum debug_u8 : u8 { MAX8 = 255 }
i64 main() {
  debug_signed signed_value = debug_signed.POSITIVE;
  debug_unsigned unsigned_value = debug_unsigned.HIGHEST;
  debug_i16 value_i16 = debug_i16.MIN16;
  debug_u16 value_u16 = debug_u16.MAX16;
  debug_i32 value_i32 = debug_i32.MIN32;
  debug_u32 value_u32 = debug_u32.MAX32;
  debug_i64 value_i64 = debug_i64.MIN64;
  debug_u8 value_u8 = debug_u8.MAX8;
  memory_order order_value = memory_order.SEQ_CST;
  cpu_feature feature_value = cpu_feature.SSE2;
  print(signed_value);
  return 0;
}
""",
            'enum_shapes': """enum debug_state : u32 { IDLE, MOVING = 42 }
struct debug_record alias debug_record { u8 tag; debug_state state_field; debug_state* state_pointer; };
debug_state identity(debug_state argument_state) { return argument_state; }
i64 main() {
  debug_state local_state = identity(debug_state.MOVING);
  debug_state[3] state_array = {debug_state.IDLE, debug_state.MOVING, debug_state.IDLE};
  debug_state* state_pointer = &local_state;
  debug_record record_value = {1, state_array[1], state_pointer};
  print(record_value.state_field);
  return 0;
}
""",
            'callback_types': """callback u32 debug_handler(u32);
callback debug_handler debug_factory(debug_handler);
u32 plus_two(u32 x) { return x + 2; }
debug_handler return_handler(debug_handler incoming_handler) { return incoming_handler; }
i64 main() {
  debug_factory factory_value = return_handler;
  debug_handler handler_value = factory_value(plus_two);
  debug_handler[3] handler_array = {handler_value, plus_two, null};
  debug_handler* handler_pointer = &handler_value;
  print(handler_array[0](40));
  return 0;
}
""",
            'callback_cycle': """callback u32 debug_visit(struct debug_owner*);
struct debug_owner alias debug_owner { u32 number; debug_visit visit_field; };
u32 read_owner(debug_owner* owner) { return owner->number; }
i64 main() {
  debug_owner owner_value = {42, read_owner};
  debug_visit visit_value = owner_value.visit_field;
  print(visit_value(&owner_value));
  return 0;
}
""",
        }
        if case == 'wide_callback':
            params = ', '.join(f'u32 p{i}' for i in range(40))
            args = ', '.join('42' if i == 39 else '0' for i in range(40))
            programs[case] = (f'callback u32 debug_wide_callback({params});\n'
                              f'u32 wide_target({params}) {{ return p39; }}\n'
                              f'i64 main() {{ debug_wide_callback wide_value = wide_target; print(wide_value({args})); return 0; }}\n')
        expected = {
            'enum_types': ('debug_signed', 'debug_unsigned', 'NEGATIVE', 'LOWEST', 'HIGHEST', 'HIGH_BIT', 'signed_value', 'unsigned_value', 'memory_order', 'cpu_feature'),
            'enum_shapes': ('debug_state', 'debug_record', 'state_field', 'state_array', 'state_pointer', 'argument_state'),
            'callback_types': ('debug_handler', 'debug_factory', 'handler_value', 'factory_value', 'handler_array', 'handler_pointer', 'incoming_handler'),
            'callback_cycle': ('debug_owner', 'debug_visit', 'visit_field', 'owner_value', 'visit_value'),
            'wide_callback': ('debug_wide_callback', 'wide_value', 'p39'),
        }[case]
        (work / source).write_text(programs[case])
        unit('-g', '-O0')
        check_debug(obj, [source])
        # LLVM CodeView retains typedef names in COFF, though debugger display
        # of aliases can differ by platform.
        for name in expected:
            assert name.encode() in obj.read_bytes(), name
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            if case.startswith('enum_'):
                assert 'DW_TAG_enumeration_type' in info and 'DW_TAG_enumerator' in info, info
                if case == 'enum_types':
                    for name, value in [('NEGATIVE', -1), ('LOWEST', -128), ('HIGHEST', 18446744073709551615),
                                        ('HIGH_BIT', 9223372036854775808), ('MIN16', -32768), ('MAX16', 65535),
                                        ('MIN32', -2147483648), ('MAX32', 4294967295), ('MIN64', -9223372036854775808),
                                        ('MAX8', 255), ('ALIAS', 42)]:
                        assert re.search(r'DW_AT_name[^\n]*: ' + name + r'\s*\n[^\n]*DW_AT_const_value\s*:\s*' + str(value) + r'\s*$', info, re.M), (name, info)
                else:
                    assert 'DW_TAG_structure_type' in info and 'DW_TAG_array_type' in info and 'DW_TAG_pointer_type' in info, info
            else:
                assert 'DW_TAG_typedef' in info and 'DW_TAG_subroutine_type' in info and 'DW_TAG_pointer_type' in info, info
                if case == 'callback_types':
                    assert 'DW_TAG_array_type' in info and ('DW_AT_count' in info or 'DW_AT_upper_bound' in info), info
                if case == 'callback_cycle':
                    assert 'DW_TAG_structure_type' in info and 'DW_AT_declaration' not in info, info
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.strip() == '42'
        if case in ('enum_types', 'callback_cycle'):
            unit('-g', '-O2')
            check_debug(obj, [source])
    elif case in ('simd_vectors', 'simd_masks', 'simd_shapes', 'simd_signatures'):
        import re
        programs = {
            'simd_vectors': """i64 main() {
  simd i8[2] tiny_vector = {1, 2};
  simd u32[4] integer_vector = {42, 2, 3, 4};
  simd f32[3] three_vector = {1.0, 2.0, 3.0};
  simd f32[8] float_vector = (simd f32[8])1.0;
  simd f64[8] wide_vector = (simd f64[8])2.0;
  print(integer_vector[0]);
  return 0;
}
""",
            'simd_masks': """i64 main() {
  mask[2] short_mask = {true, false};
  mask[4] four_mask = {true, false, true, false};
  mask[3] three_mask = {true, false, true};
  mask[8] eight_mask = {true, false, true, false, true, false, true, false};
  mask[16] sixteen_mask = {MASK16};
  mask[32] thirtytwo_mask = {MASK32};
  mask[64] sixtyfour_mask = {MASK64};
  if (short_mask[0] && three_mask[2] && four_mask[2] && eight_mask[4] && sixteen_mask[0] && thirtytwo_mask[0] && sixtyfour_mask[0]) print(42);
  return 0;
}
""",
            'simd_shapes': """struct debug_packet alias debug_packet { u8 tag; simd u32[4] vector_field; mask[4] mask_field; u32 tail; };
i64 main() {
  debug_packet packet_value = {1, {42, 2, 3, 4}, {true, false, true, false}, 7};
  simd u32[4]* vector_pointer = &packet_value.vector_field;
  mask[4]* mask_pointer = &packet_value.mask_field;
  simd u32[4][2] vector_array = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  mask[4][2] mask_array = {{true, false, true, false}, {false, true, false, true}};
  print(vector_pointer[0][0]);
  return 0;
}
""",
            'simd_signatures': """simd u32[4] identity_vector(simd u32[4] incoming_vector) @noinline { return incoming_vector; }
mask[4] identity_mask(mask[4] incoming_mask) @noinline { return incoming_mask; }
u32 read_buffer(simd u32[4][2] borrowed_vectors, mask[4][] borrowed_masks) {
  if (borrowed_masks[0][0]) return borrowed_vectors[0][0];
  return 0;
}
i64 main() {
  simd u32[4] result_vector = identity_vector((simd u32[4])42);
  mask[4] initial_mask = {true, false, true, false};
  mask[4] result_mask = identity_mask(initial_mask);
  simd u32[4][2] values = result_vector;
  mask[4][2] masks = result_mask;
  print(read_buffer(values, masks));
  return 0;
}
""",
        }
        for lanes in (16, 32, 64):
            programs['simd_masks'] = programs['simd_masks'].replace('MASK' + str(lanes), ', '.join('true' if j % 2 == 0 else 'false' for j in range(lanes)))
        expected = {
            'simd_vectors': ('tiny_vector', 'integer_vector', 'three_vector', 'float_vector', 'wide_vector'),
            'simd_masks': ('short_mask', 'three_mask', 'four_mask', 'eight_mask', 'sixteen_mask', 'thirtytwo_mask', 'sixtyfour_mask'),
            'simd_shapes': ('debug_packet', 'vector_field', 'mask_field', 'vector_pointer', 'mask_pointer', 'vector_array', 'mask_array'),
            'simd_signatures': ('incoming_vector', 'incoming_mask', 'borrowed_vectors', 'borrowed_masks', 'result_vector', 'result_mask'),
        }[case]
        (work / source).write_text(programs[case])
        unit('-g', '-O0')
        check_debug(obj, [source])
        for name in expected:
            assert name.encode() in obj.read_bytes(), name
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert 'DW_TAG_array_type' in info, info
            if case == 'simd_masks':
                assert 'DW_AT_GNU_vector' not in info, info
                assert '(boolean)' in info, info
                for lanes in (2, 3, 4, 8, 16, 32, 64):
                    assert re.search(r'DW_AT_count\s*:\s*' + str(lanes) + r'\s*$', info, re.M) or re.search(r'DW_AT_upper_bound\s*:\s*' + str(lanes-1) + r'\s*$', info, re.M), info
            else:
                assert 'DW_AT_GNU_vector' in info, info
            if case == 'simd_shapes':
                assert 'DW_TAG_structure_type' in info and 'DW_TAG_pointer_type' in info, info
            if case == 'simd_signatures':
                assert 'DW_TAG_formal_parameter' in info and 'DW_TAG_pointer_type' in info, info
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.strip() == '42'
        if case in ('simd_vectors', 'simd_signatures'):
            unit('-g', '-O2')
            check_debug(obj, [source])
    elif case in ('storage_globals', 'storage_persist', 'storage_tls', 'storage_shapes'):
        programs = {
            'storage_globals': """global align(32) u32 engine_count = 40;
persist u32 file_count = 2;
i64 main() {
  print(engine_count + file_count);
  return 0;
}
""",
            'storage_persist': """u32 advance_count() {
  persist u32 frame_count = 19;
  {
    persist u32 frame_count = 1;
    frame_count++;
  }
  frame_count++;
  return frame_count;
}
u32 other_count() {
  persist u32 frame_count = 21;
  frame_count++;
  return frame_count;
}
i64 main() {
  print(advance_count() + other_count());
  return 0;
}
""",
            'storage_tls': """thread_local u32 worker_index = 39;
u32 thread_count() {
  thread_local u32 worker_counter = 1;
  worker_counter++;
  worker_index++;
  return worker_index + worker_counter;
}
i64 main() {
  print(thread_count());
  return 0;
}
""",
            'storage_shapes': """struct debug_pair alias debug_pair { u32 first; u32 second; };
union debug_value alias debug_value { u32 integer; f32 real; };
enum debug_state : u8 { READY = 1, BUSY = 2 }
callback u32 debug_fn(u32 input);
u32 identity(u32 input) { return input; }
global debug_pair pair_storage = {40, 2};
global debug_pair[2] pair_array = {{1, 2}, {3, 4}};
global debug_value union_storage = {42};
global u32 scalar_storage = 42;
global u32* raw_storage = &scalar_storage;
global debug_state state_storage = debug_state.READY;
global debug_fn handler_storage = identity;
global simd u32[4] vector_storage = {1, 2, 3, 4};
global mask[4] mask_storage = {true, false, true, false};
i64 main() {
  print(pair_storage.first + pair_storage.second);
  return 0;
}
""",
        }
        names = {
            'storage_globals': ('engine_count', 'file_count'),
            'storage_persist': ('frame_count',),
            'storage_tls': ('worker_index', 'worker_counter'),
            'storage_shapes': ('pair_storage', 'pair_array', 'union_storage', 'scalar_storage', 'raw_storage', 'state_storage', 'handler_storage', 'vector_storage', 'mask_storage'),
        }[case]
        (work / source).write_text(programs[case])
        unit('-g', '-O0')
        check_debug(obj, [source])
        for name in names:
            assert name.encode() in obj.read_bytes(), name
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert 'DW_TAG_variable' in info and 'DW_AT_linkage_name' in info, info
            for name in names:
                assert name in info, name
            if case == 'storage_persist':
                assert sum('DW_AT_name' in line and 'frame_count' in line for line in info.splitlines()) == 3, info
            if case == 'storage_tls':
                assert 'tls_address' in info.lower(), info
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.strip() == '42'
        unit('-g', '-O2')
        check_debug(obj, [source])
    elif case == 'wide_signature':
        params = ', '.join(f'u32 debug_arg{i}' for i in range(70))
        args = ', '.join('1' for _ in range(70))
        (work / source).write_text(f'u32 calculate({params}) {{ return debug_arg69; }}\n'
                                   f'i64 main() {{ print(calculate({args})); return 0; }}\n')
        unit('-g', '-O0')
        check_debug(obj, [source])
        assert b'debug_arg0' in obj.read_bytes() and b'debug_arg69' in obj.read_bytes()
        if linux and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
            assert info.count('DW_TAG_formal_parameter') >= 70, info
    elif case == 'direct':
        assert linux or windows
        run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
        if windows: check_pdb(output, [source, 'helper.hult'])
        else: check_debug(output, [source, 'helper.hult'])
        assert run(output).stdout.strip() == '42'
    elif case == 'parallel':
        assert linux or windows
        (work / 'helper.ult').write_text('u32 twice(u32 x) {\n  return x * 2;\n}\n')
        (work / 'helper.hult').write_text('u32 twice(u32 x);\n')
        (work / 'stamp').write_text('test SDK identity\n')
        args = ('-O0', '-j', '2', '--object-cache', 'objects', '--object-cache-stats',
                '--link-cache', 'links', '--link-cache-stamp', 'stamp', '-o', output, source, 'helper.ult')
        for flags in ((), ('-g',)):
            p = run(build, *flags, *args)
            assert 'Link cache: miss' in p.stdout and 'Link cache: stored' in p.stdout
            assert run(output).stdout.strip() == '42'
            if windows:
                if flags: check_pdb(output, [source, 'helper.ult'])
                else: assert not output.with_suffix('.pdb').exists()
            else:
                assert (section in output.read_bytes()) == bool(flags)
                if flags: check_debug(output, [source, 'helper.ult'])
            previous = (output.read_bytes(), output.stat().st_mtime_ns)
            p = run(build, *flags, *args)
            assert 'Link cache: hit' in p.stdout and p.stderr.count('Object cache: hit') == 2
            assert (output.read_bytes(), output.stat().st_mtime_ns) == previous
        if windows:
            pdb = output.with_suffix('.pdb')
            previous = (pdb.read_bytes(), pdb.stat().st_mtime_ns)
            assert 'Link cache: hit' in run(build, '-g', *args).stdout
            assert (pdb.read_bytes(), pdb.stat().st_mtime_ns) == previous
            pdb.unlink()
            assert 'Link cache: miss' in run(build, '-g', *args).stdout
            check_pdb(output, [source, 'helper.ult'])
            with pdb.open('ab') as f: f.write(b'changed')
            assert 'Link cache: miss' in run(build, '-g', *args).stdout
            check_pdb(output, [source, 'helper.ult'])
            assert 'Link cache: hit' in run(build, '-g', *args).stdout
        assert not list(work.glob('*.ultima-build-*'))
    elif case in ('constant_globals', 'constant_locals', 'constant_no_storage'):
        programs = {
            'constant_globals': """enum debug_state : i8 { LOW = -128, HIGH = 42 }
const u64 DEBUG_LIMIT = 18446744073709551615;
const i8 DEBUG_NEGATIVE = -128;
const bool DEBUG_ACTIVE = true;
const debug_state DEBUG_STATE = debug_state.HIGH;
const f32 DEBUG_FLOAT = 1.5;
const f64 DEBUG_DOUBLE = -2.5;
i64 main() { print((i32)DEBUG_STATE); return 0; }
""",
            'constant_locals': """i64 main() {
  const i32 debug_number = -42;
  const f32 debug_float = 1.5;
  const bool debug_active = true;
  {
    const u64 debug_number = 42;
    print(debug_number);
  }
  return 0;
}
""",
            'constant_no_storage': """const u64 DEBUG_UNUSED = 123456;
const f64 DEBUG_UNUSED_FLOAT = 1.5;
const simd u32[4] DEBUG_UNUSED_VECTOR = {1, 2, 3, 4};
i64 main() { const u32 debug_unused_local = 99; return 0; }
""",
        }
        (work / source).write_text(programs[case])
        expected = {
            'constant_globals': ('DEBUG_LIMIT', 'DEBUG_NEGATIVE', 'DEBUG_ACTIVE', 'DEBUG_STATE'),
            'constant_locals': ('debug_number', 'debug_active'),
            'constant_no_storage': ('DEBUG_UNUSED', 'debug_unused_local'),
        }[case]
        for level in ('-O0', '-O2'):
            unit(level, '-g')
            data = obj.read_bytes()
            for name in expected: assert name.encode() in data, name
            if linux and shutil.which('readelf'):
                info = run(shutil.which('readelf'), '--debug-dump=info', obj).stdout
                assert 'DW_TAG_const_type' in info and 'DW_AT_const_value' in info, info
                if case == 'constant_globals':
                    assert '18446744073709551615' in info and '-128' in info, info
                    assert 'DEBUG_FLOAT' in info and 'DEBUG_DOUBLE' in info, info
                if case == 'constant_locals':
                    assert 'debug_float' in info and '-42' in info, info
                if case == 'constant_no_storage' and shutil.which('nm'):
                    symbols = run(shutil.which('nm'), obj).stdout
                    assert 'DEBUG_UNUSED' not in symbols and 'debug_unused_local' not in symbols and '$const.aggregate' not in symbols, symbols
            if windows:
                assert b'DEBUG_UNUSED_FLOAT' not in data and b'DEBUG_FLOAT' not in data and b'debug_float' not in data
        if linux:
            run(compiler, '-g', '-O0', '--no-token-dump', source, '-o', output)
            assert run(output).stdout.strip() == ('' if case == 'constant_no_storage' else '42')
    elif case == 'pdb_failure':
        assert windows
        pdb = output.with_suffix('.pdb')
        for tool in (compiler, build):
            args = ('-g', '-O0', '-o', output, source)
            original_source = (work / source).read_text()
            run(tool, *args)
            original = output.read_bytes(), pdb.read_bytes()
            (work / source).write_text('u32 missing(); i64 main() { print(missing()); return 0; }\n')
            run(tool, *args, ok=False)
            assert (output.read_bytes(), pdb.read_bytes()) == original
            (work / source).write_text(original_source)
            pdb.write_bytes(b'unrelated data')
            run(tool, *args, ok=False)
            assert pdb.read_bytes() == b'unrelated data' and output.read_bytes() == original[0]
            pdb.write_bytes(original[1])
            assert not list(work.glob('*.ultima-build-*')) and not list(work.glob('*.ultima-debug-*'))
    else:
        raise AssertionError(case)
