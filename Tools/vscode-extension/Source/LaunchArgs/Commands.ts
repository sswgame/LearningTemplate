import type { Command } from '../Common/Feature';
import type { LaunchArgs } from './LaunchArgs';

/** @brief 디버그 구성(launch.json)에 패널의 인자를 넣는 방식입니다 — 구성의 `launchArgs` 칸 값입니다. */
export enum LaunchInjectMode {
    Append = 'append',
    Replace = 'replace',
}

/** @brief 디버그 구성에서 주입 방식을 적는 칸 이름입니다. 디버거에 넘기기 전에 지웁니다. */
export const kLaunchInjectKey = 'launchArgs';
/** @brief 웹뷰 뷰의 id 입니다. */
export const kViewId = 'launchArgsView';

const viewMenu = (group: string): Command<LaunchArgs>['menu'] => ({ location: 'view/title', when: `view == ${kViewId}`, group });

const kListRawCommand: readonly Command<LaunchArgs>[] = [
    { id: 'refresh', title: '소스 다시 읽기', does: '프로필과 소스를 캐시 없이 처음부터 다시 읽습니다', icon: '$(refresh)', menu: viewMenu('navigation@4'), run: ({ controller }) => controller.refresh() },
    { id: 'copyCommandLine', title: '명령줄 복사', does: '지금 명령줄을 셸에 붙여 넣을 수 있는 한 줄로 복사합니다', icon: '$(copy)', menu: viewMenu('navigation@3'), run: ({ controller }) => controller.copyCommandLine() },
    { id: 'run', title: '셸 없이 실행', does: 'CMake Tools 의 실행 대상을 고른 인자로 띄웁니다', icon: '$(play)', menu: viewMenu('navigation@2'), run: ({ controller }) => controller.run() },
    { id: 'debug', title: 'CMake Tools 로 디버그', does: '설정 쓰기를 끝낸 뒤 CMake Tools 디버그를 시작합니다', icon: '$(debug-alt)', menu: viewMenu('navigation@1'), run: ({ controller }) => controller.debug() },
    { id: 'pickEntry', title: '인자 더하기 · 바꾸기…', does: '이름 · 설명으로 찾아 켜거나 값을 바꿉니다', icon: '$(search)', menu: viewMenu('navigation@0'), run: ({ picker }) => picker.pickEntry() },
    { id: 'pickValue', title: '값을 작업 폴더의 파일에서 고르기…', does: '프로필 `value_sources` 의 항목 값을 파일 목록에서 고릅니다', icon: '$(folder-opened)', menu: viewMenu('pick@1'), run: ({ picker }, entryType, name) => picker.pickValue(entryType, name) },
    { id: 'loadPreset', title: '프리셋 불러오기…', does: '내 프리셋이나 공유 프리셋(프로필 `presets`)으로 바꿉니다', icon: '$(list-selection)', menu: viewMenu('preset@1'), run: ({ picker }, name, bShared) => picker.loadPreset(name, bShared) },
    { id: 'savePreset', title: '지금 인자를 프리셋으로 저장…', does: '같은 이름은 덮어씁니다', icon: '$(save)', menu: viewMenu('preset@2'), run: ({ picker }, name) => picker.savePreset(name) },
    { id: 'deletePreset', title: '프리셋 지우기…', does: '내 프리셋을 확인을 받고 지웁니다', icon: '$(trash)', menu: viewMenu('preset@3'), run: ({ picker }, name) => picker.deletePreset(name) },
    { id: 'disableAll', title: '모든 인자 끄기', does: '값은 기억합니다', icon: '$(clear-all)', menu: viewMenu('more@1'), run: ({ controller }) => controller.disableAll() },
    { id: 'resetState', title: '저장한 상태 지우기(값 · 프리셋 · 최근 값)', does: '상태 파일을 지웁니다. 지금 켜진 것은 그대로입니다', menu: viewMenu('more@2'), run: ({ controller }) => controller.resetState() },
];

/** @brief 명령은 첫 스캔이 끝난 뒤에 돕니다 — 빈 선택으로 `cmake.debugConfig` 를 덮어쓰지 않습니다. 실패는 출력 창에도 남깁니다. */
export const kListCommand: readonly Command<LaunchArgs>[] = kListRawCommand.map((command) => ({
    ...command,
    run: async (feature, ...args) => {
        try {
            await feature.controller.whenInitialized();
            return await command.run(feature, ...args);
        } catch (error) {
            feature.logger.error(`${command.id} failed: ${error.stack || error.message}`);
            throw error;
        }
    },
}));
