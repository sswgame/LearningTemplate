// 기능 표. 기능을 더하는 곳은 여기 한 줄과 그 폴더다. 활성화 조건 · `<앞말>.enabled` 설정 · 명령의 조건은 매니페스트 생성기가 여기서 만든다.
// VS Code 를 모른다. 기능의 코드는 load 를 부를 때 읽는다.
import type { Feature, FeatureInfo } from './Common/Feature';

/** load 의 기능과 loadCommands 의 명령이 같은 형식을 쓰는지 컴파일이 본다 */
const feature = <T extends Feature>(info: FeatureInfo<T>): FeatureInfo => info as unknown as FeatureInfo;

export const kListFeature: readonly FeatureInfo[] = [
    feature({
        prefix: 'assetGuid', displayName: 'Asset GUID', enabledText: '`guid:` 참조의 경로 표시 · 호버 · 정의로 이동과 에셋 검색을 켭니다.',
        listLanguage: [], listRootFile: ['Config/Build/ContentFolders.json'],
        load: () => import('./AssetGuid/AssetGuid'), loadCommands: () => import('./AssetGuid/Commands'),
    }),
    feature({
        prefix: 'clangdAssist', displayName: 'clangd Assist', enabledText: 'clangd 를 보조하는 C++ 이동 · 리팩터링 · 코드 생성 명령과 전구를 켭니다.',
        listLanguage: ['c', 'cpp'], listRootFile: [], keyWhen: 'editorTextFocus && editorLangId =~ /^(c|cpp)$/',
        load: () => import('./ClangdAssist/ClangdAssist'), loadCommands: () => import('./ClangdAssist/Commands'),
    }),
    feature({
        prefix: 'commentFold', displayName: 'Comment Fold', enabledText: '주석 접기 범위 · 토글 명령 · 상태 표시줄 단추를 켭니다.',
        listLanguage: ['c', 'cpp', 'hlsl'], listRootFile: [], when: 'commentFold.isSupported', keyWhen: 'editorTextFocus && commentFold.isSupported',
        load: () => import('./CommentFold/CommentFold'), loadCommands: () => import('./CommentFold/Commands'),
    }),
    feature({
        prefix: 'launchArgs', displayName: 'Launch Args', enabledText: '실행 인자 패널과 디버그 구성의 인자 주입을 켭니다.',
        listLanguage: [], listRootFile: ['CMakeLists.txt', 'CMakePresets.json'], bOnDebug: true, when: 'launchArgs.isActive',
        load: () => import('./LaunchArgs/LaunchArgs'), loadCommands: () => import('./LaunchArgs/Commands'),
    }),
    feature({
        prefix: 'shaderAssist', displayName: 'Shader Assist', enabledText: '저장한 셰이더의 진단 · 정의로 이동 · 호버와 머티리얼 찾기를 켭니다.',
        listLanguage: ['hlsl'], listRootFile: [],
        load: () => import('./ShaderAssist/ShaderAssist'), loadCommands: () => import('./ShaderAssist/Commands'),
    }),
];
