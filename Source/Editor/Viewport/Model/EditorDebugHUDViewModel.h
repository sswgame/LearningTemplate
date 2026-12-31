/**
 * @file EditorDebugHUDViewModel.h
 * @brief 씬 뷰 HUD 상자의 Model 쪽입니다 — 디버그 HUD 섹션 쓰개 목록, 4 Hz 다시 부르기, 메인 선택을 디버그 대상으로 따르기. ImGui 를 모릅니다.
 * @details 그리기는 `EditorViewportClient::DebugHUDView`(View)가 이 값(섹션마다 적힌 줄 · 그래프)만 읽어 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

namespace sw
{
    struct DebugHUDSectionRegistration;

    class DebugHUDSectionWriter;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorDebugHUDViewModel
     * @brief 씬 뷰 HUD 의 섹션 줄입니다(언리얼 에디터 뷰포트의 `stat` 표시에 해당 — 뷰포트마다 켜고, 내용은 게임과 같은 통계 체계).
     * @details 게임 HUD(`DebugHUDSubsystem`)는 런타임 UI 라 게임 뷰에만 그려진다. 씬 뷰는 같은 섹션 본문을 4 Hz 로 불러 적어 둔다.
     *          섹션 켜짐은 게임 HUD 와 같은 설정(`debug.hudSections`)이다. `UsesFrameProfiler` 섹션은 프로파일러가 꺼져 있으면 건너뛰고 그 수를 센다.
     *          대상을 보는 섹션(npc · movement · ability · sequence · animrewind …)의 대상은 메인 씬 선택을 따른다(`followSelection`) — 언리얼 Gameplay Debugger 가
     *          뷰포트에서 고른 액터의 카테고리를 그리는 자리다. 선택이 바뀔 때만 대상을 바꾸므로 그 사이 `debug.target` 으로 정한 대상은 다음 선택까지 남는다.
     */
    class SW_EDITOR_API EditorDebugHUDViewModel
    {
    public:
        /** @brief 섹션 하나의 적힌 줄입니다. 등록 포인터로 짝을 찾는다(모듈이 언로드되면 레지스트리 버전 번호가 바뀌어 다시 만든다). */
        struct SectionSlot
        {
            const DebugHUDSectionRegistration* _pRegistration;
            unique_ptr<DebugHUDSectionWriter>  _pWriter;
        };

        EditorDebugHUDViewModel();
        ~EditorDebugHUDViewModel();
        // 내보낸 클래스는 암시적 복사 연산을 모든 번역 단위에서 만든다 — 섹션 쓰개는 혼자 가진다(불완전 형식 · 복사 불가).
        EditorDebugHUDViewModel( const EditorDebugHUDViewModel& )            = delete;
        EditorDebugHUDViewModel& operator=( const EditorDebugHUDViewModel& ) = delete;

        /** @brief 한 프레임을 진행합니다 — 프레임 시간을 적고, 레지스트리가 바뀌었으면 목록을 다시 짓고, 4 Hz 마다 바퀴를 열어 프레임마다 섹션 하나의 본문을 다시 부른다(메인 스레드). */
        void update( float32 deltaSeconds );

        const vector<SectionSlot>& getSlots() const { return _listSlot; }
        /** @brief 프로파일러가 꺼져 건너뛴 섹션 수입니다. */
        uint32 getSkippedProfilerSectionCount() const { return _skippedProfilerSectionCount; }

    private:
        void rebuildSlots();
        /** @brief 다시 쓰는 바퀴를 엽니다 — 선택을 따르고, 꺼졌거나 프로파일러가 없어 못 쓰는 섹션의 줄을 비운다. 본문은 `refreshNextSection` 이 쓴다. */
        void beginRefresh();
        /**
         * @brief 바퀴에 남은 섹션 가운데 켜진 것 하나의 본문을 씁니다. 남은 것이 없으면 아무 일도 하지 않는다.
         * @details 켜진 섹션을 한 프레임에 모두 쓰면 4 Hz 마다 한 프레임이 그 합을 치르고, 씬이 바뀐 프레임에는 오브젝트를 다 세는 섹션(objects)까지 겹친다.
         */
        void refreshNextSection();
        /** @brief 섹션 본문을 쓸 수 있으면 true 입니다(`UsesFrameProfiler` 섹션은 프로파일러가 켜져 있어야 한다). */
        [[nodiscard]] static bool canWrite( const DebugHUDSectionRegistration& registration );
        /** @brief 메인 씬의 첫 선택이 바뀌었으면 디버그 대상(`DebugHUDRegistrySubsystem::setTarget`)을 그 오브젝트로 바꿉니다. 선택이 비면 대상을 그대로 둔다. */
        void followSelection();

    private:
        vector<SectionSlot> _listSlot;
        uint64              _registryRevision;
        Duration            _refreshTimer;
        size_t              _refreshIndex; ///< 이번 바퀴에서 다음에 볼 칸. 목록 끝이면 바퀴가 끝났다
        uint32              _skippedProfilerSectionCount;
        uint64              _followedSelectionRevision; ///< 지난 `followSelection` 이 본 선택 차례(`EditorSelectionSubsystem::getRevision`) — 오브젝트 id 를 견주면 4 Hz 사이에 비웠다 같은 것을 다시 고른 것을 놓친다
    };
} // namespace sw::editor
