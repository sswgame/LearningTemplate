// clangd 의 textDocument/ast 를 부모 · 원문 오프셋이 달린 나무로 바꾼다. https://clangd.llvm.org/extensions#ast
import { Conditionals } from './Text/Blocks';
import { eolOf, maskCode } from '../Common/CppText';
import { AstNode, Document, Session, SymbolKind, symbolsAt } from './Host';

export interface Tree {
    node: AstNode;
    nodeType: string;
    parent?: Tree;
    children: Tree[];
    /** 매크로 안이라 범위가 없으면 -1 */
    start: number;
    end: number;
}

export async function treeOf(session: Session, document: Document): Promise<Tree> {
    const root = await session.ast(document.uri);
    const build = (node: AstNode, parent?: Tree): Tree => {
        const tree: Tree = {
            node, nodeType: node.kind, parent, children: [],
            start: node.range ? document.lines.offsetAt(node.range.start) : -1,
            end: node.range ? document.lines.offsetAt(node.range.end) : -1,
        };
        tree.children = (node.children ?? []).map(child => build(child, tree));
        return tree;
    };
    return build(root ?? { role: 'declaration', kind: 'TranslationUnit' });
}

export function* walk(tree: Tree): Generator<Tree> {
    yield tree;
    for (const child of tree.children) yield* walk(child);
}

/** 먼저 만나는(바깥 · 앞) 조건에 맞는 마디 */
export function findNode(node: AstNode | null | undefined, test: (n: AstNode) => boolean): AstNode | undefined {
    if (!node) return undefined;
    if (test(node)) return node;
    for (const child of node.children ?? []) {
        const found = findNode(child, test);
        if (found) return found;
    }
    return undefined;
}

/** [start, end] 를 담는 가장 좁은 노드(같으면 안쪽). test 로 종류를 거른다. */
export function nodeAt(root: Tree, start: number, end = start, test: (t: Tree) => boolean = () => true): Tree | undefined {
    let best: Tree | undefined;
    for (const tree of walk(root)) {
        if (tree.start < 0 || tree.start > start || tree.end < end || !test(tree)) continue;
        if (!best || tree.end - tree.start <= best.end - best.start) best = tree;
    }
    return best;
}

export const ancestor = (tree: Tree, test: (t: Tree) => boolean): Tree | undefined => {
    for (let t = tree.parent; t; t = t.parent) if (test(t)) return t;
    return undefined;
};

export const isExpression = (tree: Tree): boolean => tree.node.role === 'expression';
export const isStatementParent = (tree: Tree): boolean => tree.nodeType === 'Compound';
export const isFunctionNode = (tree: Tree): boolean =>
    tree.node.role === 'declaration' && ['Function', 'CXXMethod', 'CXXConstructor', 'CXXDestructor', 'CXXConversion'].includes(tree.nodeType);

/** 암시 변환 · 임시 객체 감싸개를 벗긴 식(사람이 적은 것). */
export function written(tree: Tree): Tree {
    let t = tree;
    while (['ImplicitCast', 'ExprWithCleanups', 'MaterializeTemporary', 'CXXBindTemporary'].includes(t.nodeType) && t.children.length === 1) t = t.children[0];
    return t;
}

/** 감싸개를 건너뛴 부모 */
export function outerParent(tree: Tree): Tree | undefined {
    let t = tree.parent;
    while (t && ['ImplicitCast', 'ExprWithCleanups', 'MaterializeTemporary', 'CXXBindTemporary'].includes(t.nodeType)) t = t.parent;
    return t;
}

/** arcana 의 첫 따옴표 글이 노드의 형식이다(`'P':'int *'` 면 적힌 별칭 `P`). */
export function typeOf(tree: Tree): string {
    const arcana = (tree.node.arcana ?? '').replace(/<[^<>]*(<[^<>]*>[^<>]*)*>/, '');
    return /'([^']*)'/.exec(arcana)?.[1] ?? '';
}

/** 정식 형식(`'P':'int *'` 면 `int *`) */
export function canonicalTypeOf(tree: Tree): string {
    return /'[^']*':'([^']*)'/.exec(tree.node.arcana ?? '')?.[1] ?? typeOf(tree);
}

export const bareTypeName = (type: string): string => type.replace(/\b(const|volatile)\b/g, '').replace(/&+$/, '').replace(/\s+/g, ' ').trim();

export const isScalarType = (type: string): boolean =>
    /[*]$/.test(type) || /^((un)?signed |long |short )*(bool|char|int|long|short|float|double|unsigned|signed|wchar_t|char16_t|char32_t|size_t)( int| double)?$/.test(type);

const isAssignment = (tree: Tree): boolean =>
    tree.nodeType === 'CompoundAssignOperator' || (tree.nodeType === 'BinaryOperator' && tree.node.detail === '=')
    || (tree.nodeType === 'UnaryOperator' && (tree.node.detail === '++' || tree.node.detail === '--'));

/** 두 번 평가하거나 순서를 바꾸면 결과가 달라질 수 있는 식. 함수가 순수한지는 알 수 없어 호출은 모두 센다. */
export function hasSideEffects(tree: Tree): boolean {
    for (const t of walk(tree)) {
        if (isAssignment(t) || ['Call', 'CXXMemberCall', 'CXXOperatorCall', 'CXXNew', 'CXXDelete', 'CXXThrow'].includes(t.nodeType)) return true;
        if ((t.nodeType === 'CXXConstruct' || t.nodeType === 'CXXTemporaryObject') && !/const (\w+::)*\w+ &\)/.test(t.node.arcana ?? '')) return true;
    }
    return false;
}

/** 이 이름 참조가 값을 읽기만 하는가. 아니면 쓰기 · 주소 · 참조 결합일 수 있다. */
export function isRead(reference: Tree): boolean {
    let t = reference;
    while (t.parent?.nodeType === 'Paren') t = t.parent;
    const parent = t.parent;
    if (!parent || parent.nodeType !== 'ImplicitCast') return false;
    return parent.node.detail === 'LValueToRValue' || (parent.node.detail === 'NoOp' && /^const\b/.test(typeOf(parent)));
}

const kSetAtomicNode = new Set(['DeclRef', 'IntegerLiteral', 'FloatingLiteral', 'StringLiteral', 'CharacterLiteral', 'CXXBoolLiteral', 'CXXNullPtrLiteral',
    'Paren', 'Call', 'CXXMemberCall', 'Member', 'ArraySubscript', 'CXXFunctionalCast', 'CXXStaticCast', 'CXXConstruct', 'CXXTemporaryObject', 'CXXThis']);
const kSetTightNode = new Set(['BinaryOperator', 'CompoundAssignOperator', 'UnaryOperator', 'Member', 'ArraySubscript', 'ConditionalOperator', 'CStyleCast',
    'CXXOperatorCall', 'CXXMemberCall']);

export const isAtomic = (expression: Tree): boolean => kSetAtomicNode.has(written(expression).nodeType);

/** expression 의 글을 use 자리에 넣을 때 괄호가 필요한가 */
export function substituted(expression: Tree, text: string, use: Tree): string {
    const parent = outerParent(use);
    return !isAtomic(expression) && parent && kSetTightNode.has(parent.nodeType) ? `( ${text} )` : text;
}

/** offset 이 함수 꼴 매크로의 인자 안인가(인자는 여러 번 평가되거나 문자열이 될 수 있다). */
export async function insideMacro(session: Session, document: Document, offset: number): Promise<boolean> {
    const masked = maskCode(document.text);
    let depth = 0;
    for (let i = offset - 1; i >= 0 && !';{}'.includes(masked[i]); i--) {
        if (masked[i] === ')') depth++;
        else if (masked[i] === '(') {
            if (depth > 0) {
                depth--;
                continue;
            }
            const name = /[A-Za-z_]\w*\s*$/.exec(masked.slice(Math.max(0, i - 100), i));
            if (name && (await session.symbolInfo(document.uri, document.lines.positionAt(i - name[0].length)))?.usr?.includes('@macro@')) return true;
        }
    }
    return false;
}

/** offset 을 감싸는 namespace 들(`a::b::`) */
export function namespaceAt(document: Document, offset: number): string {
    return symbolsAt(document.symbols, document.lines.positionAt(offset))
        .filter(s => s.kind === SymbolKind.Namespace && s.name !== '(anonymous namespace)').map(s => `${s.name}::`).join('');
}

/**
 * [start, end) 의 글을 namespace 가 useNamespace 인 자리에서도 같은 것을 가리키게 한정한다. keep 은 한정하지 않을 이름(인자).
 * edits 는 같은 구간에서 함께 바꿀 것(오프셋은 원문 기준).
 */
export async function qualified(session: Session, document: Document, start: number, end: number, useNamespace: string,
    edits: { start: number; end: number; newText: string }[] = []): Promise<string> {
    const masked = maskCode(document.text);
    const changes = [...edits];
    for (const match of masked.slice(start, end).matchAll(/[A-Za-z_]\w*/g)) {
        const at = start + match.index;
        // 객체 식을 앞에 붙인 멤버 이름은 한정하지 않는다
        if (/(::|\.|->)\s*$/.test(masked.slice(start, at)) || changes.some(c => at === c.start || at > c.start && at < c.end)) continue;
        const info = await session.symbolInfo(document.uri, document.lines.positionAt(at));
        // 지역 이름의 usr 에는 파일 위치가 들어간다(`c:a.cpp@120@F@f@x`)
        if (!info?.containerName || !info.usr || !/^c:(@N@\w+|@S@\w+|@E@\w+)*@(N|S|E|F|T)?@?/.test(info.usr) || /@F@.*@/.test(info.usr)) continue;
        const container = info.containerName.replace(/\(anonymous namespace\)::/g, '');
        if (container && !useNamespace.startsWith(container)) changes.push({ start: at, end: at, newText: container });
    }
    let out = '';
    let from = start;
    for (const change of changes.sort((a, b) => a.start - b.start || a.end - b.end)) {
        out += document.text.slice(from, change.start) + change.newText;
        from = change.end;
    }
    return out + document.text.slice(from, end);
}

/** [start, end) 를 지운다. 그 줄에 다른 글이 없으면 줄째 지운다. */
export function removal(text: string, start: number, end: number): { start: number; end: number; newText: string } {
    const lineStart = text.lastIndexOf('\n', start - 1) + 1;
    const after = /^[ \t]*(\/\/[^\r\n]*)?(\r?\n|$)/.exec(text.slice(end));
    if (/^[ \t]*$/.test(text.slice(lineStart, start)) && after) return { start: lineStart, end: end + after[0].length, newText: '' };
    return { start, end, newText: '' };
}

/** 선언 앞에 붙은 주석 줄까지 넓힌 시작. 주석뿐인 줄인지는 주석을 지운 글로 본다(`*out = 1;` 은 주석이 아니다). */
export function withLeadingComments(text: string, start: number): number {
    const masked = maskCode(text);
    let from = text.lastIndexOf('\n', start - 1) + 1;
    if (!/^[ \t]*$/.test(text.slice(from, start))) return start;
    while (from > 0) {
        const previous = text.lastIndexOf('\n', from - 2) + 1;
        // 블록 주석 안의 빈 줄은 주석의 일부다
        const insideBlock = text.lastIndexOf('/*', previous) > text.lastIndexOf('*/', previous);
        if (masked.slice(previous, from).trim() !== '' || text.slice(previous, from).trim() === '' && !insideBlock) break;
        from = previous;
    }
    return from;
}

/** `scope` 함수가 value 가 읽는 이름과 같은 이름의 다른 지역 · 인자를 선언하는가(글을 옮기면 그것을 가리키게 된다) */
export function capturedName(value: Tree, scope: Tree | undefined): string | undefined {
    if (!scope) return undefined;
    for (const t of walk(value)) {
        if (t.nodeType !== 'DeclRef' && t.nodeType !== 'Member' || t.nodeType === 'DeclRef' && / ParmVar /.test(t.node.arcana ?? '') && ancestor(t, a => a === scope)) continue;
        const name = t.node.detail;
        const id = / (?:Var|ParmVar) (0x\w+)/.exec(t.node.arcana ?? '')?.[1];
        const other = [...walk(scope)].some(n => (n.nodeType === 'Var' || n.nodeType === 'ParmVar') && n.node.detail === name
            && !(id && n.node.arcana?.includes(` ${id} `)));
        if (name && other) return name;
    }
    return undefined;
}

/** tree 가 root 안에서 `&&` · `||` 의 오른쪽이나 `?:` 의 가지에 있어 평가되지 않을 수 있는가 */
export function conditionallyEvaluated(tree: Tree, root: Tree): boolean {
    for (let t = tree; t !== root && t.parent; t = t.parent) {
        const parent = t.parent;
        const index = parent.children.indexOf(t);
        if (parent.nodeType === 'ConditionalOperator' && index > 0 || /^(&&|\|\|)$/.test(parent.node.detail ?? '') && index > 0) return true;
    }
    return false;
}

/**
 * 파일 앞의 include 묶음 뒤(없으면 `#pragma once` · include guard 뒤 · 파일 앞)의 오프셋.
 * `#if` 안의 include 와 코드 뒤의 include(`.inl`)는 자리로 삼지 않는다.
 */
export function afterIncludes(text: string): number {
    const masked = maskCode(text).split(/(?<=\n)/);
    let offset = 0;
    let depth = 0;
    const conditionals = new Conditionals(text);
    let best = { at: conditionals.body.start, depth: Number.MAX_SAFE_INTEGER };
    for (const line of masked) {
        offset += line.length;
        const directive = /^\s*#\s*(\w+)/.exec(line)?.[1];
        if (!directive && line.trim() !== '') break;
        if (directive?.startsWith('if')) depth++;
        else if (directive === 'endif') depth--;
        else if ((directive === 'include' || directive === 'pragma' && /\bonce\b/.test(line)) && depth <= best.depth
            && conditionals.at(offset - line.length) === undefined) best = { at: offset, depth };
    }
    return best.at;
}

/** `#include <name>` 이 없으면 include 묶음 뒤에 넣는 편집. */
export function includeEdits(text: string, names: string[]): { start: number; end: number; newText: string }[] {
    const missing = [...new Set(names)].filter(n => !new RegExp(`^\\s*#\\s*include\\s*<${n}>`, 'm').test(text));
    if (missing.length === 0) return [];
    const at = afterIncludes(text);
    return [{ start: at, end: at, newText: missing.map(n => `#include <${n}>${eolOf(text)}`).join('') }];
}
