#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAIControllerField{};
        template <>
        constexpr PrivateField<&AIControllerComponent::_moveStatus> kAIControllerField<struct MoveStatus>{};
    } // namespace

    /**
     * @struct AIControllerDevEntries
     * @brief `AIControllerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AIControllerDevEntries final : DevEntryExtension<AIControllerDevEntries, AIControllerComponent>
    {
        REFLECT_BODY();

        /** @brief 이동 상태입니다. 내비 에이전트가 있으면 그 상태이고, 없으면 목적지가 있을 때 Moving, 닿았을 때 Arrived 입니다. */
        FUNCTION( Watch = "AI.MoveStatus", Tooltip = "Idle, Moving, Arrived or Failed for the AI controller on target" )
        NavMoveStatus getMoveStatus() const { return kAIControllerField<MoveStatus>.read( getTarget() ); }
        /** @brief 판단 상태 이름의 글입니다(없으면 `none`). */
        FUNCTION( Watch = "AI.State", Tooltip = "State name the AI controller on target reports (setStateName), none when unset" )
        string describeStateName() const { return getTarget().getStateName().empty() ? string( "none" ) : string( getTarget().getStateName().c_str() ); }
        /** @brief 블랙보드 키 @p key 의 수치입니다(실수 · 정수, 참거짓 · 오브젝트는 0/1, 벡터는 길이). 적힌 적 없는 키면 값이 없다. */
        FUNCTION( Watch = "AI.Blackboard", Tooltip = "Numeric value of blackboard key on the AI controller on target (vector: length)" )
        optional<float32> readBlackboardNumber( const hashed_string& key ) const
        {
            const Blackboard::Value* const pValue = getTarget().getBlackboard().findValue( key );
            if ( pValue == nullptr || pValue->_type == BlackboardValueType::None )
                return nullopt;
            return pValue->_type == BlackboardValueType::Vector ? pValue->_vector.getLength() : pValue->computeNumeric();
        }
    };
} // namespace sw

#include "AIControllerDevEntries.cpp.gen.inl"
