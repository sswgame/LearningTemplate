import type { Command } from '../Common/Feature';
import type { MaterialQuery, ShaderAssist } from './ShaderAssist';

export const kListCommand: readonly Command<ShaderAssist>[] = [
    {
        id: 'showMaterials', title: '매크로나 스위치를 켜는 머티리얼 찾기', does: '고른 이름을 켜는 머티리얼과, 머티리얼 밖에서 정하는 곳을 보입니다',
        run: (feature, target) => feature.showMaterials(target as MaterialQuery | undefined),
    },
    {
        id: 'updateServerConfig', title: '셰이더 서버 설정 쓰기', does: '쿠커의 컴파일 계획에서 shader-validator 의 덮어쓰기 설정과 변형 목록을 쓰고 서버를 다시 띄웁니다',
        run: (feature) => feature.updateServerConfig(),
    },
    { id: 'showOutput', title: '출력 보기', does: '마지막 검사의 출력을 보입니다', run: (feature) => feature.showOutput() },
];
