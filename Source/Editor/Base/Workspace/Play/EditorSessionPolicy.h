/**
 * @file EditorSessionPolicy.h
 * @brief 미저장 확인과 플레이 중 편집 허용 여부를 판단합니다. UI 없이 테스트할 수 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 미저장 모달에서 선택한 항목입니다. */
    ENUM()
    enum class EditorUnsavedChoice : uint8
    {
        None = 0,
        Save,
        Discard,
        Cancel,
    };

    /** @brief 미저장 확인 뒤에 이어서 할 씬이나 세션 동작입니다. */
    ENUM()
    enum class EditorPendingSceneAction : uint8
    {
        None = 0,
        Load,
        New,
        Quit,
    };

    /** @brief 시작하는 플레이 세션의 종류입니다(`EditorPlaySessionSubsystem::startSession`). */
    ENUM()
    enum class EditorPlaySessionMode : uint8
    {
        Play = 0, ///< 플레이어가 조종한다
        Simulate, ///< 월드만 돈다. 게임 모듈 업데이트와 게임 입력이 없고 에디터 카메라를 유지한다(언리얼의 Simulate)
    };

    /**
     * @class EditorSessionPolicy
     * @brief 씬 dirty 와 플레이 세션 상태에 따라 무엇을 허용할지 정합니다.
     */
    class SW_EDITOR_API EditorSessionPolicy
    {
    public:
        /** @brief 씬이나 도구 문서가 dirty 이면 종료 확인이 필요합니다. */
        static bool needsQuitPrompt( bool bSceneDirty, uint32 dirtyDocumentCount )
        {
            return bSceneDirty == true || dirtyDocumentCount > 0;
        }
        /** @brief Save · Don't Save 면 true 입니다. 확인 뒤의 동작을 이어 한다. */
        static bool shouldProceedWithAction( EditorUnsavedChoice choice )
        {
            return choice == EditorUnsavedChoice::Save || choice == EditorUnsavedChoice::Discard;
        }
        /**
         * @brief 미저장 확인의 선택 @p choice 를 저장 → 버리기 → 이어 하기 차례로 적용합니다. 미저장 확인 창(문서 바꾸기 · 닫기 · 씬 동작 · 오디오 이벤트 고치기 그만)이 모두 이 차례를 쓴다.
         * @param save Save 일 때 부릅니다. false 를 돌려주면(저장 실패 · 저장 대화상자로 넘김) 이어 하지 않는다.
         * @param discard Don't Save 일 때 이어 하기 앞에 부릅니다.
         * @return @p proceed 를 불렀으면 true 입니다. Cancel · None · 저장하지 못했으면 false 입니다.
         */
        template <typename TSave, typename TDiscard, typename TProceed>
        static bool applyUnsavedChoice( EditorUnsavedChoice choice, TSave&& save, TDiscard&& discard, TProceed&& proceed )
        {
            if ( shouldProceedWithAction( choice ) == false )
                return false;
            if ( choice == EditorUnsavedChoice::Save && save() == false )
                return false;
            if ( choice == EditorUnsavedChoice::Discard )
                discard();
            proceed();
            return true;
        }
        /** @brief Stopped 이고 편집을 막는 작업(`EditorPlaySessionSubsystem::lockSceneEdits`)이 없을 때만 씬 오브젝트 편집을 허용합니다. */
        static bool allowsSceneEdits( bool bPlayStopped, bool bEditsHeld ) { return bPlayStopped == true && bEditsHeld == false; }
        /**
         * @brief 컨테이너 원소를 제자리에서 편집해도 되는지 판단합니다. 두 조건이 모두 허락해야 합니다.
         * @param bReadOnly                 프로퍼티가 `ReadOnly` 로 표시되어 있으면 true 입니다.
         * @param bAllowsInPlaceElementWrite 컨테이너가 제자리 쓰기를 허용하면 true 입니다
         *                                  (`ISequenceContainerWrapper::allowsInPlaceElementWrite`).
         * @details 두 질문을 따로 물으면 `ReadOnly` 가 `+ Add` 와 `Clear` 버튼만 감추고 원소 위젯은 그대로 편집된다.
         *          연관 컨테이너에서는 더 나쁘다. 원소가 곧 정렬 키이므로 제자리 편집이 트리를 깨뜨린다. 두 조건을 여기
         *          한곳에 모아 테스트가 지키게 한다.
         */
        static bool allowsContainerElementEdits( bool bReadOnly, bool bAllowsInPlaceElementWrite )
        {
            return bReadOnly == false && bAllowsInPlaceElementWrite == true;
        }
        /**
         * @brief 노드가 움직였는지 판단합니다. 어느 한 축이라도 달라지면 움직인 것입니다.
         * @details 그래프 패널들이 이 판단을 한 곳에서만 정하고, 테스트가 그 규칙을 지킨다. `&&` 로 판단하면 노드를
         *          정확히 수평으로만(또는 수직으로만) 옮겼을 때 "안 움직였다" 가 되어, 그 레이아웃 변경이 dirty 로 잡히지 않고
         *          조용히 사라지므로 주의한다. 축 하나만 움직이는 것은 드문 일이 아니다. 캔버스 정렬이 그렇게 만든다.
         */
        static bool hasNodeMoved( float32 previousX, float32 previousY, float32 currentX, float32 currentY )
        {
            return ( MathUtil::isNearlyEqual( previousX, currentX ) == false ) ||
                   ( MathUtil::isNearlyEqual( previousY, currentY ) == false );
        }

        /** @brief 레이아웃이 한 번 동기화된 뒤에만 노드 이동을 dirty 로 봅니다. */
        static bool shouldMarkDocumentDirtyOnNodeMove( bool bLayoutReady, bool bPositionChanged )
        {
            return bLayoutReady == true && bPositionChanged == true;
        }
    };
} // namespace sw::editor
