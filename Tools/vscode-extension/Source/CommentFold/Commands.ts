import type { Command } from '../Common/Feature';
import type { CommentFold } from './CommentFold';
import { FoldType } from './CommentScanner';

// 편집기 제목 막대는 문서 URI 를 인자로 넘긴다 — 명령은 늘 활성 편집기에 하므로 받지 않는다.
export const kListCommand: readonly Command<CommentFold>[] = [
    {
        id: 'toggle', title: '주석 접기 · 펴기', does: '설정 `commentFold.types` 의 종류를 접거나 폅니다', icon: '$(fold)', key: 'ctrl+k ctrl+shift+/', mac: 'cmd+k cmd+shift+/',
        menu: { location: 'editor/title', when: 'commentFold.isSupported', group: 'navigation' }, run: (feature) => feature.toggle(),
    },
    { id: 'toggleHeader', title: '파일 머리 주석 접기 · 펴기', does: '첫 코드 줄 앞의 주석과 `@file` 이 든 주석만', run: (feature) => feature.toggle([FoldType.Header]) },
    { id: 'toggleDoc', title: '문서 주석 접기 · 펴기', does: '`///` · `//!` 줄 묶음과 `/** */` · `/*! */` 만', run: (feature) => feature.toggle([FoldType.Doc]) },
    { id: 'togglePlain', title: '그 밖의 주석 접기 · 펴기', does: '`//` 줄 묶음과 `/* */` 만', run: (feature) => feature.toggle([FoldType.Plain]) },
];
