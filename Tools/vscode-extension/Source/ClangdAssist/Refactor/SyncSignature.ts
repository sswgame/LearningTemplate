// 손으로 한쪽만 고친 선언 · 정의를 커서 쪽 시그니처로 맞춘다.
import { identifierAt, maskCode, Position } from '../../Common/CppText';
import { nestedTypeNames } from '../ClassModel';
import {
    contains, Document, DocumentSymbol, Edits, emptyResult, FeatureResult, functionAt, FunctionSite, functionSite, Host, isClassType, isFunctionType, returnTypeSpan, Session, symbolPath,
} from '../Host';
import { joinDefaults, normalizeType, qualifierStart, qualifyNested, renderList } from '../Text/Signature';

interface Site extends FunctionSite { qualifiedName: string }

async function siteOf(session: Session, document: Document, symbol: DocumentSymbol): Promise<Site | undefined> {
    const site = functionSite(document, symbol);
    if (!site) return undefined;
    const info = await session.symbolInfo(document.uri, symbol.selectionRange.start);
    return { ...site, qualifiedName: `${info?.containerName ?? ''}${site.declarator.name}` };
}

function* functions(symbols: DocumentSymbol[]): Generator<DocumentSymbol> {
    for (const symbol of symbols) {
        if (isFunctionType(symbol.kind)) yield symbol;
        else yield* functions(symbol.children ?? []);
    }
}

/** 짝이 끊긴(선언 · 정의를 서로 찾지 못하는) 함수인가 */
async function unlinked(session: Session, site: Site): Promise<boolean> {
    const { document, symbol } = site;
    for (const method of ['textDocument/declaration', 'textDocument/definition']) {
        for (const found of await session.locations(method, document.uri, symbol.selectionRange.start)) {
            if (session.host.canonical(found.uri) !== document.uri || found.range.start.line !== symbol.selectionRange.start.line) return false;
        }
    }
    return true;
}

export async function syncSignature(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const symbol = functionAt(document.symbols, position);
    const source = symbol && await siteOf(session, document, symbol);
    if (!source) return emptyResult('함수 선언 · 정의에 커서를 두세요');

    let target: Site | undefined;
    for (const method of ['textDocument/declaration', 'textDocument/definition']) {
        for (const found of await session.locations(method, document.uri, source.symbol.selectionRange.start)) {
            const other = await session.document(found.uri);
            if (other === document && found.range.start.line === source.symbol.selectionRange.start.line) continue;
            const match = functionAt(other.symbols, found.range.start, 'selectionRange');
            if (match) target ??= await siteOf(session, other, match);
        }
    }
    if (!target) {
        const paired = await session.pairedFile(document.uri);
        const documents = paired ? [document, await session.document(paired)] : [document];
        const candidates: Site[] = [];
        for (const other of documents) {
            for (const candidate of functions(other.symbols)) {
                if (other === document && candidate.selectionRange.start.line === source.symbol.selectionRange.start.line) continue;
                if (candidate.name.split('::').pop() !== source.declarator.name.split('::').pop()) continue;
                const site = await siteOf(session, other, candidate);
                if (site && site.qualifiedName === source.qualifiedName && site.hasBody !== source.hasBody && await unlinked(session, site)) {
                    candidates.push(site);
                }
            }
        }
        if (candidates.length !== 1) {
            return emptyResult(candidates.length ? '맞출 상대가 여럿(오버로드)이라 고를 수 없습니다' : '맞출 선언 · 정의를 찾지 못했습니다');
        }
        [target] = candidates;
    }

    const edits = new Edits();
    const { text } = target.document;
    const masked = maskCode(text);
    const classSymbol = symbolPath(document.symbols, s => isClassType(s.kind) && contains(s.range, source.symbol.selectionRange.start))?.pop();
    const nested = nestedTypeNames(classSymbol);
    const qualifier = text.slice(qualifierStart(masked, target.declarator.nameStart), target.declarator.nameStart);
    const sourceQualifier = document.text.slice(qualifierStart(maskCode(document.text), source.declarator.nameStart), source.declarator.nameStart);
    const spell = (type: string): string => (qualifier && !sourceQualifier ? qualifyNested(type, qualifier, nested) : type);

    const from = returnTypeSpan(source);
    const to = returnTypeSpan(target);
    if (from && to) {
        const wanted = document.text.slice(...from);
        const bare = (type: string): string => normalizeType(type.replace(/\b\w+::/g, ''));
        if (bare(wanted) !== bare(text.slice(...to))) edits.replace(target.document, to[0], to[1], spell(wanted));
    }

    const old = target.declarator.params;
    const next = source.declarator.params;
    const same = old.length === next.length
        && old.every((p, i) => p.name === next[i].name && normalizeType(p.type.replace(/\b\w+::/g, '')) === normalizeType(next[i].type.replace(/\b\w+::/g, '')));
    if (!same) {
        const items = joinDefaults(next.map((p, i) => ({
            declarator: spell(p.declarator),
            // 기본값은 선언에만 둔다
            defaultValue: target!.hasBody && !source.hasBody ? undefined : (old.find(o => o.name && o.name === p.name) ?? (old.length === next.length ? old[i] : undefined))?.defaultValue,
        })));
        edits.replace(target.document, target.declarator.open, target.declarator.close + 1,
            renderList(text, target.declarator.open, target.declarator.close, items, old));
        if (target.hasBody) {
            for (let i = 0; i < old.length; i++) {
                const renamed = next[i]?.name;
                if (!old[i].name || renamed === old[i].name) continue;
                const references = await session.references(target.document.uri, target.document.lines.positionAt(old[i].nameStart), false);
                for (const reference of references) {
                    const at = target.document.lines.offsetAt(reference.range.start);
                    if (at > target.declarator.open && at < target.declarator.close) continue;
                    if (renamed && identifierAt(masked, at) === old[i].name) edits.replace(target.document, at, at + old[i].name.length, renamed);
                    else edits.report(target.document, at, `없어진 인자 '${old[i].name}' 을 아직 씁니다`);
                }
            }
        }
    }

    const wanted = document.text.slice(...source.qualifiers).trim();
    if (normalizeType(wanted) !== normalizeType(text.slice(...target.qualifiers))) {
        edits.replace(target.document, target.qualifiers[0], target.qualifiers[1], wanted ? ` ${wanted}` : '');
    }
    return edits.finish('선언과 정의가 이미 같습니다');
}
