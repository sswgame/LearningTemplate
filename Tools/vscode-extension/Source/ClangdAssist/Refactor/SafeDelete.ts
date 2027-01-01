// Safe delete: 선언 · 정의 밖에서 쓰는 곳이 없을 때만 지운다.
import { Position } from '../../Common/CppText';
import { ancestor, hasSideEffects, isExpression, nodeAt, removal, Tree, treeOf, withLeadingComments } from '../Ast';
import { declaredAt, Edits } from './Inline';
import { Document, emptyResult, FeatureResult, Host } from '../Host';

export async function safeDelete(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const declared = await declaredAt(host, uri, position);
    if (!declared) return emptyResult('커서의 이름이 선언된 곳을 찾지 못했습니다');
    const { session, document, offset, name } = declared;
    const at = document.lines.positionAt(offset);
    const edits = new Edits();

    const sites: { document: Document; node: Tree }[] = [];
    const places = [{ uri: document.uri, range: { start: at, end: at } },
        ...await session.locations('textDocument/declaration', document.uri, at),
        ...await session.locations('textDocument/definition', document.uri, at)];
    for (const place of places) {
        const where = await session.document(place.uri);
        const start = where.lines.offsetAt(place.range.start);
        let node = nodeAt(await treeOf(session, where), start, start + name.length,
            t => t.node.role === 'declaration' && (t.node.detail === name || t.node.detail === '~' + name));
        if (!node) return emptyResult(`'${name}' 의 선언을 읽지 못했습니다(지역 인자 · 매크로)`);
        if (node.nodeType === 'ParmVar') return emptyResult('인자는 시그니처 변경으로 지우세요');
        if ((node.nodeType === 'Var' || node.nodeType === 'Field') && node.children.some(c => isExpression(c) && hasSideEffects(c))) {
            return emptyResult(`'${name}' 의 초기값은 실행되면 효과가 있을 수 있어(잠금 · 호출) 지우지 않았습니다`);
        }
        if (node.parent && /Template$/.test(node.parent.nodeType)) node = node.parent;
        if (node.parent?.nodeType === 'Decl') {
            if (node.parent.children.length > 1) return emptyResult('한 문장에 선언이 여럿입니다. 나눈 뒤에 지우세요');
            node = node.parent;
        }
        if (!sites.some(s => s.document === where && s.node.start === node!.start)) sites.push({ document: where, node });
    }

    const own = (where: Document, start: number): boolean => sites.some(s => s.document === where && start >= s.node.start && start < s.node.end);
    const usages = [...await session.references(document.uri, at, true), ...await session.locations('textDocument/implementation', document.uri, at)];
    let used = 0;
    for (const usage of usages) {
        const where = await session.document(usage.uri);
        const start = where.lines.offsetAt(usage.range.start);
        if (own(where, start)) continue;
        edits.report(where, start, `'${name}' 을 쓰거나 재정의하는 곳입니다`);
        used++;
    }
    if (used) {
        edits.result.message = `'${name}' 을 지우지 않았습니다: 쓰는 곳 ${used}`;
        return edits.finish();
    }
    for (const site of sites) {
        const { text } = site.document;
        const end = site.node.end + (/^\s*;/.exec(text.slice(site.node.end))?.[0].length ?? 0);
        const cut = removal(text, withLeadingComments(text, site.node.start), end);
        edits.replace(site.document, cut.start, cut.end, '');
        if (/Overrides:/.test(site.node.node.arcana ?? '') && ancestor(site.node, t => t.nodeType === 'CXXRecord')) {
            edits.report(site.document, cut.start, '재정의를 지웠습니다. 이제 기반 클래스의 구현이 불립니다');
        }
    }
    return edits.finish();
}
