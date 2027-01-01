'use strict';

/**
 * @file XMLText.js
 * @brief 데이터 파일의 XML 을 줄 번호가 있는 나무로 읽습니다. 태그 · 속성 이름은 소문자로 바꿉니다(C++ `XMLNode::isSameName` 이 대소문자를 가리지 않는다).
 */

const kMapXMLEntity = Object.freeze({ amp: '&', lt: '<', gt: '>', quot: '"', apos: '\'' });
const kTokenPattern = /<!--[\s\S]*?-->|<\?[\s\S]*?\?>|<!\[CDATA\[([\s\S]*?)\]\]>|<\/([\w:.-]+)\s*>|<([\w:.-]+)((?:\s+[\w:.-]+\s*=\s*(?:"[^"]*"|'[^']*'))*)\s*(\/?)>|([^<]+)/g;

function decodeEntities(text) {
    return text.replace(/&(?:(amp|lt|gt|quot|apos)|#(\d+)|#x([0-9a-fA-F]+));/g, (whole, name, decimal, hexadecimal) => {
        if (name !== undefined)
            return kMapXMLEntity[name];
        return String.fromCodePoint(decimal !== undefined ? parseInt(decimal, 10) : parseInt(hexadecimal, 16));
    });
}

/**
 * @brief XML 글의 루트 원소입니다. 꼴이 틀리면 던집니다.
 * @return `{ name, line, mapAttribute: Map( 이름 → { value, line } ), listChild, text }` — `line` 은 1 부터, `text` 는 앞뒤 빈칸을 뺀 글입니다.
 */
function parseXML(text) {
    let line = 1;
    let lineOffset = 0;
    const findLine = (offset) => {   // 앞에서 뒤로만 묻는다
        for (; lineOffset < offset; ++lineOffset) {
            if (text[lineOffset] === '\n')
                line += 1;
        }
        return line;
    };
    const document = { name: '', listChild: [], text: '' };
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
            const element = { name: openName.toLowerCase(), line: findLine(match.index), mapAttribute: new Map(), listChild: [], text: '' };
            const attributeStart = match.index + 1 + openName.length;
            for (const attribute of attributeText.matchAll(/([\w:.-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g)) {
                const value = decodeEntities(attribute[2] !== undefined ? attribute[2] : attribute[3]);
                element.mapAttribute.set(attribute[1].toLowerCase(), { value, line: findLine(attributeStart + attribute.index) });
            }
            current.listChild.push(element);
            if (selfClose === '')
                listOpen.push(element);
        } else if (closeName !== undefined) {
            if (current.name !== closeName.toLowerCase())
                throw new Error(`${findLine(match.index)} 줄: </${closeName}> 의 짝이 없다`);
            current.text = current.text.trim();
            listOpen.pop();
        } else if (literal !== undefined || characters !== undefined) {
            current.text += literal !== undefined ? literal : decodeEntities(characters);
        }
    }
    if (parsedEnd !== text.length || listOpen.length !== 1 || document.listChild.length !== 1 || document.text.trim() !== '')
        throw new Error(`${findLine(parsedEnd)} 줄: XML 을 읽지 못했다`);
    return document.listChild[0];
}

module.exports = {
    decodeEntities,
    parseXML,
};
