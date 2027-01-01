// `= default` · `= delete` · `= 0` 붙이기.
import { maskCode, Position, skipSpace } from '../../Common/CppText';
import { parseConstructor } from '../Text/InitializerList';
import { parseDeclarator, qualifierStart } from '../Text/Signature';
import { ancestor, isFunctionNode, nodeAt, removal, Tree, treeOf, typeOf, withLeadingComments } from '../Ast';
import { Edits } from './Inline';
import { Document, emptyResult, FeatureResult, Host, Session } from '../Host';

export type Specifier = 'default' | 'delete' | 'pure';

interface Site { document: Document; node: Tree; nameAt: number; close: number; body: Tree | undefined; inClass: boolean }

async function siteAt(session: Session, uri: string, position: Position): Promise<Site | undefined> {
    const document = await session.document(uri);
    const at = document.lines.offsetAt(position);
    const node = nodeAt(await treeOf(session, document), at, at, isFunctionNode);
    if (!node) return undefined;
    const masked = maskCode(document.text);
    const simple = (node.node.detail ?? '').replace(/^~/, '');
    const pattern = node.nodeType === 'CXXDestructor' ? /~\s*\w+\s*(<[^>]*>)?\s*\(/g
        : simple.startsWith('operator') ? /\boperator\b/g
            : new RegExp(`\\b${simple || ancestor(node, t => t.nodeType === 'CXXRecord')?.node.detail || '\\w+'}\\s*\\(`, 'g');
    pattern.lastIndex = node.start;
    const found = pattern.exec(masked);
    const declarator = found && found.index < node.end ? parseDeclarator(document.text, found.index) : undefined;
    if (!declarator) return undefined;
    return {
        document, node, nameAt: declarator.nameStart, close: declarator.close,
        body: node.children.find(c => c.nodeType === 'Compound'),
        inClass: node.parent?.nodeType === 'CXXRecord',
    };
}

export async function addSpecifier(host: Host, uri: string, position: Position, specifier: Specifier): Promise<FeatureResult> {
    const session = new Session(host);
    const here = await siteAt(session, uri, position);
    if (!here) return emptyResult('함수 선언 · 정의에 커서를 두세요');
    // 선언(클래스 안)과 클래스 밖 정의를 함께 찾는다
    let declaration = here;
    let definition: Site | undefined = here.body ? here : undefined;
    const name = here.document.lines.positionAt(here.nameAt);
    for (const method of ['textDocument/declaration', 'textDocument/definition']) {
        for (const location of await session.locations(method, here.document.uri, name)) {
            const other = await siteAt(session, location.uri, location.range.start);
            if (!other || other.document.uri === here.document.uri && other.node.start === here.node.start) continue;
            if (other.inClass && !here.inClass) declaration = other;
            if (other.body) definition = other;
        }
    }
    const { document, node, close } = declaration;
    const masked = maskCode(document.text);
    const edits = new Edits();
    const refuse = (reason: string): FeatureResult => emptyResult(reason);
    if (!declaration.inClass && declaration.node.nodeType !== 'Function') return refuse('클래스 안의 선언을 찾지 못했습니다');
    const tail = masked.slice(close + 1, node.end);
    if (/=\s*(default|delete|0)\b/.test(tail)) return refuse('이미 `= default` · `= delete` · `= 0` 이 있습니다');

    const record = ancestor(node, t => t.nodeType === 'CXXRecord')?.node.detail ?? '';
    const params = parseDeclarator(document.text, declaration.nameAt)!.params;
    const self = (type: string): boolean => new RegExp(`^(const\\s+)?${record}(<.*>)?\\s*&&?$`).test(type.trim());
    if (specifier === 'default') {
        const special = node.nodeType === 'CXXConstructor' && (params.length === 0 || params.length === 1 && self(params[0].type))
            || node.nodeType === 'CXXDestructor' || node.node.detail === 'operator=' && params.length === 1 && self(params[0].type);
        if (!special) return refuse('`= default` 는 기본 · 복사 · 이동 생성자, 소멸자, 복사 · 이동 대입에만 붙입니다(C++17)');
    }
    if (specifier === 'pure') {
        if (node.nodeType === 'CXXConstructor' || !/ virtual\b|Overrides:/.test(node.node.arcana ?? '') && !/\b(override|final)\b/.test(tail)) {
            return refuse('`= 0` 은 가상 함수에만 붙입니다');
        }
    }

    if (specifier === 'pure' && node.nodeType === 'CXXDestructor' && (!definition || definition.node === node)) {
        return refuse('순수 가상 소멸자는 클래스 밖 정의가 있어야 링크됩니다');
    }

    const emptyBody = (site: Site): boolean => {
        const braces = /^\{\s*(return\s*\*\s*this\s*;\s*)?\}$/.test(masked === '' ? '' : maskCode(site.document.text).slice(site.body!.start, site.body!.end).trim());
        const comment = /\/[/*]/.test(site.document.text.slice(site.body!.start, site.body!.end));
        if (!braces || comment) return false;
        if (site.node.nodeType !== 'CXXConstructor') return true;
        return parseConstructor(site.document.text, site.nameAt)?.entries.length === 0;
    };
    /** 선언자 뒤부터 본문 끝까지를 newText 로 */
    const replaceBody = (site: Site, newText: string): void => {
        const code = maskCode(site.document.text);
        let from = site.body!.start;
        if (site.node.nodeType === 'CXXConstructor') from = parseConstructor(site.document.text, site.nameAt)!.headEnd;
        while (/\s/.test(code[from - 1])) from--;
        const end = site.body!.end + (/^[ \t]*;/.exec(site.document.text.slice(site.body!.end))?.[0].length ?? 0);
        edits.replace(site.document, from, end, newText);
    };

    if (definition && definition.node.start === node.start && definition.document === document) {
        if (specifier === 'delete') replaceBody(definition, ' = delete;');
        else if (!emptyBody(definition)) return refuse('본문 · 초기화 목록이 비어 있지 않아 바꾸지 않았습니다(코드가 사라집니다)');
        else replaceBody(definition, specifier === 'pure' ? ' = 0;' : ' = default;');
    } else {
        const semicolon = skipSpace(masked, node.end);
        const insert = masked[semicolon] === ';' ? node.end : -1;
        if (insert < 0) return refuse('선언 끝을 찾지 못했습니다');
        if (specifier === 'default' && definition) {
            if (!emptyBody(definition)) return refuse('정의의 본문 · 초기화 목록이 비어 있지 않아 바꾸지 않았습니다');
            replaceBody(definition, ' = default;');
        } else {
            edits.replace(document, insert, insert, specifier === 'pure' ? ' = 0' : ` = ${specifier}`);
        }
        if (specifier === 'delete' && definition) {
            const code = maskCode(definition.document.text);
            const end = definition.body!.end;
            const start = withLeadingComments(definition.document.text,
                definition.node.start >= 0 ? definition.node.start : qualifierStart(code, definition.nameAt));
            const cut = removal(definition.document.text, start, end);
            edits.replace(definition.document, cut.start, cut.end, '');
        }
        if (specifier === 'pure' && definition) edits.report(definition.document, definition.nameAt, '순수 가상에도 둘 수 있는 정의라 남겨 두었습니다');
    }

    if (specifier === 'delete') {
        for (const use of await session.references(document.uri, document.lines.positionAt(declaration.nameAt), false)) {
            const where = await session.document(use.uri);
            const offset = where.lines.offsetAt(use.range.start);
            const own = [declaration, definition].some(s => s && s.document === where && offset >= s.node.start && offset <= s.node.end);
            if (!own) edits.report(where, offset, '지운(= delete) 함수를 쓰는 곳입니다');
        }
    }
    if (specifier === 'pure') {
        edits.report(document, declaration.nameAt, `${record} 는 추상 클래스가 됩니다. 객체를 만드는 곳과 재정의하지 않은 파생 클래스를 확인하세요(${typeOf(node)})`);
    }
    return edits.finish();
}
