/**
 * @file ProfilerViewModel.h
 * @brief 프로파일러 창의 ViewModel — 창이 닿는 에디터 · 엔진 서비스(프레임 프로파일러 · 메모리 프로파일러 · RHI 장치 · 작업 관리자 · 멀티 프로세스 재생)와
 *        활성 씬의 컴포넌트 분포(`gatherScene`), "Tracy 열기" 명령을 맡습니다. ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 계약).
 * @details 구간 수집 · 타임라인 · 성능 탭의 상태는 원래대로 창 상태 모델(`ProfilerCaptureViewModel` · `ProfilerTimelineViewModel` · `ProfilerPerformanceViewModel`)이 들고,
 *          이 ViewModel 은 View 가 작업 공간 · 씬 · 명령 헤더를 보지 않게 그 밖의 모델 접근을 한 곳에 모은다(엔진 서비스는 Model 의 비공개 정적 함수로 찾는다. 프레임 프로파일러는 그것을 쓰는 창 상태 모델이 찾는다).
 *          아무것도 문서 데이터를 바꾸지 않으므로 되돌리기를 남기지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"

namespace sw
{
    class IRHIDevice;
} // namespace sw

namespace sw::editor
{
    /** @brief 컴포넌트 종류 하나의 활성 인스턴스 수입니다(값만). */
    struct ProfilerComponentRow
    {
        string _typeName;
        uint32 _instanceCount{ 0 };
    };

    /** @brief 활성 씬의 오브젝트 · 컴포넌트 집계입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). 행은 인스턴스 수의 내림차순이다. */
    struct ProfilerSceneViewState
    {
        vector<ProfilerComponentRow> _listRow{};
        uint32                       _objectCount{ 0 };
        uint32                       _rootCount{ 0 };
        uint32                       _componentCount{ 0 };
        uint64                       _structureGeneration{ 0 }; ///< 집계한 때의 오브젝트 구조 세대(`GameObjectManager::getStructureGeneration`). 같으면 `gatherScene` 이 씬을 다시 훑지 않는다
        uint8                        _bHasScene{ SW_FALSE };    ///< 편집 중인 씬이 있다
    };

    /** @brief GPU Memory 탭의 종류 한 줄입니다(값만 — 바이트가 큰 순서). */
    struct ProfilerGPUMemoryRow
    {
        RHIMemoryKind      _kind{};
        RHIMemoryKindStats _stats{};
    };

    /** @brief GPU Memory 탭이 한 프레임 그릴 값입니다. 장치에 닿지 않는다(MVVM 계약). */
    struct ProfilerGPUMemoryViewState
    {
        string                       _backendName;
        RHIMemorySummary             _summary{};
        vector<ProfilerGPUMemoryRow> _listRow;
    };

    /** @brief Memory 탭의 태그 한 줄입니다(값만 — 살아 있는 바이트가 큰 순서). */
    struct ProfilerMemoryTagRow
    {
        MemoryTag          _tag{};
        MemoryProfileStats _stats{};
    };

    /** @brief Memory 탭이 한 프레임 그릴 값입니다. 프로파일러에 닿지 않는다(MVVM 계약). */
    struct ProfilerMemoryViewState
    {
        vector<ProfilerMemoryTagRow>     _listTag;        ///< 한 번도 할당하지 않은 태그는 빼고, Unknown 은 늘 든다(태그 없는 진입점의 할당량)
        vector<CallStackAllocationStats> _listTopStack;   ///< `gatherTopCallStacks` 가 채운다(세부 추적 섹션을 펼쳤을 때만)
        unordered_map<uint64, string>    _mapStackText;   ///< 펼친 스택의 심볼 글(키는 스택 해시). `_listTopStack` 을 새로 뜰 때 비운다
        MonotonicNanoseconds             _topStackTime{}; ///< `_listTopStack` 을 마지막으로 채운 시각
        uint64                           _liveBytes{ 0 };
        uint8                            _bTracking{ SW_FALSE };
        uint8                            _bDetailedTracking{ SW_FALSE };
        uint8                            _bLeakSpanOpen{ SW_FALSE };
    };

    /**
     * @class ProfilerViewModel
     * @brief 프로파일러 창의 모델 접근 창구입니다. 파일 머리말 참고.
     */
    class ProfilerViewModel
    {
    public:
        ProfilerViewModel();

        /** @brief 메모리 프로파일러의 태그 통계 · 추적 상태를 @p outState 에 채웁니다(벡터는 재사용하고 `_listTopStack` 은 건드리지 않는다). 프로파일러가 없으면 false 입니다. */
        [[nodiscard]] static bool gatherMemory( ProfilerMemoryViewState& outState );
        /** @brief 살아 있는 할당이 큰 호출 스택을 @p outState `_listTopStack` 에 채웁니다. 표를 잠그고 복사 · 정렬하므로 비어 있거나 갱신 주기가 지났을 때만 다시 채운다. */
        static void gatherTopCallStacks( ProfilerMemoryViewState& outState );
        /** @brief 할당 추적을 켜거나 끕니다. 프로파일러가 없으면 아무것도 하지 않는다. */
        static void setMemoryTracking( bool bEnabled );
        /** @brief 호출 스택 세부 추적을 켜거나 끕니다. 프로파일러가 없으면 아무것도 하지 않는다. */
        static void setDetailedMemoryTracking( bool bEnabled );
        /** @brief 누수 창이 열려 있으면 닫아 보고서를 @p outReport 에 담고 `FullStacks` 로 다시 엽니다. 프로파일러가 없으면 아무것도 하지 않는다. */
        static void restartLeakSpan( LeakSpanReport& outReport );
        /** @brief 에디터가 그리는 RHI 장치의 메모리 추적 값을 @p outState 에 채웁니다(벡터는 재사용한다). 장치가 아직 없으면 false 입니다. */
        [[nodiscard]] static bool gatherGPUMemory( ProfilerGPUMemoryViewState& outState );
        /** @brief 작업 관리자의 작업 스레드 수입니다. */
        [[nodiscard]] static uint32 getWorkerCount();
        /** @brief 멀티 프로세스 재생이 Stop 뒤에 합쳐 아직 열지 않은 트레이스 경로를 꺼냅니다. 없으면 빈 글입니다(한 번만 돌려준다). */
        [[nodiscard]] static AbsolutePath takeMergedNetPlayTrace();

        /** @brief 활성 씬의 오브젝트 · 컴포넌트 분포를 모읍니다(@p outState 를 비우고 채운다). 씬이 없으면 `_bHasScene` 이 거짓입니다. */
        void gatherScene( ProfilerSceneViewState& outState ) const;

        /** @brief Tracy 출력을 켜고 외부 뷰어를 띄웁니다("Open Tracy"). 실패하면 그 이유를 `getTracyError` 가 돌려준다. */
        void openTracyViewer();
        /** @brief 마지막 "Open Tracy" 가 실패했으면 그 이유 한 줄, 누른 적이 없거나 성공했으면 빈 글입니다. */
        const string& getTracyError() const { return _tracyError; }

    private:
        /** @brief 메모리 프로파일러입니다. 배포 구성은 진단을 켠 때만 만들어(DiagnosticsSubsystem) 없을 수 있다. Model 안에서만 쓴다. */
        [[nodiscard]] static MemoryProfiler* findMemoryProfiler();
        /** @brief 에디터가 그리는 RHI 장치입니다. 아직 없으면 nullptr 입니다. Model 안에서만 쓴다. */
        [[nodiscard]] static IRHIDevice* findRHIDevice();

    private:
        string _tracyError; ///< 마지막 "Open Tracy" 의 실패 이유(성공 · 누르기 전이면 빈 글)
    };
} // namespace sw::editor
