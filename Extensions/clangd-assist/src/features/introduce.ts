// Introduce field / typedef / namespace alias.
import { identifierAt, maskCode, Position, Range, eolOf } from '../core/text';
import { normalizeType, qualifierStart } from '../core/signature';
import { ancestor, isExpression, isFunctionNode, nodeAt, removal, Tree, treeOf, typeOf, walk, written } from './ast';
import { Edits } from './inline';
import { Document, emptyResult, FeatureResult, Host, Session } from './host';

/** 선택(비었으면 커서)의 [start, end) 를 공백 없이 */
export function spanOf(document: Document, range: Range): [number, number] {
    let start = document.lines.offsetAt(range.start);
    let end = document.lines.offsetAt(range.end);
    while (start < end && /\s/.test(document.text[start])) start++;
    while (end > start && /[\s;]/.test(document.text[end - 1])) end--;
    return [start, end];
}

/** 선택한 식(또는 커서의 지역 변수 선언)을 멤버로 만든다. */
export async function introduceField(host: Host, uri: string, range: Range, name: string, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const root = await treeOf(session, document);
    const [start, end] = spanOf(document, range);
    const edits = new Edits();
    const eol = eolOf(document.text);
    const variable = start === end ? nodeAt(root, start, end, t => t.kind === 'Var') : undefined;
    const selected = variable ? undefined : nodeAt(root, start, end, t => isExpression(t) && t.start === start && t.end === end);
    const target = variable ?? (selected && written(selected));
    if (!target) return emptyResult('식 전체를 선택하거나 지역 변수 선언에 커서를 두세요');
    const method = ancestor(target, isFunctionNode);
    if (!method || !['CXXMethod', 'CXXConstructor', 'CXXDestructor'].includes(method.kind)) return emptyResult('멤버 함수 안에서만 멤버를 만듭니다');
    if (ancestor(target, t => t.kind === 'Lambda')) return emptyResult('람다 안의 식은 멤버로 만들지 않습니다');
    if (/ static\b/.test(method.node.arcana ?? '')) return emptyResult('static 함수에는 객체가 없습니다');
    if (/\)\s*const\b/.test(typeOf(method))) return emptyResult('const 함수에서는 멤버에 대입할 수 없습니다');
    const type = typeOf(target).replace(/^const\s+/, '');
    if (!type || /\(lambda|\(anonymous|\(unnamed|[&[]|\(\)|^</.test(type) || /\bauto\b/.test(type)) return emptyResult(`형식 '${type}' 을 멤버로 적을 수 없습니다`);

    // 클래스: 안에서 정의했으면 부모, 밖이면 선언을 따라간다
    let owner = document;
    let record = ancestor(method, t => t.kind === 'CXXRecord');
    if (!record) {
        const nameAt = new RegExp(`(~?\\b${(method.node.detail ?? '').replace(/^~/, '') || '\\w+'})\\s*\\(`).exec(maskCode(document.text).slice(method.start));
        const [declared] = nameAt
            ? await session.locations('textDocument/declaration', document.uri, document.lines.positionAt(method.start + nameAt.index)) : [];
        if (!declared) return emptyResult('함수의 클래스를 찾지 못했습니다');
        owner = await session.document(declared.uri);
        const at = owner.lines.offsetAt(declared.range.start);
        record = nodeAt(await treeOf(session, owner), at, at, t => t.kind === 'CXXRecord');
    }
    if (!record) return emptyResult('함수의 클래스를 찾지 못했습니다');
    if (record.children.some(c => c.kind === 'Field' && c.node.detail === name)) return emptyResult(`'${name}' 멤버가 이미 있습니다`);

    if (variable) {
        const statement = variable.parent!;
        if (statement.kind !== 'Decl' || statement.children.length > 1 || statement.parent?.kind !== 'Compound') {
            return emptyResult('블록 안에 선언 하나로 적은 지역 변수만 멤버로 만듭니다');
        }
        const local = variable.node.detail!;
        const nameAt = new RegExp(`\\b${local}\\b(?=\\s*(=|\\{|\\(|;))`).exec(maskCode(document.text).slice(variable.start, statement.end));
        if (!nameAt) return emptyResult('선언을 읽지 못했습니다');
        const offset = variable.start + nameAt.index;
        for (const reference of await session.references(document.uri, document.lines.positionAt(offset), false)) {
            const at = document.lines.offsetAt(reference.range.start);
            if (at === offset) continue;
            if (identifierAt(maskCode(document.text), at) === local) edits.replace(document, at, at + local.length, name);
            else edits.report(document, at, '매크로 안의 사용이라 직접 고쳐야 합니다');
        }
        const initializer = variable.children.find(isExpression);
        const source = initializer && written(initializer);
        if (source && source.start > offset && /\bcinit\b/.test(variable.node.arcana ?? '')) {
            edits.replace(document, statement.start, source.start, `${name} = `);
        } else if (source && source.start >= offset) {
            const rest = document.text.slice(offset + local.length, variable.end).trim();
            edits.replace(document, statement.start, variable.end, `${name} = ${type}${rest.startsWith('=') ? rest.slice(1).trim() : rest}`);
        } else {
            const cut = removal(document.text, statement.start, statement.end);
            edits.replace(document, cut.start, cut.end, '');
        }
    } else {
        // 선언하는 문장 앞에 대입을 넣는다. 반복 조건 · 단락 평가 안이면 평가 횟수가 바뀐다
        let statement: Tree = selected!;
        while (statement.parent && statement.parent.kind !== 'Compound') {
            const parent: Tree = statement.parent;
            if (['While', 'For', 'Do', 'ConditionalOperator', 'CXXForRange', 'Case', 'Default'].includes(parent.kind)
                || /^(&&|\|\|)$/.test(parent.node.detail ?? '')) {
                return emptyResult('반복 · 단락 평가 · ?: · case 안의 식은 평가하는 조건이 바뀌어 옮기지 않습니다');
            }
            // if 의 가지(중괄호 없음)를 벗어나면 조건과 상관없이 평가된다. 가지는 조건 뒤의 자식이다
            const branches = /\bhas_else\b/.test(parent.node.arcana ?? '') ? 2 : 1;
            if (parent.kind === 'If' && parent.children.indexOf(statement) >= parent.children.length - branches) {
                return emptyResult('중괄호 없는 if 가지 안의 식은 옮기지 않습니다');
            }
            statement = parent;
        }
        if (!statement.parent || method.kind === 'CXXConstructor' && statement.start < 0) return emptyResult('식이 든 문장을 찾지 못했습니다');
        const indent = document.lines.indentAt(statement.start);
        const value = document.text.slice(start, end);
        if (statement === selected || written(statement) === target) {
            edits.replace(document, start, end, `${name} = ${value}`);
        } else {
            edits.replace(document, statement.start, statement.start, `${name} = ${value};${eol}${indent}`);
            edits.replace(document, start, end, name);
        }
    }

    const masked = maskCode(owner.text);
    const fields = record.children.filter(c => c.kind === 'Field');
    const classIndent = owner.lines.indentAt(record.start);
    const initial = /^[*]|\*$/.test(type) ? '{ nullptr }' : '{}';
    if (fields.length) {
        const field = fields[fields.length - 1];
        const after = masked.indexOf(';', field.end) + 1;
        edits.replace(owner, after, after, `${eol}${owner.lines.indentAt(field.start)}${type} ${name}${initial};`);
    } else {
        const close = masked.lastIndexOf('}', record.end);
        const line = masked.lastIndexOf('\n', close) + 1;
        edits.replace(owner, line, line, `${eol}${classIndent}private:${eol}${classIndent}${indentUnit}${type} ${name}${initial};${eol}`);
    }
    return edits.finish();
}

/** 선언이 놓인 자리(TU 나 namespace 의 직접 자식) */
function topLevel(tree: Tree): Tree {
    let t = tree;
    while (t.parent && t.parent.kind !== 'TranslationUnit' && t.parent.kind !== 'Namespace') t = t.parent;
    return t;
}

/** 선택한 형식에 별칭을 만들고 파일에서 같은 형식을 적은 곳을 바꾼다. */
export async function introduceTypedef(host: Host, uri: string, range: Range, name: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const root = await treeOf(session, document);
    const [start, end] = spanOf(document, range);
    const isType = (t: Tree): boolean => t.node.role === 'type' && t.start >= 0;
    const selected = nodeAt(root, start, end, t => isType(t) && t.start === start && (start === end || t.end === end));
    if (!selected) return emptyResult('형식 전체를 선택하세요');
    const source = document.text.slice(selected.start, selected.end);
    if (/\bauto\b/.test(source) || /[()]/.test(source.replace(/<.*>/s, ''))) return emptyResult('auto · 함수 형식은 별칭으로 만들지 않습니다');
    const edits = new Edits();
    const same = normalizeType(source);
    const indirect = /[*&]\s*$/.test(source);
    const found = new Map<number, Tree>();
    for (const t of walk(root)) {
        if (isType(t) && normalizeType(document.text.slice(t.start, t.end)) === same) found.set(t.start, t);
    }
    const scope = topLevel(selected);
    const masked = maskCode(document.text);
    for (const t of found.values()) {
        if (t.start < scope.start) continue;
        if (indirect && /\b(const|volatile)\s+$/.test(masked.slice(Math.max(0, t.start - 20), t.start))) {
            edits.report(document, t.start, 'const 가 앞에 붙은 자리는 별칭으로 바꾸면 뜻이 달라져 그대로 둡니다');
        } else edits.replace(document, t.start, t.end, name);
    }
    const line = document.text.lastIndexOf('\n', scope.start - 1) + 1;
    const indent = document.lines.indentAt(scope.start);
    edits.replace(document, line, line, `${indent}using ${name} = ${source};${eolOf(document.text)}`);
    return edits.finish();
}

/** 커서의 `a::b::` 한정자에 별칭을 만든다. 헤더에서는 함수 안에만 만든다. */
export async function introduceNamespaceAlias(host: Host, uri: string, position: Position, name: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const masked = maskCode(document.text);
    let at = document.lines.offsetAt(position);
    while (at > 0 && /\w/.test(masked[at - 1])) at--;
    // 커서가 마지막 이름에 있으면 한 칸 앞 한정자를 고른다
    let word = identifierAt(masked, at);
    if (!/^\s*::/.test(masked.slice(at + word.length))) {
        const before = /([A-Za-z_]\w*)\s*::\s*$/.exec(masked.slice(0, at));
        if (!before) return emptyResult('namespace 한정자에 커서를 두세요');
        at = before.index;
        word = before[1];
    }
    const info = await session.symbolInfo(document.uri, document.lines.positionAt(at));
    if (!info?.usr?.endsWith(`@N@${word}`)) return emptyResult(`'${word}' 은 namespace 가 아닙니다`);
    const from = qualifierStart(masked, at);
    const written = masked.slice(from, at + word.length).replace(/\s+/g, '');
    const root = await treeOf(session, document);
    const fn = nodeAt(root, at, at, isFunctionNode);
    const header = /\.(h|hh|hpp|hxx|inl)$/i.test(document.uri);
    if (header && !fn?.children.some(c => c.kind === 'Compound')) return emptyResult('헤더의 namespace 범위에는 별칭을 만들지 않습니다(함수 안에서 쓰세요)');
    const eol = eolOf(document.text);
    const edits = new Edits();
    let insert: number;
    let indent: string;
    let limit = document.text.length;
    if (header) {
        const body = fn!.children.find(c => c.kind === 'Compound')!;
        const first = body.children.find(c => c.start >= 0)!;
        insert = document.text.lastIndexOf('\n', first.start - 1) + 1;
        indent = document.lines.indentAt(first.start);
        limit = body.end;
    } else {
        const scope = topLevel(nodeAt(root, at, at, t => t.start >= 0 && t.kind !== 'Namespace' && t.kind !== 'TranslationUnit')!);
        insert = document.text.lastIndexOf('\n', scope.start - 1) + 1;
        indent = document.lines.indentAt(scope.start);
    }
    const pattern = new RegExp(`(?<![\\w:])(::)?${written.replace(/^::/, '').split('::').join('\\s*::\\s*')}(?=\\s*::)`, 'g');
    for (const match of masked.matchAll(pattern)) {
        if (match.index >= insert && match.index < limit) edits.replace(document, match.index, match.index + match[0].length, name);
    }
    edits.replace(document, insert, insert, `${indent}namespace ${name} = ${written};${eol}`);
    return edits.finish();
}
