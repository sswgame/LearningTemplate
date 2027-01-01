// 정의 생성 · getter/setter 생성.
import { Conditionals, linesBefore } from '../Text/Blocks';
import { eolOf, maskCode, Position } from '../../Common/CppText';
import type { OffsetEdit } from '../Text/Edits';
import { findReturnType, parseDeclarator, qualifyNested, templateHeads } from '../Text/Signature';
import { classAt, ClassModel, Member } from '../ClassModel';
import { deepestBlock } from './Namespaces';
import {
    contains, Document, DocumentSymbol, emptyResult, FeatureResult, Host, isClassType, isFunctionType, isHeader, Session, SymbolKind, symbolPath,
} from '../Host';

export interface AccessorStyle { getterPrefix: string; setterPrefix: string; indentUnit: string }

/** 커서의 선언 하나, 클래스 이름 위면 정의 없는 선언 모두의 정의를 짝 소스 파일에 만든다. */
export async function generateDefinitions(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const session = new Session(host);
    const header = await session.document(uri);
    const chain = symbolPath(header.symbols, s => contains(s.range, position)) ?? [];
    const functionSymbol = [...chain].reverse().find(s => isFunctionType(s.kind));
    const owner = [...chain].reverse().find(s => isClassType(s.kind));
    const candidates: DocumentSymbol[] = functionSymbol ? [functionSymbol] : (owner?.children ?? []).filter(s => isFunctionType(s.kind));
    if (candidates.length === 0) return emptyResult('커서 위치에 함수 선언이나 클래스가 없습니다');
    const masked = maskCode(header.text);
    const isTemplate = (s: DocumentSymbol): boolean => templateHeads(masked, header.lines.offsetAt(s.selectionRange.start)).length > 0;
    if ([...chain, ...candidates].some(isTemplate)) return emptyResult('템플릿의 정의 생성은 지원하지 않습니다');

    const paired = await host.request<string | null>('textDocument/switchSourceHeader', { uri: header.uri });
    const target = isHeader(header.uri) && paired ? await session.document(paired) : header;
    const eol = eolOf(target.text);
    const result = emptyResult();
    const blocks: string[] = [];
    let namespaces: string[] = [];
    for (const symbol of candidates) {
        const declarator = parseDeclarator(header.text, header.lines.offsetAt(symbol.selectionRange.start));
        if (!declarator) continue;
        const tail = /^[^;{]*/.exec(masked.slice(declarator.close + 1))![0];
        if (masked[declarator.close + 1 + tail.length] !== ';' || /=\s*(default|delete|0)\b/.test(tail)) continue;
        const found = await session.locations('textDocument/definition', header.uri, symbol.selectionRange.start);
        if (found.some(l => host.canonical(l.uri) !== header.uri || l.range.start.line !== symbol.selectionRange.start.line)) continue;

        const [info] = await host.request<{ containerName: string | null }[]>('textDocument/symbolInfo',
            { textDocument: { uri: header.uri }, position: symbol.selectionRange.start });
        const container = info?.containerName ?? '';
        const inside = enclosingNamespaces(target, container);
        namespaces = inside.names;
        const qualifier = container.slice(inside.names.map(n => `${n}::`).join('').length);
        const classChildren = owner?.children ?? [];
        const nested = new Set(classChildren.filter(s => isClassType(s.kind) || s.kind === SymbolKind.Enum).map(s => s.name));
        const span = findReturnType(header.text, header.lines.offsetAt(symbol.range.start), declarator);
        const trailing = span !== undefined && span[0] > declarator.close;
        const returnType = span && !trailing ? `${qualifyNested(header.text.slice(...span), qualifier, nested)} ` : '';
        const params = declarator.params.map(p => p.declarator).join(', ');
        let suffix = header.text.slice(declarator.close + 1, declarator.close + 1 + tail.length).replace(/\s*\b(override|final)\b/g, '').trimEnd();
        if (trailing) suffix = suffix.replace(header.text.slice(...span), qualifyNested(header.text.slice(...span), qualifier, nested));
        const list = header.text.slice(declarator.open + 1, declarator.close);
        const pad = /^\s/.test(list) && params ? ' ' : '';
        const inline = target === header ? 'inline ' : '';
        const head = `${inline}${trailing ? 'auto ' : returnType}${qualifier}${declarator.name}(${pad}${params}${pad})${suffix}`;
        blocks.push(symbol.kind === SymbolKind.Constructor ? `${head}${eol}{}` : `${head}${eol}{${eol}}`);
    }
    if (blocks.length === 0) return emptyResult('정의가 없는 선언이 없습니다');

    const at = enclosingNamespaces(target, namespaces.map(n => `${n}::`).join('')).insertAt;
    const lead = at >= target.text.length && !target.text.endsWith('\n') ? `${eol}${eol}` : eol;
    const newText = `${lead}${blocks.join(`${eol}${eol}`)}${eol}`;
    result.edits.set(target.uri, { text: target.text, edits: [{ start: at, end: at, newText }] });
    return result;
}

/**
 * container(`a::b::Foo::`) 중 대상 파일에 열려 있는 가장 깊은 namespace 와, 정의를 넣을 자리(그 닫는 중괄호 앞 · 없으면 파일 끝).
 * 파일 전체가 플랫폼 `#if` 안인 소스가 있어 `#if` 안의 namespace 도 쓴다(밖의 것이 먼저다).
 */
function enclosingNamespaces(target: Document, container: string): { names: string[]; insertAt: number } {
    const block = deepestBlock(target, container.split('::').filter(Boolean));
    if (block) return { names: block.path, insertAt: block.close };
    const using = /^\s*using\s+namespace\s+([\w:]+)\s*;/m.exec(maskCode(target.text))?.[1];
    return { names: using && container.startsWith(`${using}::`) ? using.split('::') : [], insertAt: new Conditionals(target.text).body.end };
}

const stemOf = (name: string): string => name.replace(/^(?:m_|_)+|_+$/g, '');

export function accessorText(member: Member, style: AccessorStyle, indent: string, eol: string, existing: ReadonlySet<string>): string {
    const stem = stemOf(member.name).replace(/^b(?=[A-Z])/, '');
    const title = stem.charAt(0).toUpperCase() + stem.slice(1);
    const nameWith = (prefix: string): string => (prefix === '' ? stem : prefix.endsWith('_') ? `${prefix}${stem}` : `${prefix}${title}`);
    const byReference = member.typeCategory === 'Record' || member.typeCategory === 'TemplateSpecialization';
    const isReference = member.typeCategory.endsWith('Reference');
    const isConst = /^const\b/.test(member.type) || /\bconst$/.test(member.type);
    const valueType = byReference ? `const ${member.type.replace(/^const\s+/, '')}&` : member.type;
    const body = (statement: string): string => `${indent}{${eol}${indent}    ${statement}${eol}${indent}}${eol}`;
    let out = '';
    const getter = nameWith(style.getterPrefix);
    if (!existing.has(getter)) out += `${indent}${valueType} ${getter}() const${eol}${body(`return ${member.name};`)}`;
    const setter = nameWith(style.setterPrefix);
    if (!isConst && !isReference && !existing.has(setter)) {
        const value = `new${title}`;
        out += `${out ? eol : ''}${indent}void ${setter}( ${valueType} ${value} )${eol}${body(`${member.name} = ${value};`)}`;
    }
    return out;
}

/** 커서의 멤버(클래스 이름 위면 멤버 모두)의 getter · setter 를 public 구역에 만든다. */
export async function generateAccessors(host: Host, uri: string, position: Position, style: AccessorStyle): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return emptyResult('커서 위치에서 클래스를 찾지 못했습니다');
    const picked = model.members.filter(m => contains(m.symbol.range, position));
    const members = (picked.length ? picked : model.members).filter(m => m.typeCategory !== 'ConstantArray');
    const { document } = model;
    const eol = eolOf(document.text);
    const indent = document.lines.indentAt(document.lines.offsetAt(model.symbol.range.start)) + style.indentUnit;
    const existing = new Set((model.symbol.children ?? []).filter(s => s.kind === SymbolKind.Method).map(s => s.name));
    const blocks = members.map(m => accessorText(m, style, indent, eol, existing)).filter(Boolean);
    if (blocks.length === 0) return emptyResult('만들 getter · setter 가 없습니다');
    const result = emptyResult();
    result.edits.set(document.uri, { text: document.text, edits: [publicEdit(model, blocks.join(eol))] });
    return result;
}

/**
 * 첫 public 구역의 끝(다음 접근 지정자 앞)에 줄들을 넣는 편집. public 이 없으면 클래스 끝에 `public:` 과 함께.
 * 접근 지정자가 `#if` 안에 있으면 어느 구역인지 빌드마다 달라 던진다.
 */
export function publicEdit(model: Pick<ClassModel, 'document' | 'symbol'>, lines: string): OffsetEdit {
    const { document, symbol } = model;
    const { text } = document;
    const masked = maskCode(text);
    const start = document.lines.offsetAt(symbol.range.start);
    const close = document.lines.offsetAt(symbol.range.end) - 1;
    const open = masked.indexOf('{', start);
    if (open < 0 || open >= close || masked[close] !== '}') throw new Error('클래스 몸통을 읽지 못했습니다(매크로로 여닫는 클래스)');
    const conditionals = new Conditionals(text);
    let depth = 0;
    let inPublic = /^\s*struct\b/.test(masked.slice(start, open));
    for (let i = open + 1; i < close; i++) {
        if (masked[i] === '{') depth++;
        else if (masked[i] === '}') depth--;
        if (depth !== 0 || /\w/.test(masked[i - 1])) continue;
        const label = /^(public|protected|private)\s*:(?!:)/.exec(masked.slice(i, i + 32));
        if (!label) continue;
        if (conditionals.at(i) !== conditionals.at(open)) throw new Error(`접근 지정자가 #if 안에 있어 넣을 자리를 정할 수 없습니다(${document.lines.positionAt(i).line + 1} 줄)`);
        if (inPublic && label[1] !== 'public') return linesBefore(text, i, lines);
        inPublic = label[1] === 'public';
    }
    return linesBefore(text, close, inPublic ? lines : `${document.lines.indentAt(start)}public:${eolOf(text)}${lines}`);
}
