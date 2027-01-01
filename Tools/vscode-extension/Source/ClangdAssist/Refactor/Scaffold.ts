// 재정의 멤버 · 파생 클래스 · Google Mock · 문서 주석 · 사용에서 선언 생성.
import { eolOf, maskCode, padParens, Position } from '../../Common/CppText';
import { linesBefore } from '../Text/Blocks';
import { findReturnType, parseDeclarator, templateHeads } from '../Text/Signature';
import { ancestor, bareTypeName, isExpression, isFunctionNode, nodeAt, Tree, treeOf, typeOf, walk, written } from '../Ast';
import { classAt, ClassModel } from '../ClassModel';
import { publicEdit } from './Generate';
import { Edits } from './Inline';
import { contains, Document, emptyResult, FeatureResult, Host, isFunctionType, Session, symbolPath } from '../Host';

/** 클래스 안에서 아직 재정의하지 않은 가상 함수(clangd 의 코드 완성이 준다). */
export async function overridable(host: Host, uri: string, position: Position): Promise<string[]> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return [];
    const { document, symbol } = model;
    const close = maskCode(document.text).lastIndexOf('}', document.lines.offsetAt(symbol.range.end));
    const found = await host.request<{ items: { label: string; insertText?: string }[] } | null>('textDocument/completion',
        { textDocument: { uri: document.uri }, position: document.lines.positionAt(close) });
    return [...new Set((found?.items ?? []).map(i => (i.insertText ?? i.label).trim()).filter(t => /\)[^()]*\boverride$/.test(t)))];
}

export async function generateOverrides(host: Host, uri: string, position: Position, chosen: string[], indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model || chosen.length === 0) return emptyResult('재정의할 가상 함수가 없습니다');
    const edits = new Edits();
    insertPublic(edits, model, chosen.map(c => `${padParens(c)};`), indentUnit);
    return edits.finish();
}

/** 클래스의 public 구역 끝에 줄들을 넣는다(public 이 없으면 `public:` 과 함께). */
export function insertPublic(edits: Edits, model: ClassModel, lines: string[], indentUnit: string): void {
    const { document, symbol } = model;
    const indent = document.lines.indentAt(document.lines.offsetAt(symbol.range.start)) + indentUnit;
    edits.insert(document, publicEdit(model, lines.map(l => indent + l + eolOf(document.text)).join('')));
}

/** 클래스 뒤에 파생 클래스 뼈대를 만든다. 순수 가상은 clangd 의 Override pure virtual methods 로 채운다. */
export async function createDerivedClass(host: Host, uri: string, position: Position, name: string, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return emptyResult('커서 위치에서 클래스를 찾지 못했습니다');
    const { document, symbol } = model;
    if (/\bfinal\b/.test(maskCode(document.text).slice(document.lines.offsetAt(symbol.selectionRange.end)).split('{')[0])) {
        return emptyResult('final 클래스입니다');
    }
    const eol = eolOf(document.text);
    const indent = document.lines.indentAt(document.lines.offsetAt(symbol.range.start));
    const end = document.lines.offsetAt(symbol.range.end);
    const at = end + (/^\s*;/.exec(document.text.slice(end))?.[0].length ?? 0);
    const body = [`class ${name} : public ${model.name}`, '{', 'public:', `${indentUnit}using ${model.name}::${model.name};`, '};'];
    const edits = new Edits();
    edits.replace(document, at, at, `${eol}${eol}${body.map(l => indent + l).join(eol)}`);
    return edits.finish();
}

/** 클래스가 선언한 가상 함수의 Google Mock 클래스를 클래스 뒤에 만든다. */
export async function generateMock(host: Host, uri: string, position: Position, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return emptyResult('커서 위치에서 클래스를 찾지 못했습니다');
    const { document, symbol } = model;
    const start = document.lines.offsetAt(symbol.range.start);
    const record = nodeAt(await treeOf(session, document), document.lines.offsetAt(symbol.selectionRange.start), undefined, t => t.nodeType === 'CXXRecord');
    const wrap = (type: string): string => (/,/.test(type) ? `( ${type} )` : type);
    const methods: string[] = [];
    for (const method of record?.children ?? []) {
        const arcana = method.node.arcana ?? '';
        if (method.nodeType !== 'CXXMethod' || !/ virtual\b|Overrides:/.test(arcana) || method.node.detail?.startsWith('operator') || method.start < 0) continue;
        const signature = typeOf(method);
        const returns = signature.slice(0, signature.indexOf('(')).trim();
        const params = method.children.filter(c => c.nodeType === 'FunctionProto').flatMap(c => c.children.filter(p => p.nodeType === 'ParmVar'))
            .map(p => wrap(typeOf(p)));
        const tail = signature.slice(signature.lastIndexOf(')') + 1);
        const qualifiers = [/\bconst\b/.test(tail) && 'const', /\bnoexcept\b/.test(tail) && 'noexcept', 'override'].filter(Boolean);
        methods.push(`MOCK_METHOD( ${wrap(returns)}, ${method.node.detail}, ( ${params.join(', ')} ), ( ${qualifiers.join(', ')} ) );`);
    }
    if (methods.length === 0) return emptyResult('이 클래스가 선언한 가상 함수가 없습니다');
    const eol = eolOf(document.text);
    const indent = document.lines.indentAt(start);
    const end = document.lines.offsetAt(symbol.range.end);
    const at = end + (/^\s*;/.exec(document.text.slice(end))?.[0].length ?? 0);
    const body = [`class Mock${model.name} : public ${model.name}`, '{', 'public:', ...methods.map(m => indentUnit + m), '};'];
    const edits = new Edits();
    edits.replace(document, at, at, `${eol}${eol}${body.map(l => indent + l).join(eol)}`);
    edits.report(document, start, '<gmock/gmock.h> 포함과 기반 클래스의 가상 함수는 직접 확인하세요');
    return edits.finish();
}

// 함수 위에 블록 문서 주석 뼈대(이 저장소 헤더의 꼴). 인자 · 반환이 없으면 한 줄이고, 줄 끝 공백을 남기지 않는다
export async function generateDocComment(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const symbol = symbolPath(document.symbols, s => isFunctionType(s.kind) && contains(s.range, position))?.pop();
    const declarator = symbol && parseDeclarator(document.text, document.lines.offsetAt(symbol.selectionRange.start));
    if (!symbol || !declarator) return emptyResult('함수에 커서를 두세요');
    const start = document.lines.offsetAt(symbol.range.start);
    // 템플릿이면 `template <…>` 줄 위에
    const masked = maskCode(document.text);
    const [head] = templateHeads(masked, declarator.nameStart);
    const top = head ? masked.lastIndexOf('template', head[0]) : start;
    const line = document.text.lastIndexOf('\n', top - 1) + 1;
    if (/(\/\/\/|\*\/)[^\n]*\r?\n$/.test(document.text.slice(0, line))) return emptyResult('이미 주석이 있습니다');
    const span = findReturnType(document.text, start, declarator);
    const returns = span && document.text.slice(...span) !== 'void';
    const indent = document.lines.indentAt(top);
    const tags = [...declarator.params.filter(p => p.name).map(p => `@param ${p.name}`), ...(returns ? ['@return'] : [])];
    const lines = tags.length ? ['/**', ' * @brief', ...tags.map(tag => ` * ${tag}`), ' */'] : ['/** @brief */'];
    const edits = new Edits();
    edits.insert(document, linesBefore(document.text, top, lines.map(l => `${indent}${l}${eolOf(document.text)}`).join('')));
    return edits.finish();
}

/** 적힌 식의 형식을 인자 형식으로 */
function parameterType(value: Tree): string {
    const type = typeOf(written(value));
    const array = /^(.*)\[\d*\]$/.exec(type);
    if (array) return `${array[1].trim()}*`;
    const bare = bareTypeName(type);
    return written(value).node.role === 'expression' && /^[A-Z]|::|</.test(bare) ? `const ${bare}&` : bare;
}

/** 결과를 쓰는 자리에서 반환 형식을 정한다. 모르면 undefined. */
function expectedType(use: Tree): string | undefined {
    let t = use;
    while (t.parent && ['ImplicitCast', 'Paren', 'ExprWithCleanups'].includes(t.parent.nodeType)) t = t.parent;
    const parent = t.parent;
    if (!parent || parent.nodeType === 'Compound') return 'void';
    if (parent.nodeType === 'Var') return typeOf(parent);
    if (parent.nodeType === 'Return') {
        const fn = ancestor(parent, isFunctionNode);
        return fn && typeOf(fn).split('(')[0].trim();
    }
    if (parent.node.detail === '=' && parent.children[1] === t) {
        const left = typeOf(parent.children[0]);
        return /dependent/.test(left) ? undefined : left;
    }
    return ['If', 'While'].includes(parent.nodeType) || /^(&&|\|\||!)$/.test(parent.node.detail ?? '') ? 'bool' : undefined;
}

/** 선언이 없는 이름의 사용에서 자유 함수 · 멤버 함수 · 멤버 변수 선언을 만든다. */
export async function generateFromUsage(host: Host, uri: string, position: Position, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const root = await treeOf(session, document);
    const offset = document.lines.offsetAt(position);
    const eol = eolOf(document.text);
    const unknown = nodeAt(root, offset, offset, t => t.nodeType === 'UnresolvedLookup' || t.nodeType === 'Recovery' && t.children.length === 1);
    if (!unknown) return emptyResult('선언이 없는 함수 호출 · 멤버 접근에 커서를 두세요');
    const member = unknown.nodeType === 'Recovery';
    const text = document.text.slice(unknown.start, unknown.end);
    const name = /[A-Za-z_]\w*$/.exec(text)?.[0];
    if (!name) return emptyResult('이름을 읽지 못했습니다');
    const call = member ? (unknown.parent?.nodeType === 'Call' && unknown.parent.children[0] === unknown ? unknown.parent : undefined) : unknown.parent;
    const args = call ? call.children.slice(1).filter(isExpression) : [];
    if (args.some(a => [...walk(a)].some(t => /dependent|<overloaded/.test(typeOf(t))))) return emptyResult('인자의 형식을 알 수 없습니다');
    const names = new Set<string>();
    const params = args.map((a, i) => {
        let param = written(a).nodeType === 'DeclRef' ? written(a).node.detail! : `arg${i + 1}`;
        if (names.has(param)) param = `${param}${i + 1}`;
        names.add(param);
        return `${parameterType(a)} ${param}`;
    });
    const list = params.length ? `( ${params.join(', ')} )` : '()';
    const edits = new Edits();

    if (!member) {
        const returns = expectedType(call!) ?? 'void';
        let top: Tree = unknown;
        while (top.parent && top.parent.nodeType !== 'TranslationUnit' && top.parent.nodeType !== 'Namespace') top = top.parent;
        edits.insert(document, linesBefore(document.text, top.start, `${document.lines.indentAt(top.start)}${returns} ${name}${list};${eol}${eol}`));
        return edits.finish();
    }

    const object = bareTypeName(typeOf(written(unknown.children[0]))).replace(/\s*\*$/, '');
    if (!object || /dependent|[<(]/.test(object)) return emptyResult('객체의 클래스를 알 수 없습니다');
    // 객체 식의 형식이 선언된 곳: 선언 → 그 선언의 형식 이름
    const receiver = written(unknown.children[0]);
    const [owner] = await session.locations('textDocument/typeDefinition', document.uri,
        document.lines.positionAt(receiver.nodeType === 'Member' ? receiver.end - (receiver.node.detail?.length ?? 1) : receiver.start));
    if (!owner) return emptyResult(`'${object}' 의 정의를 찾지 못했습니다`);
    const where: Document = await session.document(owner.uri);
    const model = await classAt(session, where.uri, owner.range.start);
    if (!model) return emptyResult(`'${object}' 클래스를 읽지 못했습니다`);
    if (call) {
        insertPublic(edits, model, [`${expectedType(call) ?? 'void'} ${name}${list};`], indentUnit);
    } else {
        let t = unknown;
        while (t.parent && t.parent.nodeType === 'ImplicitCast') t = t.parent;
        const assigned = t.parent?.node.detail === '=' && t.parent.children[0] === t ? bareTypeName(typeOf(written(t.parent.children[1]))) : expectedType(unknown);
        if (!assigned || assigned === 'void') return emptyResult('멤버의 형식을 정할 수 없습니다');
        insertPublic(edits, model, [`${assigned} ${name}{};`], indentUnit);
    }
    return edits.finish();
}
