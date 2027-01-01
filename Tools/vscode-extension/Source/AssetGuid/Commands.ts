import type { Command } from '../Common/Feature';
import type { AssetGuid } from './AssetGuid';

export const kListCommand: readonly Command<AssetGuid>[] = [
    { id: 'search', title: 'GUID · 경로로 에셋 찾기', does: '고르면 에셋을 열고, 줄의 단추는 `guid:` 참조를 복사합니다', run: (feature) => feature.search() },
];
