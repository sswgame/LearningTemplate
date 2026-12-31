/**
 * @file EditorSelfTestUtil.h
 * @brief 에디터 자체 테스트 케이스가 함께 쓰는 프로브 도우미입니다(프로브 창 · 프로브 오브젝트 · 이번 프레임 테이블 찾기).
 * @details 케이스는 다루는 층을 비춘 `Test/Unit/Editor/<층>/` 에 흩어져 있어, 여러 파일이 쓰는 도우미를 이 한 곳에 둔다. ImGui 프레임 안에서만 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

struct ImGuiTable;

namespace sw
{
    class GameObjectManager;
} // namespace sw

namespace sw::test
{
    class TestStepContext;
} // namespace sw::test

namespace sw::editor
{
    /** @brief 자체 테스트 프로브 도우미입니다(전부 static). */
    struct EditorSelfTestUtil
    {
        /** @brief 테스트가 위젯을 그리는 창 이름입니다. 위젯은 창 안에서만 그릴 수 있습니다. */
        static constexpr const utf8* kTestWindowName = "##EditorSelfTestWindow";

        /** @brief 두 값의 차가 @p tolerance 이하면 true 입니다(경계 포함). */
        static bool isNear( float32 left, float32 right, float32 tolerance ) { return ( left - right ) <= tolerance && ( right - left ) <= tolerance; }

        /** @brief 주 뷰포트 안에 프로브 창을 엽니다. 부른 쪽이 `ImGui::End()` 로 닫습니다. */
        static void beginProbeWindow();

        /** @brief 활성 씬의 오브젝트 매니저입니다. 없으면 실패로 적고 nullptr 입니다. */
        static GameObjectManager* getActiveManager( test::TestStepContext& context );

        /** @brief 테스트가 만든 오브젝트를 지우고 선택을 비웁니다. */
        static void destroyProbeObject( uint64 objectID );

        /** @brief 패널 id 의 ImGui 창 ID 입니다(`FindWindowByName` · `SetWindowFocus` 에 넘긴다). 등록되지 않은 패널이면 어느 창도 가리키지 않는다. */
        static EditorWindowName makePanelWindowID( const utf8* pPanelID );

        /** @brief 이 프레임에 그려진 테이블 중 첫 열이 `pFirstColumn` 이고 마지막 열이 `pLastColumn` 인 것을 찾습니다. 없으면 nullptr 입니다. */
        static ImGuiTable* findActiveTable( const utf8* pFirstColumn, const utf8* pLastColumn, int32 columnCount );

        /** @brief 이름이 `pTabName` 인 탭을 가진 탭 바를 찾아 그 탭을 다음 프레임에 선택하게 합니다. 찾으면 true 입니다. */
        static bool queueTabFocus( const utf8* pTabName );

        /** @brief 패널 · 로그 줄이 그려지기를 기다리는 프레임 상한입니다(조건 대기의 끝). */
        static constexpr uint32 kMaxWaitFrame = 60;
        /** @brief 테스트 하나가 레이블 조준을 기다리는 프레임 수의 합 상한입니다(누를 때마다 보통 두세 프레임). */
        static constexpr uint32 kMaxHoverSteps = 60;

        /** @brief 레이블을 누르는 한 걸음의 결과입니다(`pressOnMark`). */
        enum class PressStep : uint8
        {
            Hovering, ///< 포인터가 닿은 프레임의 판정이 아직이다 — 같은 단계를 다음 프레임에 다시 부른다
            Pressed,  ///< 누르는 이벤트를 넣었다 — 다음 단계에서 `releaseOnMark` 로 놓는다
            Failed,   ///< 레이블이 없거나 가려졌거나 끝내 닿지 않았다(실패는 적었고 포인터는 치웠다)
        };

        /**
         * @brief 자체 테스트가 레이블을 누르는 입구입니다. 시나리오 단계와 같은 판정(`EditorAutomationInput::hoverMark` · `pressMark`)을 지나, 누를 점이 레이블에 닿을 때만 왼쪽 버튼을 누릅니다.
         * @details @p inoutHoverSteps 는 테스트가 조준에 쓴 프레임 수다(줄지 않는다). 단계 번호로 진행하는 테스트는 이것을 빼서 같은 단계에 머문다.
         */
        static PressStep pressOnMark( test::TestStepContext& context, const utf8* pKey, uint32& inoutHoverSteps );

        /** @brief `pressOnMark` 로 누른 왼쪽 버튼을 레이블 위에서 놓습니다(버튼은 놓을 때 눌린다). 레이블이 사라졌으면 그 자리에서 놓습니다. */
        static void releaseOnMark( const utf8* pKey );
    };
} // namespace sw::editor
