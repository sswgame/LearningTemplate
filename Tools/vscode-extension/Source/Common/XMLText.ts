/**
 * @file XMLText.ts
 * @brief 데이터 파일의 XML 을 줄 번호가 있는 나무로 읽습니다. 태그 · 속성 이름은 소문자로 바꿉니다(C++ `XMLNode::isSameName` 이 대소문자를 가리지 않는다).
 */

import { Lines } from './CppText';

const kMapXMLEntity: Record<string, string> = { amp: '&', lt: '<', gt: '>', quot: '"', apos: '\'' };
const kTokenPattern = /<!--[\s\S]*?-->|<\?[\s\S]*?\?>|<!\[CDATA\[([\s\S]*?)\]\]>|<\/([\w:.-]+)\s*>|<([\w:.-]+)((?:\s+[\w:.-]+\s*=\s*(?:"[^"]*"|'[^']*'))*)\s*(\/?)>|([^<]+)/g;

/** @brief 값과 그것을 적은 줄(1 부터)입니다. */
export interface XMLAttribute { value: string; line: number }

/** @brief XML 원소입니다. `line` 은 1 부터이고 `text` 는 앞뒤 빈칸을 뺀 글입니다. */
export interface XMLElement {
    name: string;
    line: number;
    mapAttribute: Map<string, XMLAttribute>;
    listChild: XMLElement[];
    text: string;
}

function decodeEntities(text: string): string {
    return text.replace(/&(?:(amp|lt|gt|quot|apos)|#(\d+)|#x([0-9a-fA-F]+));/g, (_whole, name, decimal, hexadecimal) =>
        (name !== undefined ? kMapXMLEntity[name] : String.fromCodePoint(decimal !== undefined ? parseInt(decimal, 10) : parseInt(hexadecimal, 16))));
}

/** @brief XML 글의 루트 원소입니다. 꼴이 틀리면 던집니다. */
export function parseXML(text: string): XMLElement {
    const lines = new Lines(text);
    const findLine = (offset: number): number => lines.positionAt(offset).line + 1;
    const makeElement = (name: string, line: number): XMLElement => ({ name, line, mapAttribute: new Map(), listChild: [], text: '' });
    const document = makeElement('', 1);
    const listOpen = [document];
    let parsedEnd = text.startsWith('\uFEFF') ? 1 : 0;
    kTokenPattern.lastIndex = parsedEnd;
    for (const match of text.matchAll(kTokenPattern)) {
        if (match.index !== parsedEnd)
            break;
        parsedEnd += match[0].length;
        const [, literal, closeName, openName, attributeText, selfClose, characters] = match;
        const current = listOpen[listOpen.length - 1];
        if (openName !== undefined) {
            const element = makeElement(openName.toLowerCase(), findLine(match.index));
            const attributeStart = match.index + 1 + openName.length;
            for (const attribute of attributeText.matchAll(/([\w:.-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g))
                element.mapAttribute.set(attribute[1].toLowerCase(), { value: decodeEntities(attribute[2] ?? attribute[3]), line: findLine(attributeStart + attribute.index) });
            current.listChild.push(element);
            if (selfClose === '')
                listOpen.push(element);
        } else if (closeName !== undefined) {
            if (current.name !== closeName.toLowerCase())
                throw new Error(`${findLine(match.index)} 줄: </${closeName}> 의 짝이 없다`);
            current.text = current.text.trim();
            listOpen.pop();
        } else if (literal !== undefined || characters !== undefined) {
            current.text += literal ?? decodeEntities(characters);
        }
    }
    if (parsedEnd !== text.length || listOpen.length !== 1 || document.listChild.length !== 1 || document.text.trim() !== '')
        throw new Error(`${findLine(parsedEnd)} 줄: XML 을 읽지 못했다`);
    return document.listChild[0];
}
