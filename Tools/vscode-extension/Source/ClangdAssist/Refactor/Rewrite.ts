// 식 · 문장 다시 쓰기: ?: ↔ if, 중첩 if 합치기, 조건 부정, De Morgan, 선언 나누기 · 합치기.
import { eolOf, findClose, maskCode, Position } from '../../Common/CppText';
import { bareTypeName, canonicalTypeOf, hasSideEffects, isAtomic, isExpression, isScalarType, nodeAt, outerParent, Tree, treeOf, typeOf, walk, written } from '../Ast';
import { Edits } from './Inline';
import { Document, emptyResult, FeatureResult, Host, Session } from '../Host';

export type Rewrite = 'toIf' | 'toConditional' | 'mergeIf' | 'invertIf' | 'deMorgan' | 'splitDeclaration' | 'joinDeclaration';

interface Context { document: Document; root: Tree; offset: number; indentUnit: string; eol: string; edits: Edits; gap: string; pad: string }

/** 새로 쓰는 괄호는 파일의 첫 `if` 표기를 따른다(`gap` 은 `if` 와 `(` 사이, `pad` 는 괄호 안). `if` 가 없는 파일은 `if ( x )`. */
const group = (context: Context, inner: string): string => `(${context.pad}${inner}${context.pad})`;
const ifHead = (context: Context, condition: string): string => `if${context.gap}${group(context, condition)}`;

const textOf = (context: Context, tree: Tree): string => context.document.text.slice(tree.start, tree.end);

const isLogical = (tree: Tree): boolean => tree.nodeType === 'BinaryOperator' && (tree.node.detail === '&&' || tree.node.detail === '||');

/** 괄호를 벗긴 식 */
function core(tree: Tree): Tree {
    let t = written(tree);
    while (t.nodeType === 'Paren' && t.children.length === 1) t = written(t.children[0]);
    return t;
}

const OPPOSITE: Record<string, string> = { '==': '!=', '!=': '==', '<': '>=', '>=': '<', '>': '<=', '<=': '>' };

/** 조건의 부정. 순서 비교는 부동소수(NaN)와 재정의 연산자에서 뒤집을 수 없어 `!( )` 로 감싼다. */
function negate(context: Context, tree: Tree): string {
    const t = core(tree);
    const detail = t.node.detail ?? '';
    if (t.nodeType === 'UnaryOperator' && detail === '!') return textOf(context, core(t.children[0]));
    if (t.nodeType === 'BinaryOperator' && OPPOSITE[detail]) {
        const [left, right] = t.children;
        const ordered = detail !== '==' && detail !== '!=';
        const floating = [left, right].some(c => /float|double/.test(canonicalTypeOf(c)));
        if (!ordered || !floating) {
            const between = context.document.text.slice(left.end, right.start).replace(detail, OPPOSITE[detail]);
            return textOf(context, left) + between + textOf(context, right);
        }
    }
    if (isLogical(t)) return joinLogical(context, t, detail === '&&' ? '||' : '&&', c => negate(context, c));
    return isAtomic(t) ? `!${textOf(context, t)}` : `!${group(context, textOf(context, t))}`;
}

/** 두 피연산자를 part 로 바꿔 operator 로 잇는다. `&&` 안의 `||` 는 괄호로 감싼다. */
function joinLogical(context: Context, t: Tree, operator: string, part: (child: Tree) => string): string {
    return t.children.map(child => {
        const out = part(child);
        const loose = operator === '&&' && /\|\|/.test(out.replace(/\([^()]*\)/g, '')) || /[=?](?![=])/.test(out.replace(/[=!<>]=|\([^()]*\)/g, ''));
        return loose ? group(context, out) : out;
    }).join(` ${operator} `);
}

const statementsOf = (tree: Tree): Tree[] => (tree.nodeType === 'Compound' ? tree.children : [tree]);

function ifParts(tree: Tree): { condition: Tree; then: Tree; other: Tree | undefined; plain: boolean } {
    const hasElse = /\bhas_else\b/.test(tree.node.arcana ?? '');
    const plain = !/\b(has_init|has_var|constexpr)\b/.test(tree.node.arcana ?? '');
    const children = tree.children;
    const n = children.length - (hasElse ? 3 : 2);
    return { condition: children[n], then: children[n + 1], other: hasElse ? children[n + 2] : undefined, plain };
}

/** 문장 끝(`;` 까지) */
const statementEnd = (context: Context, tree: Tree): number => tree.end + (/^\s*;/.exec(context.document.text.slice(tree.end))?.[0].length ?? 0);

function block(context: Context, indent: string, body: string): string {
    return `${indent}{${context.eol}${indent}${context.indentUnit}${body}${context.eol}${indent}}`;
}

function toIf(context: Context): string | undefined {
    const conditional = nodeAt(context.root, context.offset, context.offset, t => t.nodeType === 'ConditionalOperator');
    if (!conditional) return '`?:` 식에 커서를 두세요';
    let statement: Tree = conditional;
    while (outerParent(statement) && !['Compound', 'If', 'For', 'While'].includes(statement.parent!.nodeType)) statement = statement.parent!;
    if (statement.parent?.nodeType !== 'Compound') return '중괄호 블록 바로 아래의 문장에서만 바꿉니다';
    const [condition, a, b] = conditional.children;
    let target: string;
    let declaration = '';
    const top = written(statement);
    if (top.nodeType === 'Return' && written(top.children[0]) === conditional) target = 'return ';
    else if (top.nodeType === 'BinaryOperator' && top.node.detail === '=' && written(top.children[1]) === conditional) {
        target = `${textOf(context, top.children[0])} = `;
    } else if (top.nodeType === 'Decl' && top.children.length === 1) {
        const variable = top.children[0];
        const type = typeOf(variable);
        const source = variable.children.find(isExpression);
        const head = context.document.text.slice(variable.start, conditional.start);
        if (!source || written(source) !== conditional) return '선언의 초기값 전체가 `?:` 일 때만 바꿉니다';
        if (/^const\b|\bconst$|&/.test(type) || /\b(auto|constexpr|static)\b/.test(head) || !isScalarType(bareTypeName(canonicalTypeOf(variable)))) {
            return 'const · 참조 · auto · 클래스 형식 변수는 선언과 대입으로 나눌 수 없습니다';
        }
        declaration = `${head.replace(/\s*=\s*$/, '')};`;
        target = `${variable.node.detail} = `;
    } else return '`return` · 대입 · 선언 문장 전체가 `?:` 일 때만 바꿉니다';
    const indent = context.document.lines.indentAt(statement.start);
    const lines = [
        ifHead(context, textOf(context, core(condition))), block(context, indent, `${target}${textOf(context, a)};`),
        `${indent}else`, block(context, indent, `${target}${textOf(context, b)};`),
    ].join(context.eol);
    const prefix = declaration ? `${declaration}${context.eol}${indent}` : '';
    context.edits.replace(context.document, statement.start, statementEnd(context, statement), prefix + lines);
    return undefined;
}

const ifAt = (context: Context): Tree | undefined => nodeAt(context.root, context.offset, context.offset, t => t.nodeType === 'If');

function toConditional(context: Context): string | undefined {
    const statement = ifAt(context);
    if (!statement) return '`if` 에 커서를 두세요';
    const { condition, then, other, plain } = ifParts(statement);
    if (!other || !plain) return 'else 가 있고 초기화 문장이 없는 if 만 바꿉니다';
    const [first, second] = [statementsOf(then), statementsOf(other)];
    if (first.length !== 1 || second.length !== 1) return '가지마다 문장 하나일 때만 바꿉니다';
    const [a, b] = [first[0], second[0]];
    let head: string;
    let values: Tree[];
    if (a.nodeType === 'Return' && b.nodeType === 'Return' && a.children.length && b.children.length) {
        head = 'return ';
        values = [a.children[0], b.children[0]];
    } else if (a.node.detail === '=' && b.node.detail === '=' && a.nodeType === 'BinaryOperator' && b.nodeType === 'BinaryOperator'
        && textOf(context, a.children[0]) === textOf(context, b.children[0]) && !hasSideEffects(a.children[0])) {
        head = `${textOf(context, a.children[0])} = `;
        values = [a.children[1], b.children[1]];
    } else return '두 가지가 모두 `return 값;` 이거나 같은 대상의 대입일 때만 바꿉니다';
    const [x, y] = values.map(v => written(v));
    if (bareTypeName(canonicalTypeOf(x)) !== bareTypeName(canonicalTypeOf(y))) return '두 값의 형식이 달라 `?:` 의 형식 변환이 생깁니다';
    if (/\/[/*]/.test(textOf(context, statement))) return '주석이 있어 바꾸지 않았습니다';
    const test = core(condition);
    const conditionText = isAtomic(test) || isLogical(test) || test.nodeType === 'BinaryOperator' && OPPOSITE[test.node.detail ?? '']
        ? textOf(context, test) : group(context, textOf(context, test));
    context.edits.replace(context.document, statement.start, statementEnd(context, statement.children[statement.children.length - 1]),
        `${head}${conditionText} ? ${textOf(context, x)} : ${textOf(context, y)};`);
    return undefined;
}

function mergeIf(context: Context): string | undefined {
    const at = ifAt(context);
    if (!at) return '`if` 에 커서를 두세요';
    const outerIf = at.parent?.nodeType === 'If' ? at.parent : at.parent?.parent?.nodeType === 'If' && at.parent.nodeType === 'Compound' ? at.parent.parent : at;
    const inner = statementsOf(ifParts(outerIf).then);
    const outer = ifParts(outerIf);
    if (inner.length !== 1 || inner[0].nodeType !== 'If') return '안에 `if` 하나만 있을 때 합칩니다';
    const nested = ifParts(inner[0]);
    if (outer.other || nested.other) return 'else 가 있으면 합치지 않습니다';
    if (!outer.plain || !nested.plain) return '초기화 문장 · 조건 변수 · if constexpr 은 합치지 않습니다';
    const masked = maskCode(context.document.text);
    const open = masked.indexOf('(', outerIf.start);
    const close = findClose(masked, open);
    const between = context.document.text.slice(close + 1, nested.condition.start) + context.document.text.slice(inner[0].end, outerIf.end);
    if (/\/[/*]/.test(between)) return '사이에 주석이 있어 합치지 않았습니다';
    const joined = joinLogical(context, { ...outerIf, children: [outer.condition, nested.condition] }, '&&', c => textOf(context, core(c)));
    const innerOpen = masked.indexOf('(', inner[0].start);
    const body = context.document.text.slice(findClose(masked, innerOpen) + 1, statementEnd(context, nested.then));
    const outerIndent = context.document.lines.indentAt(outerIf.start);
    const innerIndent = context.document.lines.indentAt(inner[0].start);
    const dedented = innerIndent.length > outerIndent.length
        ? body.split('\n').map(l => (l.startsWith(innerIndent) ? outerIndent + l.slice(innerIndent.length) : l)).join('\n') : body;
    context.edits.replace(context.document, outerIf.start, statementEnd(context, outerIf), `${ifHead(context, joined)}${dedented}`);
    return undefined;
}

function invertIf(context: Context): string | undefined {
    const statement = ifAt(context);
    if (!statement) return '`if` 에 커서를 두세요';
    const { condition, then, other, plain } = ifParts(statement);
    if (!other || !plain) return 'else 가 있고 초기화 문장이 없는 if 만 뒤집습니다';
    const thenText = context.document.text.slice(then.start, statementEnd(context, then));
    const otherText = context.document.text.slice(other.start, statementEnd(context, other));
    const nestedElse = other.nodeType === 'If';
    const indent = context.document.lines.indentAt(statement.start);
    context.edits.replace(context.document, condition.start, condition.end, negate(context, condition));
    context.edits.replace(context.document, then.start, statementEnd(context, then), nestedElse ? block(context, indent, otherText) : otherText);
    context.edits.replace(context.document, other.start, statementEnd(context, other), thenText);
    return undefined;
}

function deMorgan(context: Context): string | undefined {
    const logical = nodeAt(context.root, context.offset, context.offset, isLogical);
    if (!logical) return '`&&` · `||` 식에 커서를 두세요';
    const operator = logical.node.detail === '&&' ? '||' : '&&';
    let outer: Tree = logical;
    while (outer.parent && (outer.parent.nodeType === 'Paren' || outer.parent.nodeType === 'ImplicitCast')) outer = outer.parent;
    const not = outer.parent?.nodeType === 'UnaryOperator' && outer.parent.node.detail === '!' ? outer.parent : undefined;
    const inner = joinLogical(context, logical, operator, c => negate(context, c));
    if (not) {
        const parent = outerParent(not);
        const wrap = operator === '||' && parent && isLogical(parent) && parent.node.detail === '&&';
        context.edits.replace(context.document, not.start, not.end, wrap ? group(context, inner) : inner);
    } else context.edits.replace(context.document, logical.start, logical.end, `!${group(context, inner)}`);
    return undefined;
}

function splitDeclaration(context: Context): string | undefined {
    const variable = nodeAt(context.root, context.offset, context.offset, t => t.nodeType === 'Var');
    const statement = variable?.parent;
    const source = variable?.children.find(isExpression);
    if (!variable || !source || statement?.nodeType !== 'Decl' || statement.children.length > 1 || statement.parent?.nodeType !== 'Compound') {
        return '블록 안에 초기값과 함께 선언 하나로 적은 지역 변수에 커서를 두세요';
    }
    const type = typeOf(variable);
    const value = written(source);
    const head = context.document.text.slice(variable.start, value.start);
    if (/^const\b|\bconst$|&|\[/.test(type) || /\b(auto|constexpr|static)\b/.test(head)) return 'const · 참조 · 배열 · auto · static 변수는 나눌 수 없습니다';
    if (!isScalarType(bareTypeName(canonicalTypeOf(variable))) || !/=\s*$/.test(head)) return '산술 · 포인터 형식의 `= 값` 선언만 나눕니다';
    const indent = context.document.lines.indentAt(statement.start);
    context.edits.replace(context.document, statement.start, statement.end,
        `${head.replace(/\s*=\s*$/, '')};${context.eol}${indent}${variable.node.detail} = ${textOf(context, value)};`);
    return undefined;
}

function joinDeclaration(context: Context): string | undefined {
    const statement = nodeAt(context.root, context.offset, context.offset, t => t.nodeType === 'Decl');
    if (!statement || statement.children.length !== 1 || statement.parent?.nodeType !== 'Compound') return '초기값 없는 지역 변수 선언에 커서를 두세요';
    const variable = statement.children[0];
    const siblings = statement.parent.children;
    const next = siblings[siblings.indexOf(statement) + 1];
    const assignment = next && written(next);
    if (variable.nodeType !== 'Var' || variable.children.some(isExpression)) return '초기값 없는 지역 변수 선언에 커서를 두세요';
    if (assignment?.nodeType !== 'BinaryOperator' || assignment.node.detail !== '=' || textOf(context, assignment.children[0]) !== variable.node.detail) {
        return '바로 다음 문장이 그 변수의 대입일 때만 합칩니다';
    }
    const value = assignment.children[1];
    if ([...walk(value)].some(t => t.nodeType === 'DeclRef' && t.node.detail === variable.node.detail)) return '대입하는 식이 그 변수를 읽습니다';
    if (/\/[/*]/.test(context.document.text.slice(statement.end, next.start))) return '사이에 주석이 있어 합치지 않았습니다';
    const declaration = textOf(context, variable);
    context.edits.replace(context.document, statement.start, statementEnd(context, next), `${declaration} = ${textOf(context, written(value))};`);
    return undefined;
}

const REWRITES: Record<Rewrite, (context: Context) => string | undefined> =
    { toIf, toConditional, mergeIf, invertIf, deMorgan, splitDeclaration, joinDeclaration };

export async function rewrite(host: Host, uri: string, position: Position, rewriteType: Rewrite, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const document = await session.document(uri);
    const style = /\bif\b([ \t]*)\(([ \t]*)/.exec(maskCode(document.text));
    const context: Context = {
        gap: style?.[1] ?? ' ', pad: style?.[2] ?? ' ',
        document, root: await treeOf(session, document), offset: document.lines.offsetAt(position),
        indentUnit, eol: eolOf(document.text), edits: new Edits(),
    };
    const refused = REWRITES[rewriteType](context);
    return refused ? emptyResult(refused) : context.edits.finish();
}
