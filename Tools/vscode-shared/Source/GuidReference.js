'use strict';

/**
 * @file GuidReference.js
 * @brief 글에서 `guid:<32자>` 참조를 찾습니다. 머리와 철자(소문자 16진 32 자)는 C++ `AssetIndex::kReferencePrefix` · `AssetGUID` 와 같습니다.
 */

const kReferencePrefix = 'guid:';

/** @brief 글 한 줄의 참조 `[{ guid, start, end }]` 입니다(`start` · `end` 는 `guid:` 머리를 포함한 글자 자리). */
function findGuidReferences(text) {
    return Array.from(text.matchAll(/(?<!\w)guid:([0-9a-f]{32})(?!\w)/g), (match) => ({ guid: match[1], start: match.index, end: match.index + match[0].length }));
}

module.exports = {
    kReferencePrefix,
    findGuidReferences,
};
