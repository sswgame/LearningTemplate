// Inline variable / function / typedef. 모든 사용처를 바꾼 때만 선언을 지운다.
import { findClose, identifierAt, maskCode, Position, skipSpace, splitTopLevel } from '../../Common/CppText';
import { composeEdits, NestedEdit, OffsetEdit } from '../Text/Edits';
import { parseDeclarator, qualifierStart } from '../Text/Signature';
import {
    ancestor, bareTypeName, canonicalTypeOf, capturedName, conditionallyEvaluated, hasSideEffects,insideMacro, isAtomic, isExpression, isFunctionNode, isRead, isScalarType,
    namespaceAt, nodeAt, outerParent, qualified, removal, substituted, Tree, treeOf, typeOf, walk, withLeadingComments, written,
} from '../Ast';
import { Document, emptyResult, FeatureResult, Host, Location, Session } from '../Host';

interface Use { document: Document; tree: Tree; offset: number }

/** 여러 파일의 편집 · 알림을 모은다. */
export class Edits {
    private readonly files = new Map<string, { document: Document; edits: NestedEdit[] }>();
    readonly result: FeatureResult = emptyResult();

    replace(document: Document, start: number, end: number, newText: string): void {
        this.add(document, { start, end, build: () => newText });
    }

    insert(document: Document, edit: OffsetEdit): void {
        this.replace(document, edit.start, edit.end, edit.newText);
    }

    add(document: Document, edit: NestedEdit): void {
        const file = this.files.get(document.uri) ?? { document, edits: [] };
        file.edits.push(edit);
        this.files.set(document.uri, file);
    }

    report(document: Document, offset: number, reason: string): void {
        this.result.unresolved.push({ uri: document.uri, position: document.lines.positionAt(offset), reason });
    }

    finish(): FeatureResult {
        for (const [uri, file] of this.files) {
            this.result.edits.set(uri, { text: file.document.text, edits: composeEdits(file.document.text, file.edits) });
        }
        return this.result;
    }
}

export interface Declared { session: Session; document: Document; offset: number; name: string }

/** 커서의 이름이 선언된 곳(함수는 정의). */
export async function declaredAt(host: Host, uri: string, position: Position): Promise<Declared | undefined> {
    const session = new Session(host);
    const here = await session.document(uri);
    const [found] = await session.locations('textDocument/definition', here.uri, position);
    if (!found) return undefined;
    const document = await session.document(found.uri);
    const offset = document.lines.offsetAt(found.range.start);
    const name = identifierAt(maskCode(document.text), offset);
    return name ? { session, document, offset, name } : undefined;
}

/** 선언 자신을 뺀 참조를 AST 노드와 함께 */
async function usesOf(declared: Declared, edits: Edits): Promise<{ uses: Use[]; complete: boolean }> {
    const { session, document, offset, name } = declared;
    const locations: Location[] = await session.references(document.uri, document.lines.positionAt(offset), false);
    const trees = new Map<string, Tree>();
    const uses: Use[] = [];
    let complete = true;
    for (const location of locations) {
        const where = await session.document(location.uri);
        const at = where.lines.offsetAt(location.range.start);
        if (where.uri === document.uri && at === offset) continue;
        if (identifierAt(maskCode(where.text), at) !== name || await insideMacro(session, where, at)) {
            edits.report(where, at, '매크로 안의 사용이라 직접 고쳐야 합니다');
            complete = false;
            continue;
        }
        let tree = trees.get(where.uri);
        if (!tree) trees.set(where.uri, tree = await treeOf(session, where));
        uses.push({ document: where, tree: nodeAt(tree, at, at + name.length) ?? tree, offset: at });
    }
    return { uses, complete };
}

export async function inlineAt(host: Host, uri: string, position: Position): Promise<FeatureResult> {
    const declared = await declaredAt(host, uri, position);
    if (!declared) return emptyResult('커서의 이름이 선언된 곳을 찾지 못했습니다');
    const { session, document, offset, name } = declared;
    const root = await treeOf(session, document);
    const node = nodeAt(root, offset, offset + name.length,
        t => t.node.role === 'declaration' && (t.node.detail === name || t.nodeType === 'Typedef' || t.nodeType === 'TypeAlias'));
    if (node?.nodeType === 'Var') return inlineVariable(declared, root, node);
    if (node && ['Function', 'CXXMethod'].includes(node.nodeType)) return inlineFunction(declared, node);
    if (node && (node.nodeType === 'Typedef' || node.nodeType === 'TypeAlias')) return inlineAlias(declared, node);
    return emptyResult('지역 · 전역 변수, 함수, 형식 별칭에서만 인라인합니다');
}

// ---------------------------------------------------------------- 변수

async function inlineVariable(declared: Declared, root: Tree, variable: Tree): Promise<FeatureResult> {
    const { document, name } = declared;
    const edits = new Edits();
    const refuse = (reason: string): FeatureResult => emptyResult(`'${name}' 을 인라인하지 않았습니다: ${reason}`);
    const initializer = variable.children.find(isExpression);
    const arcana = variable.node.arcana ?? '';
    const type = typeOf(variable);
    if (!initializer || !/\b(cinit|callinit|listinit)\b/.test(arcana)) return refuse('초기값이 없습니다');
    const head = document.text.slice(variable.start, declared.offset);
    if (/\bstatic\b|\bthread_local\b/.test(head)) return refuse('static 변수입니다');
    if (/&|\[/.test(type)) return refuse('참조 · 배열 변수입니다');
    const source = written(initializer);
    if (hasSideEffects(initializer)) return refuse('초기값에 함수 호출 · 대입처럼 부작용이 있을 수 있는 식이 있습니다');
    if (source.start < 0 || source.nodeType === 'InitList' || source.nodeType === 'CXXConstruct' && source.children.length !== 1) return refuse('초기값을 식 하나로 옮길 수 없습니다');

    const statement = variable.parent?.nodeType === 'Decl' ? variable.parent : undefined;
    if (statement && statement.children.length > 1) return refuse('한 문장에 선언이 여럿입니다');
    if (statement && statement.parent?.nodeType !== 'Compound') return refuse('`if` · `for` 같은 문장 안의 선언입니다');
    const { uses, complete } = await usesOf(declared, edits);
    if (uses.length === 0 && complete) return refuse('사용하는 곳이 없습니다(안전 삭제를 쓰세요)');

    const constant = /^const\b|\bconst$/.test(type) || /\bconstexpr\b/.test(head);
    for (const use of uses) {
        const inLambda = ancestor(use.tree, t => t.nodeType === 'Lambda');
        if (inLambda && (use.document !== document || inLambda.start > declared.offset)) return refuse('람다가 캡처합니다');
        const parent = outerParent(use.tree);
        if (parent?.nodeType === 'UnaryOperator' && parent.node.detail === '&') return refuse('주소를 씁니다');
        if (!constant && !isRead(use.tree)) return refuse('값을 바꾸거나 참조로 넘기는 곳이 있습니다');
        const captured = capturedName(source, ancestor(use.tree, isFunctionNode));
        if (captured) return refuse(`쓰는 곳의 함수에 '${captured}' 이라는 다른 이름이 있어 초기값이 그것을 가리키게 됩니다`);
    }
    const changed = changedOperand(root, variable, source, uses.filter(u => u.document === document));
    if (changed) return refuse(changed);

    let value = document.text.slice(source.start, source.end);
    const target = bareTypeName(canonicalTypeOf(variable));
    const actual = bareTypeName(canonicalTypeOf(source));
    const converted = actual !== target && !/\bauto\b/.test(head);
    if (converted && !isScalarType(target)) return refuse(`초기값의 형식(${actual})이 선언한 형식(${target})과 달라 뜻이 바뀝니다`);
    for (const use of uses) {
        const text = use.document === document ? value : await qualified(declared.session, document, source.start, source.end, namespaceAt(use.document, use.offset));
        edits.replace(use.document, use.offset, use.offset + name.length,
            converted ? `static_cast<${bareTypeName(type)}>( ${text} )` : substituted(source, text, use.tree));
    }
    if (complete) {
        const end = statement ? statement.end : variable.end + (/^\s*;/.exec(document.text.slice(variable.end))?.[0].length ?? 0);
        const cut = removal(document.text, statement?.start ?? variable.start, end);
        edits.replace(document, cut.start, cut.end, '');
    }
    return edits.finish();
}

/** 선언과 사용 사이에 초기값이 읽는 것이 바뀔 수 있으면 그 까닭 */
function changedOperand(root: Tree, variable: Tree, source: Tree, uses: Use[]): string | undefined {
    const scope = ancestor(variable, isFunctionNode) ?? root;
    let last = Math.max(variable.end, ...uses.map(u => u.offset));
    for (const use of uses) {
        const loop = ancestor(use.tree, t => ['For', 'While', 'Do', 'CXXForRange'].includes(t.nodeType) && t.start > variable.end);
        if (loop) last = Math.max(last, loop.end);
    }
    const between = [...walk(scope)].filter(t => t.start >= variable.end && t.start < last);
    const writes = between.some(t => hasSideEffects(t));
    for (const operand of walk(source)) {
        const shared = operand.nodeType === 'Member' || operand.nodeType === 'ArraySubscript' || operand.nodeType === 'UnaryOperator' && operand.node.detail === '*';
        const id = / (?:Var|ParmVar) (0x\w+)/.exec(operand.node.arcana ?? '')?.[1];
        if (shared && writes) return '초기값이 읽는 멤버 · 포인터 대상이 사이에서 바뀔 수 있습니다';
        if (operand.nodeType !== 'DeclRef' || !id || /^const\b/.test(typeOf(operand))) continue;
        const local = [...walk(scope)].some(t => t.node.arcana?.startsWith(`VarDecl ${id}`) || t.node.arcana?.startsWith(`ParmVarDecl ${id}`));
        if (!local && writes) return `'${operand.node.detail}' 이 사이에서 바뀔 수 있습니다`;
        for (const other of walk(scope)) {
            if (other === operand || other.nodeType !== 'DeclRef' || !other.node.arcana?.includes(` ${id} `) || isRead(other)) continue;
            const parent = other.parent;
            const assigned = parent?.nodeType === 'CompoundAssignOperator' || parent?.node.detail === '=' && parent.children[0] === other
                || parent?.node.detail === '++' || parent?.node.detail === '--';
            if (other.start > variable.start) return `'${operand.node.detail}' 을 선언 뒤에서 바꾸거나 참조로 넘깁니다`;
            if (!assigned && writes) return `'${operand.node.detail}' 의 주소 · 참조를 넘겨 둔 곳이 있습니다`;
        }
    }
    return undefined;
}

// ---------------------------------------------------------------- 함수

async function inlineFunction(declared: Declared, fn: Tree): Promise<FeatureResult> {
    const { session, document, name } = declared;
    const edits = new Edits();
    const refuse = (reason: string): FeatureResult => emptyResult(`'${name}' 을 인라인하지 않았습니다: ${reason}`);
    const arcana = fn.node.arcana ?? '';
    if (/ virtual\b|Overrides:/.test(arcana)) return refuse('가상 함수입니다');
    if (fn.parent?.nodeType === 'FunctionTemplate' || ancestor(fn, t => t.nodeType === 'ClassTemplate')) return refuse('템플릿입니다');
    if (name === 'operator' || name === 'main') return refuse('연산자 · main 은 인라인하지 않습니다');
    const body = fn.children.find(c => c.nodeType === 'Compound');
    if (!body) return refuse('정의(본문)를 찾지 못했습니다');
    if (body.children.length !== 1) return refuse('본문이 `return 식;` 이나 식 하나인 함수만 인라인합니다');
    const [statement] = body.children;
    const returns = statement.nodeType === 'Return';
    const result = returns ? statement.children[0] : statement;
    if (!result || !isExpression(result)) return refuse('본문이 식이 아닙니다');
    const expression = written(result);
    if (expression.start < 0) return refuse('본문이 매크로입니다');

    const declarator = parseDeclarator(document.text, declared.offset);
    if (!declarator) return refuse('선언자를 읽지 못했습니다');
    const parameters = fn.children.filter(c => c.nodeType === 'FunctionProto').flatMap(c => c.children.filter(p => p.nodeType === 'ParmVar'));
    if (parameters.length !== declarator.params.length) return refuse('인자를 읽지 못했습니다');
    const names = declarator.params.map(p => p.name);
    const parameterUses = new Map<string, Tree[]>(names.map(n => [n, []]));
    const members: Tree[] = [];
    for (const t of walk(expression)) {
        if (t.nodeType === 'CXXThis' && !/\bimplicit\b/.test(t.node.arcana ?? '')) return refuse('`this` 를 씁니다');
        if (t.nodeType === 'Member' && t.children.some(c => written(c).nodeType === 'CXXThis' && /\bimplicit\b/.test(written(c).node.arcana ?? ''))) members.push(t);
        if (t.nodeType !== 'DeclRef') continue;
        if (t.node.detail === name && /Function|CXXMethod/.test(t.node.arcana ?? '')) return refuse('재귀 함수입니다');
        if (/ ParmVar /.test(t.node.arcana ?? '')) {
            const value = /^(?!.*&)/.test(parameters[names.indexOf(t.node.detail ?? '')] ? typeOf(parameters[names.indexOf(t.node.detail!)]) : '');
            if (value && !isRead(t) && !/const/.test(typeOf(t))) return refuse(`인자 '${t.node.detail}' 을 본문에서 바꿉니다`);
            parameterUses.get(t.node.detail ?? '')?.push(t);
        }
    }
    const returnType = /^(.*?)\(/.exec(typeOf(fn))?.[1].trim() ?? '';
    const converts = returns && bareTypeName(canonicalTypeOf(expression)) !== bareTypeName(returnType) && !returnType.endsWith('&');
    if (converts && !isScalarType(bareTypeName(returnType))) return refuse('본문 식의 형식이 반환 형식과 다릅니다');

    const { uses, complete } = await usesOf(declared, edits);
    if (uses.length === 0 && complete) return refuse('호출하는 곳이 없습니다(안전 삭제를 쓰세요)');
    let replaced = complete;
    const access = await memberAccess(declared, fn, members);
    for (const use of uses) {
        const keep = (reason: string): void => {
            edits.report(use.document, use.offset, reason);
            replaced = false;
        };
        const call = ancestor(use.tree, t => t.nodeType === 'Call' || t.nodeType === 'CXXMemberCall');
        const masked = maskCode(use.document.text);
        const open = skipSpace(masked, use.offset + name.length);
        if (!call || masked[open] !== '(' || written(call.children[0]).end < use.offset) {
            keep('호출이 아닌 참조(함수 포인터 등)');
            continue;
        }
        const close = findClose(masked, open);
        const spans = splitTopLevel(masked, open + 1, close);
        if (spans.length !== names.length) {
            keep('기본 인자를 쓰거나 인자 수가 다른 호출');
            continue;
        }
        if (!returns && call.parent?.nodeType !== 'Compound' && outerParent(call)?.nodeType !== 'Compound') {
            keep('값을 쓰는 자리의 void 호출');
            continue;
        }
        const callee = written(call.children[0]);
        let object = '';
        if (callee.nodeType === 'Member' && callee.start < use.offset) {
            const receiver = callee.children[0];
            if (hasSideEffects(receiver)) {
                keep('부작용이 있을 수 있는 객체 식');
                continue;
            }
            object = use.document.text.slice(callee.start, qualifierStart(masked, use.offset)).replace(/\s+$/, '');
        }
        const inClass = ancestor(call, isFunctionNode);
        if (members.length && !access.public && !(inClass && access.sameClass(inClass, use.document))) {
            keep('본문이 쓰는 멤버가 이 자리에서는 접근되지 않습니다');
            continue;
        }
        const captured = capturedName(expression, inClass);
        if (captured) {
            keep(`호출하는 함수에 '${captured}' 이라는 다른 이름이 있어 본문이 그것을 가리키게 됩니다`);
            continue;
        }
        const args = call.children.slice(1);
        const texts = spans.map(([s, e]) => use.document.text.slice(s, e));
        const effects = args.filter(hasSideEffects).length;
        const bodyEffects = hasSideEffects(expression);
        // 부작용 있는 인자는 호출 전에 끝나던 것이라, 본문이 그것에 바뀔 수 있는 상태를 읽지 않아야 한다
        const bodyShared = [...walk(expression)].some(t => t.nodeType === 'Member'
            || t.nodeType === 'DeclRef' && / Var /.test(t.node.arcana ?? '') && !/^const\b/.test(typeOf(t)));
        const unsafe = names.findIndex((n, i) => {
            const arg = args[i];
            const simple = !hasSideEffects(arg) && (!bodyEffects || written(arg).nodeType.endsWith('Literal') || written(arg).nodeType === 'DeclRef');
            return !simple && !(effects === 1 && !bodyEffects && !bodyShared && parameterUses.get(n)!.length === 1
                && !conditionallyEvaluated(parameterUses.get(n)![0], result));
        });
        if (unsafe >= 0) {
            keep(`인자 '${texts[unsafe]}' 는 여러 번 평가되거나 평가 순서가 바뀔 수 있습니다`);
            continue;
        }
        const changes: { start: number; end: number; newText: string }[] = [];
        let refused = false;
        for (let i = 0; i < names.length; i++) {
            const wanted = bareTypeName(canonicalTypeOf(parameters[i]));
            const given = bareTypeName(canonicalTypeOf(written(args[i])));
            const cast = wanted !== given && !typeOf(parameters[i]).endsWith('&');
            if (cast && !isScalarType(wanted)) refused = true;
            for (const t of parameterUses.get(names[i])!) {
                const newText = cast ? `static_cast<${bareTypeName(typeOf(parameters[i]))}>( ${texts[i]} )` : substituted(args[i], texts[i], t);
                changes.push({ start: t.start, end: t.end, newText });
            }
        }
        if (refused) {
            keep('인자의 형식 변환이 사라지면 뜻이 바뀝니다');
            continue;
        }
        if (object) for (const m of members) changes.push({ start: memberNameAt(document, m), end: memberNameAt(document, m), newText: object });
        const namespace = namespaceAt(use.document, use.offset);
        let text = await qualified(session, document, expression.start, expression.end, namespace, changes);
        if (converts) text = `static_cast<${returnType}>( ${text} )`;
        else if (returns) text = substituted(expression, text, call);
        const start = callee.nodeType === 'Member' && callee.start < use.offset ? callee.start : qualifierStart(masked, use.offset);
        edits.replace(use.document, start, close + 1, text);
        if (use.document !== document) edits.report(use.document, use.offset, '다른 파일에 펼쳤습니다. 본문이 쓰는 선언의 #include 를 확인하세요');
    }
    if (replaced) await removeFunction(declared, edits);
    return edits.finish();
}

const memberNameAt = (document: Document, member: Tree): number => {
    const masked = maskCode(document.text);
    const written = masked.slice(member.start, member.end);
    return member.start + written.lastIndexOf(member.node.detail ?? written);
};

/** 본문이 쓰는 멤버가 모두 public 인가, 그리고 호출 함수가 같은 클래스의 멤버인가 */
async function memberAccess(declared: Declared, fn: Tree, members: Tree[]): Promise<{ public: boolean; sameClass: (caller: Tree, at: Document) => boolean }> {
    const { session, document } = declared;
    const info = await session.symbolInfo(document.uri, document.lines.positionAt(declared.offset));
    const container = info?.containerName ?? '';
    let allPublic = true;
    for (const member of members) {
        const [found] = await session.locations('textDocument/declaration', document.uri, document.lines.positionAt(memberNameAt(document, member)));
        if (!found) return { public: false, sameClass: () => false };
        const owner = await session.document(found.uri);
        const at = owner.lines.offsetAt(found.range.start);
        const record = nodeAt(await treeOf(session, owner), at, at, t => t.nodeType === 'CXXRecord');
        if (!record) return { public: false, sameClass: () => false };
        const masked = maskCode(owner.text).slice(record.start, at);
        const labels = [...masked.matchAll(/\b(public|protected|private)\s*:(?!:)/g)];
        const level = labels[labels.length - 1]?.[1] ?? (/^\s*class\b/.test(masked) ? 'private' : 'public');
        allPublic &&= level === 'public';
    }
    return {
        public: allPublic,
        sameClass: (caller, at) => {
            const written = maskCode(at.text).slice(caller.start, caller.end);
            const owner = ancestor(caller, t => t.nodeType === 'CXXRecord')?.node.detail;
            const simple = container.replace(/::$/, '').split('::').pop();
            return !!simple && (owner === simple || new RegExp(`\\b${simple}\\s*::\\s*~?\\w+\\s*\\(`).test(written));
        },
    };
}

/** 정의와 선언을 모두 지운다. */
async function removeFunction(declared: Declared, edits: Edits): Promise<void> {
    const { session, document, offset } = declared;
    const sites = [{ uri: document.uri, range: { start: document.lines.positionAt(offset), end: document.lines.positionAt(offset) } },
        ...await session.locations('textDocument/declaration', document.uri, document.lines.positionAt(offset))];
    const done = new Set<string>();
    for (const site of sites) {
        const where = await session.document(site.uri);
        const at = where.lines.offsetAt(site.range.start);
        const fn = nodeAt(await treeOf(session, where), at, at, isFunctionNode);
        if (!fn || done.has(`${where.uri}:${fn.start}`)) continue;
        done.add(`${where.uri}:${fn.start}`);
        const end = fn.end + (/^\s*;/.exec(where.text.slice(fn.end))?.[0].length ?? 0);
        const cut = removal(where.text, withLeadingComments(where.text, fn.start), end);
        edits.replace(where, cut.start, cut.end, '');
    }
}

// ---------------------------------------------------------------- 형식 별칭

async function inlineAlias(declared: Declared, alias: Tree): Promise<FeatureResult> {
    const { session, document, name } = declared;
    const edits = new Edits();
    const refuse = (reason: string): FeatureResult => emptyResult(`'${name}' 을 인라인하지 않았습니다: ${reason}`);
    if (alias.parent?.nodeType === 'TypeAliasTemplate') return refuse('템플릿 별칭입니다');
    const code = maskCode(document.text);
    const afterName = declared.offset + name.length;
    let from: number;
    let to: number;
    if (alias.nodeType === 'TypeAlias') {
        const equals = code.indexOf('=', afterName);
        from = skipSpace(code, equals + 1);
        to = alias.end;
    } else {
        from = skipSpace(code, alias.start + 'typedef'.length);
        to = declared.offset;
        if (!/^\s*;?/.test(code.slice(afterName, alias.end)) || /\S/.test(code.slice(afterName, alias.end))) return refuse('함수 · 배열 형식이거나 이름이 여럿인 typedef 입니다');
    }
    while (/\s/.test(code[to - 1])) to--;
    const type = code.slice(from, to);
    if (/[([]/.test(type.replace(/<.*>/s, ''))) return refuse('함수 · 배열 형식입니다');
    const indirect = /[*&]$/.test(type);
    const compound = /[*&]$|\s/.test(type.replace(/<.*>/s, ''));

    const { uses, complete } = await usesOf(declared, edits);
    if (uses.length === 0 && complete) return refuse('사용하는 곳이 없습니다(안전 삭제를 쓰세요)');
    let replaced = complete;
    for (const use of uses) {
        const masked = maskCode(use.document.text);
        const start = qualifierStart(masked, use.offset);
        const after = skipSpace(masked, use.offset + name.length);
        const before = masked.slice(Math.max(0, start - 40), start);
        let reason: string | undefined;
        if (indirect && (/\b(const|volatile)\s+$/.test(before) || /^(const|volatile)\b/.test(masked.slice(after)))) {
            reason = 'const 를 붙인 포인터 · 참조 별칭은 펼치면 뜻이 바뀝니다';
        } else if (indirect && /^[*&\s]*[A-Za-z_]\w*[^;(){}<>]*,\s*[A-Za-z_*&]/.test(masked.slice(after, masked.indexOf(';', after) + 1))
            && !/[(<]\s*$/.test(before)) {
            reason = '한 문장에 여러 변수를 선언하면 뒤 변수의 형식이 바뀝니다';
        } else if (compound && (masked[after] === '(' || masked[after] === '{')) {
            reason = '함수 꼴 변환에는 여러 낱말 형식을 쓸 수 없습니다';
        }
        if (reason) {
            edits.report(use.document, use.offset, reason);
            replaced = false;
            continue;
        }
        const text = use.document === document && use.offset < alias.start ? type
            : await qualified(session, document, from, to, namespaceAt(use.document, use.offset));
        edits.replace(use.document, start, use.offset + name.length, text);
    }
    if (replaced) {
        const end = alias.end + (/^\s*;/.exec(document.text.slice(alias.end))?.[0].length ?? 0);
        const cut = removal(document.text, withLeadingComments(document.text, alias.start), end);
        edits.replace(document, cut.start, cut.end, '');
    }
    return edits.finish();
}
