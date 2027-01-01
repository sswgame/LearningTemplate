import { test } from 'node:test';
import assert from 'node:assert/strict';
import { applyEdits, composeEdits } from '../../Source/ClangdAssist/Text/Edits';
import { maskCode, splitTopLevel } from '../../Source/Common/CppText';
import {
    DEFAULT_STYLE, insertEntries, Initializer, parseConstructor, renderInitializerList, sortEntries,
} from '../../Source/ClangdAssist/Text/InitializerList';
import { findReturnType, joinDefaults, parseDeclarator, planCall, renderParameter } from '../../Source/ClangdAssist/Text/Signature';
import { hasDefaultInitializer } from '../../Source/ClangdAssist/ClassModel';

const entry = (name: string): Initializer => ({ name, text: `${name}{}`, before: [], after: '' });
const names = (entries: Initializer[]): string[] => entries.map(e => e.name);

test('주석 · 문자열 속 괄호는 세지 않는다', () => {
    const code = 'f( ")", \',\', /* , */ a, R"x(),)x", 1\'000 )';
    const masked = maskCode(code);
    assert.equal(masked.length, code.length);
    assert.equal(splitTopLevel(masked, 2, code.length - 1).length, 5);
});

test('템플릿 꺾쇠의 쉼표는 인자를 나누지 않고 비교는 나눈다', () => {
    const split = (code: string): number => splitTopLevel(maskCode(code), 0, code.length).length;
    assert.equal(split('std::map<int, int>{}, 2'), 2);
    assert.equal(split('a < b, c > d'), 2);
    assert.equal(split('a->x, b >= 1'), 2);
});

test('초기화 목록을 읽고 앞 쉼표 · 한 줄에 하나로 다시 쓴다', () => {
    const code = 'Foo::Foo( int a ) noexcept( true ) : Base( a ), _x( a ) // x\n{\n}\n';
    const ctor = parseConstructor(code, code.indexOf('Foo(', 3))!;
    assert.equal(ctor.type, 'definition');
    assert.deepEqual(names(ctor.entries), ['Base', '_x']);
    assert.equal(ctor.entries[1].after, '// x');
    const edit = renderInitializerList(code, ctor, ctor.entries, DEFAULT_STYLE);
    assert.equal(applyEdits(code, [edit]), 'Foo::Foo( int a ) noexcept( true )\n    : Base( a )\n    , _x( a ) // x\n{\n}\n');
});

test('주석은 붙어 있던 항목을 따라가고 본문 앞의 것은 남는다', () => {
    const code = 'Foo()\n    : _b{ 2 } // about b\n    // above a\n    , _a{ 1 } // about a\n    // before body\n{}';
    const ctor = parseConstructor(code, 0)!;
    const sorted = sortEntries(ctor.entries, ['_a', '_b']);
    assert.ok(sorted && 'entries' in sorted);
    const out = applyEdits(code, [renderInitializerList(code, ctor, sorted.entries, DEFAULT_STYLE)]);
    assert.equal(out, 'Foo()\n    // above a\n    : _a{ 1 } // about a\n    , _b{ 2 } // about b\n    // before body\n{}');
});

test('초기화 목록이 없던 생성자의 주석도 남는다', () => {
    const code = 'Foo() // why\n{}';
    const ctor = parseConstructor(code, 0)!;
    const out = applyEdits(code, [renderInitializerList(code, ctor, [entry('_a')], DEFAULT_STYLE)]);
    assert.equal(out, 'Foo()\n    : _a{}\n    // why\n{}');
});

test('함수 포인터 멤버의 헤더 기본값', () => {
    const has = (decl: string): boolean => hasDefaultInitializer(decl, decl.indexOf('_cb') + 3);
    assert.equal(has('void (*_cb)( int ) = nullptr;'), true);
    assert.equal(has('void (*_cb)( int );'), false);
    assert.equal(has('void (Foo::*_cb)() const{ nullptr };'), true);
    assert.equal(has('int _cb, _other = 0;'), false);
});

test('뒤 쉼표 설정', () => {
    const code = 'Foo() : _a{ 1 }, _b{ 2 } {}';
    const ctor = parseConstructor(code, 0)!;
    const edit = renderInitializerList(code, ctor, ctor.entries, { ...DEFAULT_STYLE, listStyle: 'trailingComma' });
    assert.equal(applyEdits(code, [edit]), 'Foo()\n    : _a{ 1 },\n      _b{ 2 }\n{}');
});

test('선언만 · = default 는 정의가 아니다', () => {
    assert.equal(parseConstructor('Foo( int a );', 0)!.type, 'declaration');
    assert.equal(parseConstructor('Foo() = default;', 0)!.type, 'defaulted');
});

test('빠진 항목은 선언 순서 자리에, 정렬은 모르는 이름이면 거절', () => {
    const order = ['Base', '_a', '_b', '_c'];
    assert.deepEqual(names(insertEntries([entry('_c'), entry('_a')], [entry('_b')], order)), ['_b', '_c', '_a']);
    assert.deepEqual(names(insertEntries([entry('Base'), entry('_c')], [entry('_a')], order)), ['Base', '_a', '_c']);
    const sorted = sortEntries([entry('_c'), entry('Base')], order);
    assert.ok(sorted && 'entries' in sorted && names(sorted.entries)[0] === 'Base');
    assert.ok('refused' in sortEntries([entry('_z')], order)!);
    assert.equal(sortEntries([entry('_a'), entry('_b')], order), undefined);
});

test('비트 필드 폭 · 배열 크기는 기본값이 아니다', () => {
    const has = (decl: string): boolean => hasDefaultInitializer(decl, decl.indexOf('_x') + 2);
    assert.equal(has('unsigned _x : 1;'), false);
    assert.equal(has('unsigned _x : 1 {};'), true);
    assert.equal(has('int _x[ 4 ];'), false);
    assert.equal(has('int _x{ 0 };'), true);
    assert.equal(has('int _x = 0;'), true);
});

test('인자 선언 · 반환 형식 읽기', () => {
    const code = '[[nodiscard]] virtual MY_API const std::map<int, int>& get( const Foo, unsigned long, int (*cb)(int), int n = f( 1, 2 ), char text[ 4 ] ) const;';
    const declarator = parseDeclarator(code, code.indexOf('get('))!;
    assert.deepEqual(declarator.params.map(p => p.name), ['', '', 'cb', 'n', 'text']);
    assert.equal(declarator.params[3].defaultValue, 'f( 1, 2 )');
    assert.equal(code.slice(...findReturnType(code, 0, declarator)!), 'const std::map<int, int>&');
    const windows = 'HRESULT run();';
    assert.equal(windows.slice(...findReturnType(windows, 0, parseDeclarator(windows, 8)!)!), 'HRESULT');
    const trailing = 'auto make() const -> Bar override;';
    assert.equal(trailing.slice(...findReturnType(trailing, 0, parseDeclarator(trailing, 5)!)!), 'Bar');
});

test('형식만 바꾸면 그 자리의 이름과 기본값을 지킨다', () => {
    const code = 'void f( int first = 3 );';
    const [old] = parseDeclarator(code, 5)!.params;
    const rendered = renderParameter(old, { from: 0, type: 'long', name: 'a' }, { ...old, name: 'a' }, true);
    assert.deepEqual(joinDefaults([rendered]), ['long first = 3']);
    assert.deepEqual(joinDefaults([rendered, { declarator: 'int b' }]), ['long first', 'int b']);
});

test('호출 인자 다시 배열: 순서 · 삭제 · 추가 · 생략한 기본값', () => {
    const p = (from: number | undefined, extra: object = {}) => ({ from, type: 'int', name: 'x', ...extra });
    assert.deepEqual(planCall(2, [undefined, undefined], [p(1), p(0)]), { args: [1, 0] });
    assert.deepEqual(planCall(2, [undefined, undefined], [p(1)]), { args: [1] });
    assert.deepEqual(planCall(1, [undefined, '2'], [p(0), p(1)]), { args: [0] });
    assert.deepEqual(planCall(1, [undefined, '2'], [p(1), p(0)]), { args: ['2', 0] });
    assert.deepEqual(planCall(1, [undefined], [p(0), p(undefined, { callValue: '7' })]), { args: [0, '7'] });
    assert.deepEqual(planCall(1, [undefined], [p(0), p(undefined, { defaultValue: '7' })]), { args: [0] });
    assert.ok('unresolved' in planCall(1, [undefined], [p(0), p(undefined)]));
});

test('중첩 편집은 안쪽부터 합친다', () => {
    const text = 'f(f(1,2),3)';
    const swap = (start: number, a: [number, number], b: [number, number], end: number) =>
        ({ start, end, build: (slice: (s: number, e: number) => string) => `(${slice(...b)},${slice(...a)})` });
    const edits = composeEdits(text, [swap(1, [2, 8], [9, 10], 11), swap(3, [4, 5], [6, 7], 8)]);
    assert.equal(applyEdits(text, edits), 'f(3,f(2,1))');
});
