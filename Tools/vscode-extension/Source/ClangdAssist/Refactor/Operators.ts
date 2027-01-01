// 비교 · 스트림 · 해시 · swap 생성(C++17).
import { eolOf, maskCode, Position } from '../../Common/CppText';
import { templateHeads } from '../Text/Signature';
import { includeEdits } from '../Ast';
import { classAt, Member } from '../ClassModel';
import { publicEdit } from './Generate';
import { Edits } from './Inline';
import { emptyResult, FeatureResult, Host, Session } from '../Host';

export type OperatorType = 'equality' | 'relational' | 'stream' | 'hash' | 'swap';

const isArray = (member: Member): boolean => member.typeCategory === 'ConstantArray';

export async function generateOperators(host: Host, uri: string, position: Position, operatorType: OperatorType, indentUnit: string): Promise<FeatureResult> {
    const session = new Session(host);
    const model = await classAt(session, uri, position);
    if (!model) return emptyResult('커서 위치에서 클래스를 찾지 못했습니다');
    const { document, members, name } = model;
    if (model.hasAnonymousUnion) return emptyResult('익명 union 은 어느 멤버가 살아 있는지 알 수 없어 만들지 않습니다');
    const masked = maskCode(document.text);
    const classStart = document.lines.offsetAt(model.symbol.range.start);
    if (templateHeads(masked, document.lines.offsetAt(model.symbol.selectionRange.start)).length) return emptyResult('템플릿 클래스는 만들지 않습니다');
    const edits = new Edits();
    const eol = eolOf(document.text);
    const report = (reason: string): void => edits.report(document, document.lines.offsetAt(model.symbol.selectionRange.start), reason);
    const skipped = members.filter(m => isArray(m) && (operatorType === 'relational' || operatorType === 'stream'));
    if (operatorType === 'relational' && skipped.length) return emptyResult(`배열 멤버(${skipped[0].name})의 순서 비교는 직접 정하세요`);
    if (operatorType === 'swap' && members.some(m => /^const\b|\bconst$/.test(m.type) || m.typeCategory.endsWith('Reference'))) {
        return emptyResult('const · 참조 멤버는 바꿀 수 없습니다');
    }
    const info = await session.symbolInfo(document.uri, model.symbol.selectionRange.start);
    const full = `${info?.containerName ?? ''}${name}`;
    const includes: string[] = [];
    const one = indentUnit;
    const functionText = (head: string, lines: string[]): string[] => [head, '{', ...lines.map(l => one + l), '}'];
    let inClass: string[] = [];

    if (operatorType === 'equality') {
        const terms = [
            ...model.bases.map(b => `static_cast<const ${b}&>( a ) == static_cast<const ${b}&>( b )`),
            ...members.map(m => isArray(m)
                ? `std::equal( std::begin( a.${m.name} ), std::end( a.${m.name} ), std::begin( b.${m.name} ) )` : `a.${m.name} == b.${m.name}`),
        ];
        if (members.some(isArray)) includes.push('algorithm', 'iterator');
        const expression = terms.length ? terms.join(`${eol}${one}${one}&& `) : 'true';
        inClass = [
            ...functionText(`friend bool operator==( const ${name}& a, const ${name}& b )`, [`return ${expression};`]),
            '',
            ...functionText(`friend bool operator!=( const ${name}& a, const ${name}& b )`, ['return !( a == b );']),
        ];
        if (!terms.length) inClass[0] = `friend bool operator==( const ${name}&, const ${name}& )`;
    } else if (operatorType === 'relational') {
        if (model.bases.length) report('기반 클래스는 순서 비교에 넣지 않았습니다');
        if (!members.length) return emptyResult('비교할 멤버가 없습니다');
        // std::tie 는 비트 필드를 묶지 못해 멤버를 차례로 본다
        const body = members.flatMap(m => [`if ( a.${m.name} < b.${m.name} )`, `${one}return true;`, `if ( b.${m.name} < a.${m.name} )`, `${one}return false;`]);
        inClass = functionText(`friend bool operator<( const ${name}& a, const ${name}& b )`, [...body, 'return false;']);
        for (const [op, expression] of [['>', 'b < a'], ['<=', '!( b < a )'], ['>=', '!( a < b )']]) {
            inClass.push('', ...functionText(`friend bool operator${op}( const ${name}& a, const ${name}& b )`, [`return ${expression};`]));
        }
    } else if (operatorType === 'stream') {
        includes.push('ostream');
        if (skipped.length) report(`배열 멤버는 출력에서 뺐습니다: ${skipped.map(m => m.name).join(', ')}`);
        const printed = members.filter(m => !isArray(m));
        const parts = printed.map((m, i) => `<< "${i ? ', ' : ' '}${m.name}=" << value.${m.name}`);
        inClass = functionText(`friend std::ostream& operator<<( std::ostream& out, const ${name}&${printed.length ? ' value' : ''} )`,
            [`return out << "${name}{"${eol}${one}${one}${[...parts, '<< " }";'].join(`${eol}${one}${one}`)}`]);
    } else if (operatorType === 'swap') {
        includes.push('utility');
        if (model.bases.length) report('기반 클래스의 상태는 바꾸지 않습니다');
        const body = members.flatMap(m => m.isBitField
            ? [`{`, `${one}const auto previous = a.${m.name};`, `${one}a.${m.name} = b.${m.name};`, `${one}b.${m.name} = previous;`, '}']
            : [`swap( a.${m.name}, b.${m.name} );`]);
        inClass = functionText(`friend void swap( ${name}& a, ${name}& b ) noexcept`, ['using std::swap;', ...body]);
    } else {
        includes.push('functional', 'cstddef');
        if (model.bases.length) report('기반 클래스는 해시에 넣지 않았습니다');
        const hashed = members.filter(m => !isArray(m));
        if (hashed.length !== members.length) report('배열 멤버는 해시에서 뺐습니다(== 가 보는 값과 같게 맞추세요)');
        inClass = [`friend struct std::hash<${name}>;`];
    }

    const indent = document.lines.indentAt(classStart) + one;
    const block = inClass.join(eol).split(eol).map(l => (l ? indent + l : l)).join(eol);
    edits.insert(document, publicEdit(model, `${eol}${block}${eol}`));

    if (operatorType === 'hash') {
        const lines = members.filter(m => !isArray(m)).map(m =>
            `seed ^= std::hash<std::decay_t<decltype( value.${m.name} )>>{}( value.${m.name} ) + 0x9e3779b9 + ( seed << 6 ) + ( seed >> 2 );`);
        includes.push('type_traits');
        const specialization = [
            'namespace std', '{', `${one}template <>`, `${one}struct hash<${full}>`, `${one}{`,
            `${one}${one}size_t operator()( const ${full}&${lines.length ? ' value' : ''} ) const noexcept`, `${one}${one}{`,
            `${one}${one}${one}size_t seed = 0;`, ...lines.map(l => one + one + one + l), `${one}${one}${one}return seed;`,
            `${one}${one}}`, `${one}};`, '}',
        ].join(eol);
        // 가장 바깥 namespace(없으면 클래스) 뒤
        const outer = model.document.symbols.find(s => document.lines.offsetAt(s.range.start) <= classStart
            && document.lines.offsetAt(s.range.end) >= document.lines.offsetAt(model.symbol.range.end))!;
        let at = document.lines.offsetAt(outer.range.end);
        at += /^[ \t]*;?/.exec(document.text.slice(at))![0].length;
        // 뒤가 주석뿐이면 다음 줄, 같은 줄에 코드가 이어지면 그 앞에서 줄을 끊는다
        const rest = /^[^\n]*\n?/.exec(masked.slice(at))![0];
        const broken = rest.trim() !== '';
        if (!broken) at += rest.length;
        edits.replace(document, at, at, `${broken ? eol : ''}${eol}${specialization}${eol}`);
    }
    for (const edit of includeEdits(document.text, includes)) edits.replace(document, edit.start, edit.end, edit.newText);
    return edits.finish();
}
