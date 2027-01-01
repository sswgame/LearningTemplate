// 누락 멤버 초기화 추가 · 초기화 목록 정렬.
import { Position } from '../../Common/CppText';
import type { OffsetEdit } from '../Text/Edits';
import {
    Constructor, Initializer, insertEntries, parseConstructor, renderInitializerList, sortEntries, Style, wrapValue,
} from '../Text/InitializerList';
import { normalizeType } from '../Text/Signature';
import { classAt, ClassModel, Member } from '../ClassModel';
import { Document, emptyResult, FeatureResult, Host, Session } from '../Host';

interface Site { document: Document; ctor: Constructor }

/** 클래스의 생성자마다 정의를 찾는다. 위임 · `= default` 는 뺀다. */
async function definitions(session: Session, model: ClassModel, result: FeatureResult): Promise<Site[]> {
    const sites: Site[] = [];
    for (const symbol of model.constructors) {
        let document = model.document;
        let at = document.lines.offsetAt(symbol.selectionRange.start);
        let ctor = parseConstructor(document.text, at);
        const report = (reason: string): void => {
            result.unresolved.push({ uri: document.uri, position: document.lines.positionAt(at), reason });
        };
        if (ctor?.type === 'declaration') {
            const found = await session.locations('textDocument/definition', document.uri, symbol.selectionRange.start);
            const target = found.find(l => session.host.canonical(l.uri) !== document.uri || l.range.start.line !== symbol.selectionRange.start.line);
            if (!target) {
                report('생성자 정의를 찾지 못했습니다');
                continue;
            }
            document = await session.document(target.uri);
            at = document.lines.offsetAt(target.range.start);
            ctor = parseConstructor(document.text, at);
        }
        if (!ctor) report('생성자를 읽지 못했습니다(매크로 · function-try-block)');
        else if (ctor.hasPreprocessor) report('초기화 목록에 전처리 지시문이 있어 건드리지 않았습니다');
        else if (ctor.type === 'definition' && !ctor.entries.some(e => e.name === model.name)) sites.push({ document, ctor });
    }
    return sites;
}

const orderOf = (model: ClassModel): string[] => [...model.bases, ...model.members.map(m => m.name)];

const stem = (name: string): string => name.replace(/^(?:m_|_)|_$/g, '').toLowerCase();
const bareType = (type: string): string => normalizeType(type.replace(/\bconst\b/g, '')).replace(/&+$/, '')
    .replace(/^unsigned$/, 'unsigned int').replace(/\b(short|long) int\b/g, '$1').replace(/^signed( int)?$/, 'int');

/** 이 생성자에서 멤버에 줄 값. null 은 사람이 정해야 하는 것(까닭은 문자열). */
function valueFor(model: ClassModel, ctor: Constructor, member: Member): { value: string } | { reason: string } {
    const params = ctor.declarator.params;
    const required = params.filter(p => p.defaultValue === undefined).length;
    const first = params[0];
    const isSelf = first && required <= 1 && new RegExp(`(?<!\\w)${model.name}(?:<[^&]*>)?\\s*(?:const\\s*)?&`).test(first.type);
    if (isSelf) {
        if (!first.name) return { reason: `복사 · 이동 생성자의 인자에 이름이 없어 '${member.name}' 을 정할 수 없습니다` };
        if (member.typeCategory === 'ConstantArray') return { reason: `배열 '${member.name}' 은 초기화 목록에서 복사할 수 없습니다` };
        const source = `${first.name}.${member.name}`;
        // 비트 필드는 rvalue 참조에 묶이지 않는다
        const moves = first.type.includes('&&') && !member.typeCategory.endsWith('Reference') && !member.isBitField;
        return { value: moves ? `std::move( ${source} )` : source };
    }
    // clangd 의 형식 글은 `unsigned int` 처럼, 선언 글은 `ns::Tag` 처럼 적힌다 — 둘 중 하나와 같으면 맞다
    const memberTypes = [bareType(member.type), bareType(member.writtenType)];
    const match = params.find(p => p.name && stem(p.name) === stem(member.name) && memberTypes.includes(bareType(p.type)));
    if (match) return { value: match.name };
    if (member.typeCategory.endsWith('Reference')) return { reason: `참조 멤버 '${member.name}' 에 묶을 값이 없습니다` };
    return { value: '' };
}

async function run(host: Host, uri: string, position: Position,
    edit: (model: ClassModel, site: Site, result: FeatureResult) => Initializer[] | undefined, style: Style, nothing: string): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return emptyResult('커서 위치에서 클래스를 찾지 못했습니다');
    if (model.constructors.length === 0) return emptyResult(`${model.name} 에 선언한 생성자가 없습니다`);
    const result = emptyResult();
    if (model.hasAnonymousUnion) {
        result.unresolved.push({
            uri: model.document.uri, position: model.symbol.selectionRange.start,
            reason: '익명 union 의 멤버는 하나만 초기화할 수 있어 직접 고르세요',
        });
    }
    for (const site of await definitions(session, model, result)) {
        const entries = edit(model, site, result);
        if (!entries) continue;
        const change: OffsetEdit = renderInitializerList(site.document.text, site.ctor, entries, style);
        const file = result.edits.get(site.document.uri) ?? { text: site.document.text, edits: [] };
        file.edits.push(change);
        result.edits.set(site.document.uri, file);
    }
    if (result.edits.size === 0 && result.unresolved.length === 0) result.message = nothing;
    return result;
}

export function addMissingInitializers(host: Host, uri: string, position: Position, style: Style): Promise<FeatureResult> {
    return run(host, uri, position, (model, { document, ctor }, result) => {
        const added: Initializer[] = [];
        for (const member of model.members) {
            if (member.hasDefault || ctor.entries.some(e => e.name === member.name)) continue;
            const found = valueFor(model, ctor, member);
            if ('reason' in found) {
                result.unresolved.push({ uri: document.uri, position: document.lines.positionAt(ctor.declarator.nameStart), reason: found.reason });
                continue;
            }
            if (found.value.startsWith('std::move')) {
                result.unresolved.push({
                    uri: document.uri, position: document.lines.positionAt(ctor.declarator.nameStart),
                    reason: `'${member.name}' 에 std::move 를 넣었습니다. <utility> 포함을 확인하세요`,
                });
            }
            added.push({ name: member.name, text: wrapValue(member.name, found.value, style), before: [], after: '' });
        }
        return added.length ? insertEntries(ctor.entries, added, orderOf(model)) : undefined;
    }, style, '빠진 멤버 초기화가 없습니다');
}

export function sortInitializers(host: Host, uri: string, position: Position, style: Style): Promise<FeatureResult> {
    return run(host, uri, position, (model, { document, ctor }, result) => {
        const sorted = sortEntries(ctor.entries, orderOf(model));
        if (!sorted) return undefined;
        if ('refused' in sorted) {
            result.unresolved.push({ uri: document.uri, position: document.lines.positionAt(ctor.declarator.nameStart), reason: sorted.refused });
            return undefined;
        }
        return sorted.entries;
    }, style, '초기화 목록이 이미 선언 순서입니다');
}
