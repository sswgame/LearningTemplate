/**
 * @file DialogueCursor.h
 * @brief 대화 그래프에서 다음 노드를 정하는 규칙입니다. 런타임 러너와 에디터 미리보기가 같은 함수를 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"

namespace sw
{
    /** @brief 노드 하나를 지날 때 필요한 입력입니다. 노드의 `DialogueNodeFlow` 가 어느 필드를 읽을지 정합니다. */
    struct DialogueStepInput
    {
        optional<int32> _choiceIndex;            /**< `WaitChoice` 노드에서 고른 선택지입니다. 비어 있으면 기본 출력 핀으로 갑니다. */
        bool            _bConditionMet{ false }; /**< `Condition` 노드의 조건식 결과입니다. */
        bool            _bPress{ false };        /**< Statement 를 추궁했습니다. */
        bool            _bPresent{ false };      /**< Statement 에 맞는 증거를 내밀었습니다. */
    };
} // namespace sw

namespace sw
{
    /**
     * @class DialogueCursor
     * @brief 대화 진행 규칙입니다. 다음 노드는 이 함수 하나가 정합니다.
     * @details 규칙은 노드 특성 테이블의 `DialogueNodeOutput` 에서 가져온다. 러너는 노드마다 대사 알림, 조건 평가, 명령 실행만 하고
     *          다음 노드는 이 함수에서 받는다. 에디터 미리보기도 같은 함수를 부르므로 미리보기와 게임의 진행 경로가 달라질 수 없다.
     */
    class SW_API DialogueCursor
    {
    public:
        /**
         * @brief `node` 를 지난 뒤의 다음 노드 id 를 반환합니다. 다음 노드가 없으면(대화 끝) 비어 있습니다.
         * @details 연결되지 않은 선택지와 분기 핀은 기본 출력 핀으로 간다. 특성 테이블에 없는 타입은 비어 있다.
         */
        static optional<uint32> step( const DialogueGraphAsset& asset, const DialogueAssetNode& node, const DialogueStepInput& input );
        /** @brief 특성 테이블의 기본값(화자, 본문, 선택지)으로 채운 새 노드를 만듭니다. */
        static DialogueAssetNode makeNode( DialogueAssetNodeKind type, uint32 nodeID );
    };
} // namespace sw
