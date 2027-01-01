// 함수 시그니처 변경: 선언 · 정의 · 오버라이드 · 호출부.
import { findClose, hasLooseComment, identifierAt, maskCode, Position, skipSpace, splitTopLevel } from '../../Common/CppText';
import { nestedTypeNames } from '../ClassModel';
import {
    contains, Document, Edits, emptyResult, FeatureResult, functionAt, FunctionSite, functionSite, Host, isClassType, Location, returnTypeSpan, Session, SymbolKind, symbolPath,
} from '../Host';
import { simpleName } from '../Text/InitializerList';
import { joinDefaults, NewSignature, normalizeType, planCall, qualifierStart, qualifyNested, renderList, renderParameter } from '../Text/Signature';

export interface Target { session: Session; primary: FunctionSite; returnType: string; isConstructor: boolean }

function siteAt(document: Document, position: Position): FunctionSite | undefined {
    const symbol = functionAt(document.symbols, position, 'selectionRange');
    return symbol && functionSite(document, symbol);
}

/** 커서가 가리키는 함수(선언 · 정의 · 호출 어디든)의 지금 시그니처를 읽는다. */
export async function readSignature(host: Host, uri: string, position: Position): Promise<{ target: Target; signature: NewSignature } | undefined> {
    const session = new Session(host);
    let document = await session.document(uri);
    let primary = siteAt(document, position);
    if (!primary) {
        const [declared] = await session.locations('textDocument/declaration', document.uri, position);
        if (!declared) return undefined;
        document = await session.document(declared.uri);
        primary = siteAt(document, declared.range.start);
    } else if (primary.hasBody) {
        // 정의에서 시작하면 기본값이 있는 선언을 기준으로 삼는다
        const [declared] = await session.locations('textDocument/declaration', document.uri, primary.symbol.selectionRange.start);
        if (declared) {
            const other = await session.document(declared.uri);
            primary = siteAt(other, declared.range.start) ?? primary;
        }
    }
    if (!primary) return undefined;
    const span = returnTypeSpan(primary);
    const returnType = span ? primary.document.text.slice(...span) : '';
    return {
        target: { session, primary, returnType, isConstructor: primary.symbol.kind === SymbolKind.Constructor },
        signature: {
            returnType,
            params: primary.declarator.params.map((p, from) => ({ from, type: p.type, name: p.name, defaultValue: p.defaultValue })),
        },
    };
}

/** 선언 · 정의 · 오버라이드(sites)와 나머지 참조(usages). */
async function collect(session: Session, primary: FunctionSite): Promise<{ sites: FunctionSite[]; usages: Location[] }> {
    const sites = new Map<string, FunctionSite>();
    const usages = new Map<string, Location>();
    const keyOf = (uri: string, p: Position): string => `${session.host.canonical(uri)}:${p.line}:${p.character}`;
    const queue: FunctionSite[] = [primary];
    sites.set(keyOf(primary.document.uri, primary.symbol.selectionRange.start), primary);
    for (let next = queue.pop(); next; next = queue.pop()) {
        const { uri } = next.document;
        const at = next.symbol.selectionRange.start;
        const related = [
            ...await session.references(uri, at, true),
            ...await session.locations('textDocument/implementation', uri, at),
            ...await session.locations('textDocument/declaration', uri, at),
            ...await session.locations('textDocument/definition', uri, at),
        ];
        for (const location of related) {
            const key = keyOf(location.uri, location.range.start);
            if (sites.has(key)) continue;
            const site = siteAt(await session.document(location.uri), location.range.start);
            const sameName = site && keyOf(site.document.uri, site.symbol.selectionRange.start) === key
                && site.declarator.name === primary.declarator.name;
            if (sameName) {
                sites.set(key, site);
                usages.delete(key);
                queue.push(site);
            } else {
                usages.set(key, location);
            }
        }
    }
    return { sites: [...sites.values()], usages: [...usages.values()] };
}

export async function changeSignature(target: Target, next: NewSignature): Promise<FeatureResult> {
    const { session, primary, isConstructor } = target;
    if (primary.document.symbols.length === 0) return emptyResult('clangd 가 이 파일을 아직 읽지 못했습니다');
    const edits = new Edits();

    const old = primary.declarator.params;
    const { sites, usages } = await collect(session, primary);
    const classSymbol = symbolPath(primary.document.symbols, s => isClassType(s.kind) && contains(s.range, primary.symbol.selectionRange.start))?.pop();
    const nested = nestedTypeNames(classSymbol);
    const returnChanged = !isConstructor && normalizeType(next.returnType) !== normalizeType(target.returnType);
    const listChanged = next.params.length !== old.length || next.params.some((p, i) => p.from !== i
        || p.name !== old[i].name || normalizeType(p.type) !== normalizeType(old[i].type));
    const anyBodiless = sites.some(s => !s.hasBody);
    // 기본값은 가상 함수 선언마다 다를 수 있고 기반 클래스에만 있기도 하다(`Base*` 로 부른 호출)
    const oldDefaults = old.map((p, i) => p.defaultValue ?? sites.map(s => s.declarator.params[i]?.defaultValue).find(v => v !== undefined));

    // 선언 하나라도 고치지 못하면 일부만 바뀌어 서로 어긋나므로 아무것도 바꾸지 않는다
    const commented = listChanged ? sites.filter(s =>
        hasLooseComment(s.document.text, s.declarator.open, s.declarator.close, s.declarator.params)) : [];
    if (commented.length > 0) {
        for (const site of commented) {
            edits.report(site.document, site.declarator.nameStart, '인자 목록에 주석이 있어 아무것도 바꾸지 않았습니다. 주석을 옮기고 다시 하세요');
        }
        return edits.finish();
    }

    for (const site of sites) {
        const { document, declarator } = site;
        const { text, lines } = document;
        const masked = maskCode(text);
        const qualifier = text.slice(qualifierStart(masked, declarator.nameStart), declarator.nameStart);
        const qualify = (type: string): string => (qualifier ? qualifyNested(type, qualifier, nested) : type);
        if (declarator.params.length !== old.length) {
            edits.report(document, declarator.nameStart, '인자 수가 달라 이 선언은 직접 고쳐야 합니다(매크로 · 가변 인자)');
            continue;
        }
        if (returnChanged) {
            const span = returnTypeSpan(site);
            if (span) edits.replace(document, span[0], span[1], qualify(next.returnType));
            else edits.report(document, declarator.nameStart, '반환 형식 자리를 찾지 못했습니다');
        }
        if (!listChanged) continue;
        const items = joinDefaults(next.params.map(p => renderParameter(
            p.from === undefined ? undefined : declarator.params[p.from], p,
            p.from === undefined ? undefined : old[p.from], !anyBodiless || !site.hasBody)));
        edits.replace(document, declarator.open, declarator.close + 1, renderList(text, declarator.open, declarator.close, items, declarator.params));
        if (!site.hasBody) continue;
        // 본문(과 생성자 초기화 목록)에서 이름이 바뀌거나 사라진 인자
        for (let i = 0; i < declarator.params.length; i++) {
            const param = declarator.params[i];
            const kept = next.params.find(p => p.from === i);
            const renamed = kept && kept.name !== old[i].name && kept.name !== param.name;
            if (!param.name || (kept && !renamed)) continue;
            const references = await session.locations('textDocument/references', document.uri, lines.positionAt(param.nameStart),
                { context: { includeDeclaration: false } });
            for (const reference of references) {
                const start = lines.offsetAt(reference.range.start);
                if (session.host.canonical(reference.uri) !== document.uri || start === param.nameStart) continue;
                if (start > declarator.open && start < declarator.close) continue;
                if (!kept) edits.report(document, start, `지운 인자 '${param.name}' 을 아직 씁니다`);
                else if (identifierAt(masked, start) === param.name) edits.replace(document, start, start + param.name.length, kept.name);
                else edits.report(document, start, `인자 '${param.name}' 의 이름을 매크로 안에서 바꾸지 못했습니다`);
            }
        }
    }

    if (listChanged) {
        for (const usage of usages) {
            const document = await session.document(usage.uri);
            const { text, lines } = document;
            const masked = maskCode(text);
            const start = lines.offsetAt(usage.range.start);
            const token = identifierAt(masked, start);
            // 생성자의 참조는 클래스 이름이나 선언하는 변수 이름을 가리킨다
            if (!isConstructor && token !== simpleName(primary.declarator.name)) {
                edits.report(document, start, '매크로 · 연산자 꼴 참조라 직접 고쳐야 합니다');
                continue;
            }
            // 생성자는 이름이 아무것이나 될 수 있어, 함수 꼴 매크로(`MAKE( 1, 2 )`)의 인자를 호출 인자로 읽지 않게 clangd 에 묻는다
            const symbols = await session.symbolInfos(document.uri, usage.range.start);
            if (symbols.some(s => s.usr?.includes('@macro@'))) {
                edits.report(document, start, '매크로 호출이라 직접 고쳐야 합니다');
                continue;
            }
            let open = skipSpace(masked, start + token.length);
            if (masked[open] === '<') open = skipSpace(masked, findClose(masked, open) + 1);
            const braces = isConstructor && masked[open] === '{';
            const close = masked[open] === '(' || braces ? findClose(masked, open) : -1;
            if (close < 0) {
                edits.report(document, start, '호출이 아닌 참조(함수 포인터 · 델리게이트 · 암시 변환)');
                continue;
            }
            const args = splitTopLevel(masked, open + 1, close);
            if (args.some(([s, e]) => masked.slice(s, e).includes('...'))) {
                edits.report(document, start, '팩 전개가 있는 호출');
                continue;
            }
            const plan = planCall(args.length, oldDefaults, next.params);
            if ('unresolved' in plan) {
                edits.report(document, start, plan.unresolved);
                continue;
            }
            const unchanged = plan.args.length === args.length && plan.args.every((a, i) => a === i);
            if (unchanged) continue;
            args.forEach(([s, e], i) => {
                if (!plan.args.includes(i) && /\w\s*\(|\+\+|--|(?<![=!<>])=(?!=)/.test(masked.slice(s, e))) {
                    edits.report(document, start, `지운 인자 '${text.slice(s, e)}' 에 부수 효과가 있을 수 있습니다(지웠습니다)`);
                }
            });
            if (hasLooseComment(text, open, close, args.map(([s, e]) => ({ start: s, end: e })))) {
                edits.report(document, start, '인자 사이에 주석이 있는 호출');
                continue;
            }
            edits.add(document, {
                start: open,
                end: close + 1,
                build: slice => renderList(text, open, close,
                    plan.args.map(a => (typeof a === 'number' ? slice(args[a][0], args[a][1]) : a)),
                    args.map(([s, e]) => ({ start: s, end: e }))),
            });
        }
    }

    return edits.finish('바뀐 것이 없습니다');
}
