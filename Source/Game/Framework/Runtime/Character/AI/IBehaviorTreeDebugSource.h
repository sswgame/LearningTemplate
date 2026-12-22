/**
 * @file IBehaviorTreeDebugSource.h
 * @brief 컴포넌트에 안 붙은 행동 트리 실행기(예: RTS 지휘관 AI)를 행동 트리 창에 보이는 리플렉션 인터페이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BehaviorTreeRunner;

    /** @brief 실행기 하나와 그 이름, 실행기가 쥔 트리의 파일 경로입니다. */
    struct BehaviorTreeDebugRunner
    {
        string                    _name{};     ///< 창에 보일 이름(예: "Player 0")
        string                    _treePath{}; ///< 실행기가 쥔 트리를 읽은 `*.bt.xml` 의 에셋 id
        const BehaviorTreeRunner* _pRunner{ nullptr };
    };
} // namespace sw

namespace sw
{
    /**
     * @class IBehaviorTreeDebugSource
     * @brief 행동 트리 실행기 목록을 내놓는 쪽의 계약입니다. 실행기를 쥔 컴포넌트가 포트 멤버로 내보내고(`PROPERTY( Interface )`), 행동 트리 창이
     *        선택한 오브젝트에서 `GameObject::findInterface<IBehaviorTreeDebugSource>()` 로 찾습니다.
     * @details 실행기의 노드 번호는 깊이 우선 번호라 창에 연 파일과 실행기가 쥔 트리가 같은 파일일 때만 맞다. 그래서 경로를 함께 내놓고, 창의 파일과 다르면 표시하지 않는다.
     *          디렉터 기반 형식에 편집기용 가상 함수를 두지 않으려고 인터페이스로 찾는다(유니티 `GetComponent<IFoo>()` 자리).
     */
    REFLECT( Interface, Category = "AI", DisplayName = "Behavior Tree Debug Source", Tooltip = "Lists behavior tree runners that are not on a component (for example RTS commanders) for the behavior tree window" )
    struct SW_GAME_API IBehaviorTreeDebugSource
    {
        REFLECT_BODY();

        virtual ~IBehaviorTreeDebugSource() = default;

        /** @brief 지금 도는 실행기를 @p outList 에 더합니다(비우지 않는다). 실행기 포인터는 다음 틱까지만 유효하다. */
        virtual void collectBehaviorTreeRunners( vector<BehaviorTreeDebugRunner>& outList ) const = 0;
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `collectBehaviorTreeRunners` 로 실행기 목록 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IBehaviorTreeDebugSource )` 를 붙인
     *        `BehaviorTreeDebugSourcePort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct BehaviorTreeDebugSourcePort final : IBehaviorTreeDebugSource
    {
        explicit BehaviorTreeDebugSourcePort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        void collectBehaviorTreeRunners( vector<BehaviorTreeDebugRunner>& outList ) const override { _owner->collectBehaviorTreeRunners( outList ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
